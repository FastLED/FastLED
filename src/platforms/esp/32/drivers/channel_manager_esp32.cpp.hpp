// IWYU pragma: private

/// @file channel_manager_esp32.cpp
/// @brief ESP32-specific channel driver initialization
///
/// Drivers do not register themselves: `addLeds` links the default driver of the
/// chip, and a sketch names any other one. The priorities in use are in
/// fl/channels/bus_priorities.h. What is left of the old registration below
/// belongs to the force macros, and nothing calls it.
///
/// Force macros (define before including FastLED.h):
/// - FASTLED_ESP32_FORCE_I2S_LCD_CAM: Boost I2S LCD_CAM to priority 100
/// - FASTLED_ESP32_FORCE_I2S_SPI: Boost I2S parallel SPI to priority 100
/// - FASTLED_ESP32_FORCE_LCD_SPI: Boost LCD_CAM SPI to priority 100
/// Legacy macros FASTLED_USES_ESP32S3_I2S and FASTLED_ESP32_LCD_DRIVER
/// are automatically mapped to FASTLED_ESP32_FORCE_I2S_LCD_CAM.

#include "fl/stl/compiler_control.h"
#include "platforms/is_platform.h"
#ifdef FL_IS_ESP32

#include "fl/channels/bus.h"
#include "fl/channels/clockless_encoders.h"
#include "fl/channels/bus_traits.h"
#include "fl/channels/manager.h"
#include "fl/log/log.h"
#include "platforms/esp/32/feature_flags/enabled.h"
#include "fl/stl/shared_ptr.h"
#include "platforms/shared/spi_hw_1.h"
#include "fl/channels/adapters/spi_channel_adapter.h"
#include "fl/stl/noexcept.h"

// Platform detection for I2S/LCD_SPI drivers
#include "platforms/esp/is_esp.h"

// Include per-driver bus_traits.h (each is internally guarded by its
// FASTLED_ESP32_HAS_* macro and degrades to an empty header when the
// corresponding driver is not enabled on this platform). The bus_traits
// headers transitively include the concrete driver headers we need.
#if FASTLED_ESP32_HAS_I2S_LCD_CAM
// IWYU pragma: begin_keep
#include "i2s/bus_traits.h"
// IWYU pragma: end_keep
#endif
#if FASTLED_ESP32_HAS_I2S
// IWYU pragma: begin_keep
#include "i2s_spi/bus_traits.h"
// IWYU pragma: end_keep
#endif
#if FASTLED_ESP32_HAS_LCD_SPI
// IWYU pragma: begin_keep
#include "lcd_spi/bus_traits.h"
// IWYU pragma: end_keep
#endif

