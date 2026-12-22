#pragma once

// IWYU pragma: private

#include "platforms/esp/is_esp.h"

#include "fl/stl/stdint.h"
#include "fl/stl/static_assert.h"
// IWYU pragma: begin_keep
#include "soc/gpio_reg.h"
// IWYU pragma: end_keep

#include "fl/stl/compiler_control.h"
#include "platforms/esp/esp_version.h"
#include "fl/system/fastpin.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
#include "platforms/delaycycles.h"
#include "platforms/esp/32/core/clock_cycles.h"
#include "platforms/shared/spi_bitbang/bitbang_pin.h"

FL_DISABLE_WARNING_PUSH
FL_DISABLE_WARNING_DEPRECATED_REGISTER
namespace fl {
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpragmas"
#pragma GCC diagnostic ignored "-Wvolatile"

#ifdef FL_FASTPIN_HAS_NO_PINMAP
// Keep the board's validity policy while forcing GPIO through the core API.
template<u8 PIN, u32 MASK, bool VALIDPIN> class _ESPPIN : public NoPinMapPin<PIN> {
public:
  static constexpr bool validpin() FL_NO_EXCEPT { return VALIDPIN; }
  static void setOutput() FL_NO_EXCEPT {
    FL_STATIC_ASSERT(validpin(), "This pin has been marked as an invalid pin");
    NoPinMapPin<PIN>::setOutput();
  }
};
#else
template<u8 PIN, u32 MASK, bool VALIDPIN> class _ESPPIN {
public:
  typedef volatile u32 * port_ptr_t;
  typedef u32 port_t;

  static constexpr bool validpin() FL_NO_EXCEPT { return VALIDPIN; }

#ifndef GPIO_OUT1_REG
  static constexpr u32 GPIO_REG = GPIO_OUT_REG;
  static constexpr u32 GPIO_BIT_SET_REG = GPIO_OUT_W1TS_REG;
  static constexpr u32 GPIO_BIT_CLEAR_REG = GPIO_OUT_W1TC_REG;
  #else
  static constexpr u32 GPIO_REG = PIN < 32 ? GPIO_OUT_REG : GPIO_OUT1_REG;
  static constexpr u32 GPIO_BIT_SET_REG = PIN < 32 ? GPIO_OUT_W1TS_REG : GPIO_OUT1_W1TS_REG;
  static constexpr u32 GPIO_BIT_CLEAR_REG = PIN < 32 ? GPIO_OUT_W1TC_REG : GPIO_OUT1_W1TC_REG;
  #endif

  inline static void setOutput() FL_NO_EXCEPT {
      FL_STATIC_ASSERT(validpin(), "This pin has been marked as an invalid pin, common reasons includes it being a ground pin, read only, or too noisy (e.g. hooked up to the uart).");
      (fl::pinMode)(PIN, PinMode::Output);
  }
  inline static void setInput() FL_NO_EXCEPT { (fl::pinMode)(PIN, PinMode::Input); }

  inline static void hi() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      *sport() = MASK;
  }

  inline static void lo() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      *cport() = MASK;
  }

  inline static void set(FASTLED_REGISTER port_t val) FL_NO_EXCEPT __attribute__ ((always_inline)) {
      *port() = val;
  }

  inline static void strobe() FL_NO_EXCEPT __attribute__ ((always_inline)) { toggle(); toggle(); }

  inline static void toggle() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      // Never read-modify-write GPIO_OUT: a concurrent GPIO update could be
      // overwritten. Use the per-bit atomic set/clear registers instead.
      if (isset()) {
          lo();
      } else {
          hi();
      }
  }

  inline static void hi(FASTLED_REGISTER port_ptr_t port) FL_NO_EXCEPT __attribute__ ((always_inline)) { hi(); }
  inline static void lo(FASTLED_REGISTER port_ptr_t port) FL_NO_EXCEPT __attribute__ ((always_inline)) { lo(); }
  inline static void fastset(FASTLED_REGISTER port_ptr_t port, FASTLED_REGISTER port_t val) FL_NO_EXCEPT __attribute__ ((always_inline)) { *port = val; }

  inline static port_t hival() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      return (*port()) | MASK;
  }

  inline static port_t loval() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      return (*port()) & ~MASK;
  }

  inline static port_ptr_t port() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      return (port_ptr_t)GPIO_REG;
  }

  inline static port_ptr_t sport() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      return (port_ptr_t)GPIO_BIT_SET_REG;
  }

  inline static port_ptr_t cport() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      return (port_ptr_t)GPIO_BIT_CLEAR_REG;
  }

  inline static port_t mask() FL_NO_EXCEPT __attribute__ ((always_inline)) { return MASK; }

  inline static bool isset() FL_NO_EXCEPT __attribute__ ((always_inline)) {
      return (*port()) & MASK;
  }
};
#endif // FL_FASTPIN_HAS_NO_PINMAP

