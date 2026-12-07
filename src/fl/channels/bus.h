#pragma once

/// @file bus.h
/// @brief Portable compile-time identifiers for LED channel buses.

#include "fl/channels/bus_features.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/stdint.h"
#include "platforms/is_platform.h"

#if defined(FL_IS_ESP32)
#include "platforms/esp/32/feature_flags/enabled.h"  // ok platform headers // IWYU pragma: keep
#endif

// Platform CMSIS/Arduino headers may define peripheral pointer macros that
// collide with Bus enumerators and qualified names such as Bus::SPI.
#pragma push_macro("UART")
#pragma push_macro("SPI")
#pragma push_macro("I2S")
#undef UART
#undef SPI
#undef I2S

namespace fl {

struct ClocklessChipset;
struct SpiChipsetConfig;

/// @brief Portable public bus selector.
enum class Bus : fl::u8 {
    AUTO = 0,
    BIT_BANG,
    UART,
    SPI,
    DUAL_SPI,
    QUAD_SPI,
    OCTAL_SPI,
    RMT,
    FLEX_IO,
};

template<typename Chipset> struct DefaultBus;

#if defined(FL_IS_STUB) || defined(FL_IS_WASM)

template<> struct DefaultBus<ClocklessChipset> {
    static constexpr Bus value = Bus::BIT_BANG;
};

template<> struct DefaultBus<SpiChipsetConfig> {
    static constexpr Bus value = Bus::BIT_BANG;
};

#elif defined(FL_IS_ESP32)

#if defined(FL_IS_ESP_32P4) || defined(FL_IS_ESP_32C6) || \
    defined(FL_IS_ESP_32H2) || defined(FL_IS_ESP_32C5)
template<> struct DefaultBus<ClocklessChipset> {
    static constexpr Bus value = Bus::FLEX_IO;
};
#elif FASTLED_ESP32_HAS_RMT
template<> struct DefaultBus<ClocklessChipset> {
    static constexpr Bus value = Bus::RMT;
};
#endif
// No RMT (ESP32-C2) or no soc_caps.h (IDF 3.x): there is no BusTraits<Bus::RMT>
// (see rmt_4/rmt_5 bus_traits.h, gated on the same flag), so
// DefaultBus<ClocklessChipset> stays unspecialized and the add(cfg) fallback
// binds nothing instead of naming a missing driver.

#if defined(FL_IS_ESP_32S3) || defined(FL_IS_ESP_32DEV) || \
    defined(FL_IS_ESP_32P4) || defined(FL_IS_ESP_32C6) || \
    defined(FL_IS_ESP_32H2) || defined(FL_IS_ESP_32C5)
template<> struct DefaultBus<SpiChipsetConfig> {
    static constexpr Bus value = Bus::FLEX_IO;
};
#else
template<> struct DefaultBus<SpiChipsetConfig> {
    static constexpr Bus value = Bus::BIT_BANG;
};
#endif

#elif defined(FL_IS_TEENSY_4X)

template<> struct DefaultBus<ClocklessChipset> {
    static constexpr Bus value = Bus::FLEX_IO;
};

template<> struct DefaultBus<SpiChipsetConfig> {
    static constexpr Bus value = Bus::FLEX_IO;
};

#elif defined(FL_IS_ARM_LPC)

// Only LPC845 has a channels-API clockless engine: USART+DMA by default
// (Bus::UART), or SCT+DMA under FASTLED_LPC_PWM_DMA (Bus::BIT_BANG, see
// drivers/sct_dma/bus_traits.h). LPC804 / LPC11xx / LPC15xx clockless output
// is the cycle-counted ClocklessController in clockless_arm_lpc.h, which is
// not a channel driver, and the shared BitBangChannelDriver cannot meet WS2812
// timing there, so DefaultBus<ClocklessChipset> stays unspecialized: the
// add(cfg) fallback then binds nothing instead of naming a missing BusTraits.
#if defined(FL_IS_ARM_LPC_845) && FASTLED_LPC_UART_DMA
template<> struct DefaultBus<ClocklessChipset> {
    static constexpr Bus value = Bus::UART;
};
#elif defined(FL_IS_ARM_LPC_845) && defined(FASTLED_LPC_PWM_DMA)
template<> struct DefaultBus<ClocklessChipset> {
    static constexpr Bus value = Bus::BIT_BANG;
};
#endif

// No LPC family has a channels-API SPI driver (no BusTraits<Bus::SPI>): the
// LPC8xx hardware SPI in spi_arm_lpc.h is a legacy SPIOutput, not a channel
// driver. DefaultBus<SpiChipsetConfig> stays unspecialized for the same reason.

#elif defined(FL_IS_RP2040) || defined(FL_IS_RP2350)

template<> struct DefaultBus<SpiChipsetConfig> {
    static constexpr Bus value = Bus::SPI;
};

#elif defined(FL_IS_ESP8266)

// ESP8266 has no peripheral engine wired through the channel API yet, so both
// chipset families resolve to the shared GPIO bit-bang driver
// (`src/platforms/shared/bitbang/bus_traits.h`). A native engine (I2S, see
// #4943) can replace the clockless default later. This is a template selection,
// not a code-enabling define: naming `Bus::AUTO` is what keeps the driver's
// translation unit, and the selection is fully type-checked either way.
template<> struct DefaultBus<ClocklessChipset> {
    static constexpr Bus value = Bus::BIT_BANG;
};

template<> struct DefaultBus<SpiChipsetConfig> {
    static constexpr Bus value = Bus::BIT_BANG;
};

#endif

template<Bus B> struct BusInstanceCount {
    static constexpr fl::u8 value = 1;
};

#if defined(FL_IS_TEENSY_4X)
template<> struct BusInstanceCount<Bus::FLEX_IO> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::SPI> { static constexpr fl::u8 value = 4; };
template<> struct BusInstanceCount<Bus::UART> { static constexpr fl::u8 value = 1; };
#elif defined(FL_IS_ESP_32S3)
template<> struct BusInstanceCount<Bus::FLEX_IO> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::SPI> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::UART> { static constexpr fl::u8 value = 3; };
#elif defined(FL_IS_ESP_32C6)
template<> struct BusInstanceCount<Bus::FLEX_IO> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::SPI> { static constexpr fl::u8 value = 1; };
template<> struct BusInstanceCount<Bus::UART> { static constexpr fl::u8 value = 2; };
#elif defined(FL_IS_ESP_32P4) && FASTLED_ESP32_HAS_LCD_RGB
template<> struct BusInstanceCount<Bus::FLEX_IO> { static constexpr fl::u8 value = 2; };
#elif defined(FL_IS_ESP_32DEV)
// Classic ESP32 (FastLED#3576 Phase 1): FLEX_IO instance 0 = I2S1
// primary clockless bank, instance 1 = I2S0 second bank ("I2S0",
// contended with the clocked-SPI driver via the port-claim registry).
template<> struct BusInstanceCount<Bus::FLEX_IO> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::SPI> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::UART> { static constexpr fl::u8 value = 2; };
#elif defined(FL_IS_ARM_LPC_845)
template<> struct BusInstanceCount<Bus::UART> { static constexpr fl::u8 value = 1; };
#elif defined(FL_IS_RP2350)
template<> struct BusInstanceCount<Bus::FLEX_IO> { static constexpr fl::u8 value = 3; };
template<> struct BusInstanceCount<Bus::SPI> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::UART> { static constexpr fl::u8 value = 2; };
#elif defined(FL_IS_RP2040)
template<> struct BusInstanceCount<Bus::FLEX_IO> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::SPI> { static constexpr fl::u8 value = 2; };
template<> struct BusInstanceCount<Bus::UART> { static constexpr fl::u8 value = 2; };
#endif

inline const char* busName(Bus b, fl::u8 which = 0) FL_NO_EXCEPT {
    (void)which;
    switch (b) {
        case Bus::AUTO:      return "AUTO";
        case Bus::BIT_BANG:  return "BIT_BANG";
        case Bus::UART:      return "UART";
        case Bus::SPI:       return "SPI";
        case Bus::DUAL_SPI:  return "DUAL_SPI";
        case Bus::QUAD_SPI:  return "QUAD_SPI";
        case Bus::OCTAL_SPI: return "OCTAL_SPI";
        case Bus::RMT:       return "RMT";
        case Bus::FLEX_IO:   return "FLEX_IO";
    }
    return "";
}

/// @brief Concrete ChannelManager driver name for a portable bus.
inline const char* busDriverName(Bus b, fl::u8 which = 0, bool spi = false) FL_NO_EXCEPT {
    switch (b) {
        case Bus::FLEX_IO:
#if defined(FL_IS_TEENSY_4X)
            (void)spi;
            return which == 0 ? "OBJECT_FLED" : "FLEX_IO";
#elif defined(FL_IS_ESP8266)
            // ESP8266 has no parallel-I/O bank; `Bus::FLEX_IO` names its native
            // I2S output engine (#4943), matching ESP32's I2S naming.
            (void)which;
            (void)spi;
            return "I2S";
#elif defined(FL_IS_RP2040) || defined(FL_IS_RP2350)
            (void)spi;
            if (which == 0) return "PIO0";
            if (which == 1) return "PIO1";
            #if defined(FL_IS_RP2350)
            if (which == 2) return "PIO2";
            #endif
            return "FLEX_IO_UNAVAILABLE";
#elif defined(FL_IS_ESP32)
#if defined(FL_IS_ESP_32P4)
            if (which >= BusInstanceCount<Bus::FLEX_IO>::value) return "FLEX_IO_UNAVAILABLE";
            if (which == 1) return "LCD_RGB";
#endif
#if FASTLED_HAS_PARLIO
            (void)which;
            (void)spi;
            return "PARLIO";
#elif FASTLED_HAS_LCD_SPI || FASTLED_HAS_LCD_CAM_CLOCKLESS
            (void)which;
            return spi ? "LCD_SPI" : "LCD_CLOCKLESS";
#elif FASTLED_HAS_I2S_SPI || FASTLED_HAS_I2S_LED
            (void)which;
            return spi ? "I2S_SPI" : "I2S";
#else
            (void)which;
            (void)spi;
            return "FLEX_IO";
#endif
#else
            (void)which;
            (void)spi;
            return "FLEX_IO";
#endif
        case Bus::AUTO:
        case Bus::BIT_BANG:
        case Bus::DUAL_SPI:
        case Bus::QUAD_SPI:
        case Bus::OCTAL_SPI:
        case Bus::RMT:
            (void)spi;
            return busName(b, which);
        case Bus::SPI:
#if defined(FL_IS_RP2040) || defined(FL_IS_RP2350)
            (void)spi;
            return which == 0 ? "SPI0" : "SPI1";
#else
            (void)spi;
            return busName(b, which);
#endif
        case Bus::UART:
            (void)spi;
#if defined(FL_IS_RP2040) || defined(FL_IS_RP2350)
            return which == 0 ? "UART0" : "UART1";
#elif defined(FL_IS_TEENSY_4X)
            (void)which;
            return "LPUART";
#else
            (void)which;
            return "UART";
#endif
    }
    return "";
}

FL_STATIC_ASSERT(static_cast<fl::u8>(Bus::FLEX_IO) == 8,
                 "Bus changed: update busName() and busDriverName()");

}  // namespace fl

#pragma pop_macro("I2S")
#pragma pop_macro("SPI")
#pragma pop_macro("UART")
