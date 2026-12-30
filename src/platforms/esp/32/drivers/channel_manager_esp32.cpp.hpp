// IWYU pragma: private

/// @file channel_manager_esp32.cpp
/// @brief ESP32-specific channel driver initialization
///
/// Drivers do not register themselves: `addLeds` links the default driver of the
/// chip, and a sketch names any other one. The priorities in use are in
/// fl/channels/bus_priorities.h.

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