#define _FL_BIT(B) (1ULL << B)

#ifndef FASTLED_UNUSABLE_PIN_MASK

// CONFIG_IDF_TARGET_ESP32 was introduced in ESP-IDF v4.0
// For v3.x (where the macro doesn't exist), assume original ESP32
// For v4.0+, only use these settings when CONFIG_IDF_TARGET_ESP32 is defined
#if !ESP_IDF_VERSION_4_OR_HIGHER || defined(FL_IS_ESP_32DEV)
// 40 GPIO pins. ESPIDF defined 24, 28-31 as invalid and 34-39 as readonly
// GPIO 6-11 used by default for SPI flash.  GPIO 20 is invalid.
// NOTE: GPIO 1 & 3 commonly used for UART and may cause flashes when uploading.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(6) | _FL_BIT(7) | _FL_BIT(8) | _FL_BIT(9) | _FL_BIT(10) | _FL_BIT(11) | _FL_BIT(20))

#elif defined(FL_IS_ESP_32C3)
// 22 GPIO pins. ESPIDF defines all pins as valid
// GPIO 11-17 used by default for SPI flash
// NOTE: GPIO 20-21 commonly used for UART and may cause flashes when uploading.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(11) | _FL_BIT(12) | _FL_BIT(13) | _FL_BIT(14) | _FL_BIT(15) | _FL_BIT(16) | _FL_BIT(17))

#elif defined(FL_IS_ESP_32S2)
// 48 GPIO pins.  ESPIDF defines 22-25, 47 as invalid and 46-47 as readonly.s
// GPIO 27-32 used by default for SPI flash.
// NOTE: GPIO 37 & 38 commonly used for UART and may cause flashes when uploading.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(27) | _FL_BIT(28) | _FL_BIT(29) | _FL_BIT(30) | _FL_BIT(31) | _FL_BIT(32))

#elif defined(FL_IS_ESP_32S3)
// 49 GPIO pins. ESPIDF defineds 22-25 as invalid.
// GPIO 19-20 used for USB-JTAG and will break flashing if used.
// GPIO 27-32 used by default for SPI flash.
// NOTE: GPIO 43 & 44 commonly used for UART and may cause flashes when uploading.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(19) | _FL_BIT(20) | _FL_BIT(27) | _FL_BIT(28) | _FL_BIT(29) | _FL_BIT(30) | _FL_BIT(31) | _FL_BIT(32))

#elif defined(FL_IS_ESP_32C5)

// GPIO 13,14 (USB_D*), 15-18,20-22 (SPI flash), and 19 (VDD_SPI flash power
// supply by default; driving it browns out flash). Override
// FASTLED_UNUSABLE_PIN_MASK before FastLED.h on custom eFuse boards.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(13) | _FL_BIT(14) | _FL_BIT(15) | _FL_BIT(16) | _FL_BIT(17) | _FL_BIT(18) | _FL_BIT(19) | _FL_BIT(20) | _FL_BIT(21) | _FL_BIT(22))

#elif defined(FL_IS_ESP_32C6)