namespace fl {

namespace detail {

/// @brief Engine priority constants for ESP32
/// Force macros (FASTLED_ESP32_FORCE_*) boost a driver to priority 100.
constexpr int PRIORITY_FORCE = 100;  ///< Priority used by FASTLED_ESP32_FORCE_* macros
#if defined(FASTLED_ESP32_FORCE_I2S_LCD_CAM)
constexpr int PRIORITY_I2S = PRIORITY_FORCE; ///< FORCED highest by FASTLED_ESP32_FORCE_I2S_LCD_CAM
#else
constexpr int PRIORITY_I2S = 1;      ///< Low priority (I2S LCD_CAM driver - ESP32-S3 only, experimental)
#endif
// Note: I2S_SPI and LCD_SPI are mutually exclusive -- I2S_SPI targets
// ESP32dev only (original ESP32), LCD_SPI targets ESP32-S3 only.
// Equal priorities are safe since they never coexist on the same platform.
#if defined(FASTLED_ESP32_FORCE_I2S_SPI)
constexpr int PRIORITY_I2S_SPI = PRIORITY_FORCE; ///< FORCED highest by FASTLED_ESP32_FORCE_I2S_SPI
#else
constexpr int PRIORITY_I2S_SPI = 10; ///< Native I2S parallel SPI driver (ESP32dev, true SPI chipsets)
#endif
// FastLED#3576 Phase 1 -- second clockless bank on I2S0 ("I2S0",
// FLEX_IO instance 1). One below the primary I2S1 engine so channels
// fill bank 1's 16 lanes first, then overflow here (then RMT).
constexpr int PRIORITY_I2S_BANK2 = 9;
#if defined(FASTLED_ESP32_FORCE_LCD_SPI)
constexpr int PRIORITY_LCD_SPI = PRIORITY_FORCE; ///< FORCED highest by FASTLED_ESP32_FORCE_LCD_SPI
#else
constexpr int PRIORITY_LCD_SPI = 10; ///< Native LCD_CAM SPI driver (ESP32-S3, true SPI chipsets)
#endif
#if defined(FASTLED_ESP32_FORCE_LCD_CLOCKLESS)
constexpr int PRIORITY_LCD_CLOCKLESS = PRIORITY_FORCE; ///< FORCED highest by FASTLED_ESP32_FORCE_LCD_CLOCKLESS
#else
constexpr int PRIORITY_LCD_CLOCKLESS = 2; ///< LCD_CAM clockless driver (ESP32-S3, outranks legacy I2S)
#endif

/// @brief Add HW SPI drivers if supported by platform (UNIFIED VERSION)
static void addSpiHardwareIfPossible(ChannelManager& manager) FL_NO_EXCEPT {
    FL_DBG("ESP32: Registering unified HW SPI channel driver");

    fl::vector<fl::shared_ptr<SpiHwBase>> controllers;
    fl::vector<int> priorities;
    fl::vector<const char*> names;

    // ========================================================================
    // Collect SpiHw1 controllers (priority: 5)
    // Note: SpiHw16 (I2S parallel) replaced by I2S_SPI/LCD_SPI channel drivers
    // ========================================================================
    const auto& hw1Controllers = SpiHw1::getAll();
    FL_DBG("ESP32: Found " << hw1Controllers.size() << " SpiHw1 controllers");

    for (const auto& ctrl : hw1Controllers) {
        if (ctrl) {
            controllers.push_back(ctrl);
            priorities.push_back(5);
            names.push_back(ctrl->getName());  // "SPI2" or "SPI3"
        }
    }

    // ========================================================================
    // Create unified adapter with all controllers
    // ========================================================================
    if (!controllers.empty()) {
        auto adapter = SpiChannelEngineAdapter::create(
            controllers,
            priorities,
            names,
            "SPI_UNIFIED"
        );

        if (adapter) {
            // Register with highest priority found
            int maxPriority = priorities[0];
            for (size_t i = 1; i < priorities.size(); i++) {
                if (priorities[i] > maxPriority) {
                    maxPriority = priorities[i];
                }
            }

            manager.addDriver(maxPriority, adapter);

            FL_DBG("ESP32: Registered unified SPI driver with " << controllers.size() << " controllers (priority " << maxPriority << ")");
        } else {
            FL_WARN("ESP32: Failed to create unified SPI adapter");
        }
    } else {
        FL_DBG("ESP32: No SPI hardware controllers available");
    }
}

// Each addXxxIfPossible delegates to BusTraits<Bus::X>::instancePtr() so the
// legacy auto-init path and the new fl::enableDrivers<>() opt-in API share the
// SAME singleton driver instance. Without this unification, calling
// enableDriver<Bus::FLEX_IO, 0>() after the legacy auto-init created a *second*
// PARLIO driver instance, which then tried to claim the PARLIO peripheral
// twice. Phase 4 documented this caveat; Phase 5a (this commit) fixes it.

/// @brief Add I2S_SPI driver if supported by platform (ESP32dev true SPI)
static void addI2sSpiIfPossible(ChannelManager& manager) FL_NO_EXCEPT {
#if FASTLED_ESP32_HAS_I2S
    auto driver = BusTraits<Bus::FLEX_IO, 0>::instancePtr();
    if (driver) {
        manager.addDriver(PRIORITY_I2S_SPI, driver);
        FL_DBG("ESP32: Added I2S_SPI driver (priority " << PRIORITY_I2S_SPI << ")");
    } else {
        FL_DBG("ESP32: I2S_SPI driver creation deferred (no ESP peripheral yet)");
    }
    // FastLED#3576 Phase 1 -- second clockless bank on I2S0 (FLEX_IO
    // instance 1, name "I2S0"). Registered one priority below the
    // primary so the manager fills I2S1's 16 lanes first and overflows
    // the 17th+ clockless channel here. Hardware contention with the
    // clocked-SPI use of I2S0 is arbitrated at initialize() time by the
    // port-claim registry -- whichever mode wins, the loser's channels
    // fall through to RMT.
    auto bank2 = BusTraits<Bus::FLEX_IO, 1>::instancePtr();
    if (bank2) {
        manager.addDriver(PRIORITY_I2S_BANK2, bank2);
        FL_DBG("ESP32: Added I2S0 second-bank driver (priority " << PRIORITY_I2S_BANK2 << ")");
    }
#else
    (void)manager;
#endif
}

/// @brief Add LCD_SPI driver if supported by platform (ESP32-S3 true SPI)
static void addLcdSpiIfPossible(ChannelManager& manager) FL_NO_EXCEPT {
#if FASTLED_ESP32_HAS_LCD_SPI
    BusTraits<Bus::FLEX_IO, 0>::registerWithManager();
    auto driver = manager.findDriverByName(fl::string::from_literal("LCD_SPI"));
    if (driver) {
        manager.addDriver(PRIORITY_LCD_SPI, driver);
        FL_DBG("ESP32-S3: Added LCD_SPI driver (priority " << PRIORITY_LCD_SPI << ")");
    } else {
        FL_DBG("ESP32-S3: LCD_SPI driver creation deferred (no ESP peripheral yet)");
    }
#else
    (void)manager;
#endif
}

/// @brief Add LCD_CAM clockless driver if supported (ESP32-S3, replaces misnamed I2S)
static void addLcdClocklessIfPossible(ChannelManager& manager) FL_NO_EXCEPT {
#if FASTLED_ESP32_HAS_LCD_SPI
    BusTraits<Bus::FLEX_IO, 0>::registerWithManager();
    auto driver = manager.findDriverByName(fl::string::from_literal("LCD_CLOCKLESS"));
    if (driver) {
        manager.addDriver(PRIORITY_LCD_CLOCKLESS, driver);
        FL_DBG("ESP32-S3: Added LCD_CLOCKLESS driver (priority " << PRIORITY_LCD_CLOCKLESS << ")");
    } else {
        FL_DBG("ESP32-S3: LCD_CLOCKLESS driver creation deferred");
    }
#else
    (void)manager;
#endif
}

/// @brief Add I2S LCD_CAM driver if supported by platform
static void addI2sIfPossible(ChannelManager& manager) FL_NO_EXCEPT {
#if FASTLED_ESP32_HAS_I2S_LCD_CAM
    // I2S LCD_CAM driver uses LCD_CAM peripheral via I80 bus (ESP32-S3 only).
    // Experimental driver - uses transpose encoding for parallel LED output.
    BusTraits<Bus::FLEX_IO, 0>::registerWithManager();
    auto driver = manager.findDriverByName(fl::string::from_literal("LCD_CLOCKLESS"));
    if (driver) {
        manager.addDriver(PRIORITY_I2S, driver);
        FL_DBG("ESP32-S3: Added I2S LCD_CAM driver (priority " << PRIORITY_I2S << ")");
    } else {
        FL_DBG("ESP32-S3: I2S LCD_CAM driver creation failed");
    }
#else
    (void)manager;  // Suppress unused parameter warning
#endif
}

} // namespace detail

namespace platforms {

void registerNativeSpiDriver() FL_NO_EXCEPT {
    auto& manager = ChannelManager::registry();
    if (!manager.findDriverByName(fl::string::from_literal("SPI_UNIFIED"))) {
        detail::addSpiHardwareIfPossible(manager);
    }
}

/// @brief Initialize channel drivers for ESP32 (no-op, post-#2428).
///
/// Drivers do NOT auto-register with `ChannelManager`. Only the
/// platform-default driver TU (named by the legacy clockless controller's
/// Phase 5b pre-bind via `BusTraits<DefaultBus<Chipset>>::instancePtr()`)
/// links into the binary. Users who need additional drivers at runtime call
/// `fl::enableDrivers<fl::Bus::X, ...>()` or `FastLED.enableAllDrivers()`.
void initChannelDrivers() FL_NO_EXCEPT {
    // Intentionally empty. See `fl::enableDrivers<>()` / `enableAllDrivers()`
    // for the opt-in registration path.
}

/// @brief Install the clockless pipelines of the unified parallel-IO engines.
///
/// Called from every clockless channel construction (see
/// fl/channels/clockless_encoders.h). On classic ESP32 and ESP32-S3 the
/// unified FLEX_IO engine is also the default SPI bus; until this runs, SPI-only
/// programs never reference the clockless encode path and the linker drops
/// it (#4793).
void enableClocklessEncoders() FL_NO_EXCEPT {
#if FASTLED_ESP32_HAS_I2S
    ChannelEngineI2sEsp32Dev::enableClockless();
#endif
#if FASTLED_ESP32_HAS_LCD_SPI
    detail::enableLcdClockless();
#endif
}

} // namespace platforms

} // namespace fl

#endif // FL_IS_ESP32