// GPIO 12/13 are native USB D-/D+ on ESP32-C6 USB-Serial/JTAG boards; using
// them as FastLED outputs can sever the active serial/upload connection.
// GPIO 24-26, 28-30 are SPI flash and 27 is VDD_SPI (flash power supply by
// default; driving it browns out flash). Override FASTLED_UNUSABLE_PIN_MASK
// before FastLED.h on custom eFuse boards.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(12) | _FL_BIT(13) | _FL_BIT(24) | _FL_BIT(25) | _FL_BIT(26) | _FL_BIT(27) | _FL_BIT(28) | _FL_BIT(29) | _FL_BIT(30))

#elif defined(FL_IS_ESP_32P4)
// 55 GPIO pins. ESPIDF defines all pins as valid.
// NOTE: GPIO 24 & 25 commonly used for USB and may cause flashes when uploading.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(24) | _FL_BIT(25))

#elif defined(FL_IS_ESP_32S31)
// GPIO 26-28 and 30-32 are typically used for SPI flash.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(26) | _FL_BIT(27) | _FL_BIT(28) | _FL_BIT(30) | _FL_BIT(31) | _FL_BIT(32))

#elif defined(FL_IS_ESP_32H2)
// 22 GPIO pins.  ESPIDF defines all pins as valid.
// GPIO 15-21 are typically reserved for SPI0/1 flash communication.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(15) | _FL_BIT(16) | _FL_BIT(17) | _FL_BIT(18) | _FL_BIT(19) | _FL_BIT(20) | _FL_BIT(21))
#elif defined(FL_IS_ESP_32C2)
// 21 GPIO pins (GPIO 0-20). ESPIDF defines all pins as valid.
// GPIO 11-17 are typically reserved for SPI flash and not recommended for other uses.
// NOTE: ESP32-C2 is a low-memory device - complex examples may not compile
#define FASTLED_UNUSABLE_PIN_MASK (0ULL | _FL_BIT(11) | _FL_BIT(12) | _FL_BIT(13) | _FL_BIT(14) | _FL_BIT(15) | _FL_BIT(16) | _FL_BIT(17))
#else
#warning Unknown ESP32 chip variant.  Only pins defined by ESP-IDF will be masked.
#define FASTLED_UNUSABLE_PIN_MASK (0ULL)
#endif



#endif

// NOTE: outside the FASTLED_UNUSABLE_PIN_MASK guard on purpose. A build that
// defines its own mask would otherwise skip this default and fall back to pin
// 3 -- reintroducing exactly the UART collision described below, but only for
// builds that customize the mask, which is the worst place for it to hide.
// Default data pin for examples -- see platforms/default_pins.h.
//
// Deliberately not 3. On ESP32 classic GPIO 3 is U0RXD, the pin Serial
// receives on; the mask comments above already flag "GPIO 1 & 3 commonly used
// for UART". Blink calls Serial.begin(), so the generic fallback of 3 would
// have an example drive an output onto its own console RX line. GPIO 3 is also
// a strapping pin on S3 (JTAG source select) and on H2.
//
// GPIO 4 is outside FASTLED_UNUSABLE_PIN_MASK for every variant above, is not
// a UART pin on any of them, and is not reserved for flash or USB-JTAG. It is
// a boot-strap pin on C6, which is harmless here: strapping pins are sampled
// at reset and are ordinary outputs afterwards.
//
// This is a compile-time default for examples, not a claim about any
// particular board's wiring. FastLED#4018 tracks the wider per-platform audit.
#ifndef FL_PIN_CLOCKLESS_1
#define FL_PIN_CLOCKLESS_1 4
#endif

// Default SPI pins for examples -- see platforms/default_pins.h.
//
// Deliberately not the generic 1/2 fallback: GPIO 1 is U0TXD on ESP32 classic,
// the pin Serial transmits on, and the mask comments above flag "GPIO 1 & 3
// commonly used for UART". A clocked chipset defaulting there drives its data
// line onto the console. GPIO 2 is a strapping pin on classic, C3 and H2.
//
// Per-variant, because no single pair is safe across the family: below GPIO 6
// everything is UART or strapping, 6-17 is flash on one variant or another,
// and above 17 exceeds the pin count on C2/C3. Each pair below is outside that
// variant's FASTLED_UNUSABLE_PIN_MASK, is not its UART, and is not a strapping
// pin for it.
//
// Not taken from the Arduino core's MOSI/SCK, though that was the first
// instinct: those are `static const uint8_t`, not macros, so `#if defined(MOSI)`
// is always false and the guard silently selects the fallback instead. Seven
// variants also set `MOSI = -1`, which would fail FastPin<>::validpin().
//
// Compile-time defaults for examples, not a claim about any board's wiring.
// FastLED#4022 tracks confirming these on hardware.
#if defined(FL_IS_ESP_32S2)
#define FL_PIN_SPI_DATA_1_DEFAULT 35
#define FL_PIN_SPI_CLOCK_1_DEFAULT 36
#elif defined(FL_IS_ESP_32S3)
#define FL_PIN_SPI_DATA_1_DEFAULT 11
#define FL_PIN_SPI_CLOCK_1_DEFAULT 12
#elif defined(FL_IS_ESP_32C3) || defined(FL_IS_ESP_32C2) || defined(FL_IS_ESP_32C5)
#define FL_PIN_SPI_DATA_1_DEFAULT 7
#define FL_PIN_SPI_CLOCK_1_DEFAULT 6
#elif defined(FL_IS_ESP_32C6)
#define FL_PIN_SPI_DATA_1_DEFAULT 19
#define FL_PIN_SPI_CLOCK_1_DEFAULT 18
#elif defined(FL_IS_ESP_32H2)
#define FL_PIN_SPI_DATA_1_DEFAULT 11
#define FL_PIN_SPI_CLOCK_1_DEFAULT 10
#elif defined(FL_IS_ESP_32P4)
#define FL_PIN_SPI_DATA_1_DEFAULT 23
#define FL_PIN_SPI_CLOCK_1_DEFAULT 22
#else
// ESP32 classic, and any variant this file does not recognise. 23/18 are the
// conventional VSPI MOSI/SCK and are free of flash, UART and strapping duty.
#define FL_PIN_SPI_DATA_1_DEFAULT 23
#define FL_PIN_SPI_CLOCK_1_DEFAULT 18
#endif

#ifndef FL_PIN_SPI_DATA_1
#define FL_PIN_SPI_DATA_1 FL_PIN_SPI_DATA_1_DEFAULT
#endif
#ifndef FL_PIN_SPI_CLOCK_1
#define FL_PIN_SPI_CLOCK_1 FL_PIN_SPI_CLOCK_1_DEFAULT
#endif



// SOC GPIO mask was not added until version IDF version 4.3.  Prior to this only ESP32 chip was supported, so only
// the value for ESP32
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(4, 3, 0) && !defined(SOC_GPIO_VALID_OUTPUT_GPIO_MASK)
// 0~39 except from 24, 28~31 are valid
#define SOC_GPIO_VALID_GPIO_MASK (0xFFFFFFFFFFULL & ~(0ULL | _FL_BIT(24) | _FL_BIT(28) | _FL_BIT(29) | _FL_BIT(30) | _FL_BIT(31)))
// GPIO >= 34 are input only
#define SOC_GPIO_VALID_OUTPUT_GPIO_MASK (SOC_GPIO_VALID_GPIO_MASK & ~(0ULL | _FL_BIT(34) | _FL_BIT(35) | _FL_BIT(36) | _FL_BIT(37) | _FL_BIT(38) | _FL_BIT(39)))

#endif


// Define mask of valid pins.  Start with the list of valid output pins from ESPIDF and remove unusable pins
#define _FL_VALID_PIN_MASK (u64(SOC_GPIO_VALID_OUTPUT_GPIO_MASK) & ~FASTLED_UNUSABLE_PIN_MASK)

#define _FL_PIN_VALID(PIN) ((_FL_VALID_PIN_MASK & (1ULL << PIN)) != 0)

#if defined(FL_IS_ESP_32C6)
FL_STATIC_ASSERT(!_FL_PIN_VALID(12), "ESP32-C6 GPIO12 is USB D- and must be invalid for FastLED output");
FL_STATIC_ASSERT(!_FL_PIN_VALID(13), "ESP32-C6 GPIO13 is USB D+ and must be invalid for FastLED output");
#endif

#define _FL_DEFPIN(PIN) template <> class FastPin<PIN> : public _ESPPIN<PIN, ((u32)1 << (PIN % 32)), _FL_PIN_VALID(PIN)> {};

// Define all possible pins.  If the pin is not valid for a particular ESP32 variant, the pin number
// will be shifted into the 192-255 range, in effect rendering it unusable.
_FL_DEFPIN( 0); _FL_DEFPIN( 1); _FL_DEFPIN( 2); _FL_DEFPIN( 3);
_FL_DEFPIN( 4); _FL_DEFPIN( 5); _FL_DEFPIN( 6); _FL_DEFPIN( 7);
_FL_DEFPIN( 8); _FL_DEFPIN( 9); _FL_DEFPIN(10); _FL_DEFPIN(11);
_FL_DEFPIN(12); _FL_DEFPIN(13); _FL_DEFPIN(14); _FL_DEFPIN(15);
_FL_DEFPIN(16); _FL_DEFPIN(17); _FL_DEFPIN(18); _FL_DEFPIN(19);
_FL_DEFPIN(20); _FL_DEFPIN(21); _FL_DEFPIN(22); _FL_DEFPIN(23);
_FL_DEFPIN(24); _FL_DEFPIN(25); _FL_DEFPIN(26); _FL_DEFPIN(27);
_FL_DEFPIN(28); _FL_DEFPIN(29); _FL_DEFPIN(30); _FL_DEFPIN(31);
_FL_DEFPIN(32); _FL_DEFPIN(33); _FL_DEFPIN(34); _FL_DEFPIN(35);
_FL_DEFPIN(36); _FL_DEFPIN(37); _FL_DEFPIN(38); _FL_DEFPIN(39);
_FL_DEFPIN(40); _FL_DEFPIN(41); _FL_DEFPIN(42); _FL_DEFPIN(43);
_FL_DEFPIN(44); _FL_DEFPIN(45); _FL_DEFPIN(46); _FL_DEFPIN(47);
_FL_DEFPIN(48); _FL_DEFPIN(49); _FL_DEFPIN(50); _FL_DEFPIN(51);
_FL_DEFPIN(52); _FL_DEFPIN(53); _FL_DEFPIN(54); _FL_DEFPIN(55);
_FL_DEFPIN(56); _FL_DEFPIN(57); _FL_DEFPIN(58); _FL_DEFPIN(59);
_FL_DEFPIN(60); _FL_DEFPIN(61); _FL_DEFPIN(62); _FL_DEFPIN(63);

#ifndef FL_FASTPIN_HAS_NO_PINMAP
#define HAS_HARDWARE_PIN_SUPPORT
#endif

/// Separates the data store from the clock edge, which can target the same
/// set/clear register. Espressif erratum CPU-3.3 (ESP32 v0.0, fixed in v1.0) can
/// lose consecutive writes to one address. The RISC-V fence includes device I/O,
/// which `fence rw, rw` in FL_MEMORY_BARRIER does not.
FASTLED_FORCE_INLINE void gpioStoreBarrier() FL_NO_EXCEPT {
#if defined(__XTENSA__)
    __asm__ __volatile__("memw" : : : "memory");
#else
    __asm__ __volatile__("fence" : : : "memory");
#endif
}

// FL_ESP32_ENABLE_FAST_SOFTWARE_SPI: optimized bit-bang software SPI pin policy (default 1).
// Opt-out: define it to 0 to fall back to the legacy bit-bang writer.
// Set it as a build flag (-D / build_flags), not a #define in the sketch: the
// value must match in every translation unit, including FastLED's own sources.
#ifndef FL_ESP32_ENABLE_FAST_SOFTWARE_SPI
#define FL_ESP32_ENABLE_FAST_SOFTWARE_SPI 1
#endif

/// The inline platform template avoids a call per clock phase; the visible
/// fl::delaycycles is only a declaration, defined out of line for 50 cycles or
/// fewer. Long waits use the cycle counter so they cannot expand to a NOP run.
/// Every ESP32 policy below uses it, or practical rates fail to link (#5067, #5393).
template <class Pin> struct Esp32BitbangDelay : BitbangPinDefaults<Pin> {
    template <fl::cycle_t CYCLES>
    FASTLED_FORCE_INLINE static void delay() FL_NO_EXCEPT {
        if (CYCLES > 32) {
            const u32 start = __clock_cycles();
            while (static_cast<u32>(__clock_cycles() - start) < static_cast<u32>(CYCLES)) {}
        } else {
            ::delaycycles<(CYCLES > 32 ? 0 : CYCLES)>();
        }
    }
};

#if !FL_ESP32_ENABLE_FAST_SOFTWARE_SPI
/// Opt-out (flag 0): GenericSoftwareSPIOutput keeps the FastLED 3.10.9 ESP32 writeBit()
/// pin sequence (writeBitEsp32Legacy), for mapped and no-pin-map pins.
template <u8 PIN> struct BitbangPin<FastPin<PIN>> : Esp32BitbangDelay<FastPin<PIN>> {
    static constexpr bool kEsp32LegacyWriteBit = true;
};
#endif  // !FL_ESP32_ENABLE_FAST_SOFTWARE_SPI

#if FL_ESP32_ENABLE_FAST_SOFTWARE_SPI && defined(FL_FASTPIN_HAS_NO_PINMAP)
/// Forced software pins write through the core API but keep the same delays.
template <u8 PIN> struct BitbangPin<FastPin<PIN>> : Esp32BitbangDelay<FastPin<PIN>> {};
#elif FL_ESP32_ENABLE_FAST_SOFTWARE_SPI
template <class Pin, u8 REAL_PIN, u32 MASK, bool VALID>
constexpr BitbangPinAccess esp32BitbangPinAccess(const _ESPPIN<REAL_PIN, MASK, VALID>*) FL_NO_EXCEPT {
    return bitbangPinAccess<Pin, _ESPPIN<REAL_PIN, MASK, VALID>>();
}
template <class Pin>
constexpr BitbangPinAccess esp32BitbangPinAccess(const void*) FL_NO_EXCEPT { return BitbangPinAccess::Default; }

/// Software SPI data updates are atomic per pin. Whole-port streaming stays off
/// because a port snapshot could overwrite concurrent GPIO updates.
template <u8 PIN> struct BitbangPin<FastPin<PIN>> : Esp32BitbangDelay<FastPin<PIN>> {
    static constexpr auto kPinAccess = esp32BitbangPinAccess<FastPin<PIN>>(static_cast<const FastPin<PIN>*>(nullptr));
    static constexpr bool kAtomicWrite = kPinAccess == BitbangPinAccess::Native;
    static constexpr bool kRequiresPinWrites = kPinAccess == BitbangPinAccess::Custom;
    template <u8 BIT>
    FASTLED_FORCE_INLINE static void write(u8 value) FL_NO_EXCEPT {
        writeImpl<BIT>(value, fl::integral_constant<bool, kAtomicWrite>());
    }

  private:
    template <u8 BIT>
    FASTLED_FORCE_INLINE static void writeImpl(u8 value, fl::integral_constant<bool, true>) FL_NO_EXCEPT {
        gpioStoreBarrier();
        writeBitSetClearNoBranch<BIT>(value, FastPin<PIN>::mask(), FastPin<PIN>::sport(), FastPin<PIN>::cport());
        gpioStoreBarrier();
    }
    template <u8 BIT>
    FASTLED_FORCE_INLINE static void writeImpl(u8 value, fl::integral_constant<bool, false>) FL_NO_EXCEPT {
        BitbangPinDefaults<FastPin<PIN>>::template write<BIT>(value);
    }
};
#endif  // FL_ESP32_ENABLE_FAST_SOFTWARE_SPI && FL_FASTPIN_HAS_NO_PINMAP

#pragma GCC diagnostic pop
}  // namespace fl

FL_DISABLE_WARNING_POP
