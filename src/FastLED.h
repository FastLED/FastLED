#pragma once

// IWYU pragma: private  // no IWYU recommend for internal apis, obviously you can use this
#ifndef __INC_FASTSPI_LED2_H
#define __INC_FASTSPI_LED2_H



#include "fl/stl/stdint.h"
#include "fl/system/dll.h"  // Will optionally compile in.
#include "platforms/is_platform.h"

// Other Arduino platforms need framework declarations before platform headers.
// ESP32 supplies those declarations through native SDK headers; an application's
// Arduino includes remain application-owned. fl/math/math.h below normalizes
// any math macros introduced by application or platform headers.
#if defined(ARDUINO) && !defined(FL_IS_ESP32)
#include "fl/system/arduino.h"
#endif

/// @file FastLED.h
/// central include file for FastLED, defines the CFastLED class/object

#if defined(FL_IS_GCC) || defined(FL_IS_CLANG)
#define FASTLED_HAS_PRAGMA_MESSAGE
#endif

/// Current FastLED version number, as an integer.
/// E.g. 3007001 for version "3.7.1", with:
/// * 1 digit for the major version
/// * 3 digits for the minor version
/// * 3 digits for the patch version
#define FASTLED_VERSION 3010010
#ifndef FASTLED_INTERNAL
#  ifdef  FASTLED_SHOW_VERSION
#    ifdef FASTLED_HAS_PRAGMA_MESSAGE
#      pragma message "FastLED version 3.010.010"
#    else
#      warning FastLED version 3.010.010  (Not really a warning, just telling you here.)
#    endif
#  endif
#endif
// ESP32 I2S Driver: `FASTLED_ESP32_I2S` used to opt into the Yves
// parallel-out clockless driver. Removed at FastLED#3526 Phase 2e — the
// modern unified engine on `Bus::FLEX_IO, 0` is now the only I2S path.
// Users who previously defined `-DFASTLED_ESP32_I2S=1` should drop the
// flag; clockless output still routes through RMT by default. If the
// modern I2S path is specifically desired, use
// `FastLED.setExclusiveDriver<fl::Bus::FLEX_IO, 0>()`.
// This and the next two are messages, not warnings, so that a build with
// -Werror still works.
#if defined(FASTLED_ESP32_I2S) && !defined(FASTLED_INTERNAL)
#pragma message("-DFASTLED_ESP32_I2S is removed (FastLED#3526 Phase 2e). Drop the flag; the modern I2S engine is now on Bus::FLEX_IO, 0. Runtime select via FastLED.setExclusiveDriver<fl::Bus::FLEX_IO, 0>().")
#endif

// ESP32 driver switches that stopped working in 3.10.4 (FastLED#5852). Drivers
// no longer register themselves, so there is no priority left to raise.
#if !defined(FASTLED_INTERNAL) &&                                              \
    (defined(FASTLED_USES_ESP32S3_I2S) || defined(FASTLED_ESP32_LCD_DRIVER) || \
     defined(FASTLED_ESP32_FORCE_I2S_LCD_CAM) ||                               \
     defined(FASTLED_ESP32_FORCE_LCD_CLOCKLESS))
#pragma message("FASTLED_USES_ESP32S3_I2S, FASTLED_ESP32_LCD_DRIVER, FASTLED_ESP32_FORCE_I2S_LCD_CAM and FASTLED_ESP32_FORCE_LCD_CLOCKLESS have no effect (FastLED#5852). Name the parallel driver instead: FastLED.addLeds<WS2812, PIN, GRB, fl::Bus::FLEX_IO>(leds, NUM_LEDS).")
#endif
#if !defined(FASTLED_INTERNAL) && (defined(FASTLED_ESP32_FORCE_I2S_SPI) ||     \
                                   defined(FASTLED_ESP32_FORCE_LCD_SPI))
#pragma message("FASTLED_ESP32_FORCE_I2S_SPI and FASTLED_ESP32_FORCE_LCD_SPI have no effect (FastLED#5852). Remove them: APA102 and other clocked strips use the parallel driver by default on ESP32, S3, P4, C5, C6 and H2, and bit-banging on C2, C3 and S2.")
#endif

// Pre-4.0 Teensy boards are end-of-life.
//
// Teensy LC and 3.0-3.6 are discontinued. FastLED still compiles for them and
// we still fix reported bugs, but they get no hardware validation -- see
// FastLED#3983, where bench testing is scoped to Teensy 4.0/4.1 only. Users on
// these boards should know they are on an unvalidated path before they debug
// something we cannot reproduce.
//
// Note the guard covers BOTH umbrellas: `FL_IS_TEENSY_3X` is only 3.0-3.6, and
// Teensy LC sits beside it rather than inside it (see
// platforms/arm/teensy/is_teensy.h). Testing 3X alone would silently miss the
// LC, which is the most end-of-life board of the set.
#if (defined(FL_IS_TEENSY_3X) || defined(FL_IS_TEENSY_LC)) &&                  \
    !defined(FASTLED_INTERNAL) && !defined(FL_TEENSY_EOL_SUPPRESS_WARNING)
#warning "This Teensy (pre-4.0) is out of production and FastLED no longer hardware-validates it. If you hit a problem, try FastLED 3.10.3, the last release verified against these boards, and please file a report at https://github.com/FastLED/FastLED/issues -- we do still fix these. Define FL_TEENSY_EOL_SUPPRESS_WARNING to silence this."
#endif

// Legacy RMT4 backend is ESP-IDF 4.x only.
//
// On IDF 5.x the legacy TX and RX implementations no longer build: RMTMEM is not
// exposed by the public headers, and both engines predate the current
// IChannelDriver / RmtRxChannel contracts. `-DFASTLED_RMT5=0` there produced a
// wall of unrelated compiler errors, and the old guard sent users chasing
// -DESP32_ARDUINO_NO_RGB_BUILTIN=1, which gets past the guard but not past the
// build. Reject the combination up front with one accurate diagnostic instead.
// RMT5 is already the IDF 5.x default, so nothing that builds today is lost.
// See FastLED#3936.
//
// Note the version test: FASTLED_RMT5 also defaults to 0 on IDF 4.x, where RMT4
// is the correct native backend and must keep building.
#if defined(FL_IS_ESP32)
#include "platforms/esp/esp_version.h"  // ok platform headers
#include "platforms/esp/32/feature_flags/enabled.h"  // ok platform headers
#include "platforms/esp/32/esp32_lazy_serial0_main.h"  // ok platform headers
#include "platforms/esp/32/esp32_usb_cdc_tx_timeout.h"  // ok platform headers
#if FASTLED_RMT5 == 0 && FASTLED_ESP32_HAS_RMT && ESP_IDF_VERSION_5_OR_HIGHER
#error "FASTLED_RMT5=0 (legacy RMT4 backend) is not supported on ESP-IDF 5.x or newer. Remove -DFASTLED_RMT5=0 to use the RMT5 backend, which is the default on this IDF. RMT4 remains available only when building against ESP-IDF 4.x. See https://github.com/FastLED/FastLED/issues/3936"
#endif
#endif


#if !defined(FASTLED_FAKE_SPI_FORWARDS_TO_FAKE_CLOCKLESS)
#if defined(FL_IS_WASM)
#define FASTLED_FAKE_SPI_FORWARDS_TO_FAKE_CLOCKLESS 1
#else
#define FASTLED_FAKE_SPI_FORWARDS_TO_FAKE_CLOCKLESS 0
#endif
#endif

// Platforms that register real hardware channel drivers (clockless and/or SPI).
// User-overridable: define before including FastLED.h to force on/off.
#if !defined(FASTLED_HAS_CHANNELS)
#if defined(FL_IS_ESP32) || defined(FL_IS_TEENSY_4X) || \
    defined(FL_IS_RP) || defined(FL_IS_STM32) || \
    defined(FL_IS_SAMD) || defined(FL_IS_NRF52)
#define FASTLED_HAS_CHANNELS 1
#else
#define FASTLED_HAS_CHANNELS 0
#endif
#endif

// Route SPI chipsets (APA102, SK9822, etc.) through the Channel API instead of
// legacy APA102Controller/SPIOutput. Only enabled on platforms where
// DATA_RATE_MHZ() returns Hz (not clock dividers) so that the SPI_DATA_RATE
// template parameter can be passed directly to the channel encoder.
#if !defined(FASTLED_SPI_USES_CHANNEL_API)
#if FASTLED_HAS_CHANNELS && (defined(FL_IS_ESP32) || defined(FL_IS_TEENSY_4X) || \
                            defined(FL_IS_RP2040) || defined(FL_IS_RP2350))
#define FASTLED_SPI_USES_CHANNEL_API 1
#else
#define FASTLED_SPI_USES_CHANNEL_API 0
#endif
#endif

#ifndef __PROG_TYPES_COMPAT__
/// avr-libc define to expose __progmem__ typedefs.
/// @note These typedefs are now deprecated!
/// @see https://www.nongnu.org/avr-libc/user-manual/group__avr__pgmspace.html
#define __PROG_TYPES_COMPAT__
#endif

#ifdef FL_IS_WASM
#include "platforms/wasm/js.h"  // ok platform headers
#include "platforms/wasm/led_sysdefs_wasm.h"  // ok platform headers
#include "platforms/wasm/compiler/Arduino.h"  // ok platform headers
#include "platforms/wasm/js_fetch.h"  // ok platform headers
#endif

#ifdef SmartMatrix_h
// IWYU pragma: begin_keep
#include <SmartMatrix.h>
// IWYU pragma: end_keep
#endif

#ifdef DmxSimple_h
// IWYU pragma: begin_keep
#include <DmxSimple.h>
// IWYU pragma: end_keep
#endif

#ifdef DmxSerial_h
// IWYU pragma: begin_keep
#include <DMXSerial.h>
// IWYU pragma: end_keep
#endif

#ifdef USE_OCTOWS2811
// IWYU pragma: begin_keep
#include <OctoWS2811.h>
// IWYU pragma: end_keep
#endif

// Convenience includes for sketch inclusion
#include "fl/task/executor.h"
#include "fl/system/sketch_macros.h"
#include "fl/channels/rx.h"
#include "fl/stl/array.h"
#include "fl/stl/vector.h"
#include "fl/stl/cstring.h"
#include "fl/system/pin.h"


#include "fl/stl/compiler_control.h"
#include "fl/stl/static_assert.h"
#include "cpp_compat.h"

#include "fastled_config.h"
#include "led_sysdefs.h"

// Include the internal FastLED header (provides core types without cycles)
#include "fl/system/fastled.h"

#include "fl/channels/channel.h"
#include "fl/channels/channel_events.h"
#include "fl/wdt/watchdog.h"  // for fl::Watchdog (FastLED.watchdog() accessor)
#include "fl/channels/manager.h"
#include "fl/channels/config.h"  // for ChannelConfig, MultiChannelConfig
#include "fl/channels/bus.h"          // for fl::Bus, fl::DefaultBus (Phase 3b, #2428)
#include "fl/channels/bus_info.h"     // for fl::deviceInfo (portable bus introspection)
#include "fl/channels/driver_bindings.h"  // for fl::bindDriver (FastLED.enable<>)
#include "fl/channels/bus_traits.h"   // for fl::BusTraits, fl::BusSupports (Phase 3b, #2428)
#include "fl/channels/clockless_bus_controller.h"
#include "fl/channels/channel_typed.h"  // for fl::TypedChannel<B, Chipset> (Phase 3b, #2428)
#include "fl/channels/slim_spi_bridge_controller.h"  // for fl::SlimSpiBridgeController (#4585)
#include "fl/channels/rx/channel.h"
#include "fl/stl/type_traits.h"  // for fl::true_type/false_type (SPI addLeds<> dispatch, #4585)

#include "fl/audio/input.h"
#include "fl/audio/audio_processor.h"

// CFastLED::add(UIAudio&) only needs the name, which audio_manager.h forward
// declares; the full UI headers (and the JSON UI they pull in on host/wasm)
// are provided to sketches by the convenience block at the bottom of this
// file, not to every library TU.
#include "fl/audio/audio_manager.h"

// ============================================================================
// C STRING FUNCTION USING DECLARATIONS
// ============================================================================

/// Memory functions are available in fl:: namespace via fl/stl/cstring.h
/// Using declarations cannot work because system headers define memset/memcpy/memmove
/// before FastLED.h is fully processed, causing signature conflicts even though
/// fl::size and ::size_t refer to the same underlying type.
/// Use fl::memset, fl::memcpy, fl::memmove directly

// Utility functions
#include "fastled_delay.h"
#include "bitswap.h"

#include "lib8tion.h"

// ============================================================================
// MATH FUNCTION USING DECLARATIONS
// ============================================================================

// fl/math/math.h normalizes macros introduced by application/platform headers.
// fl/stl/undef.h is intentionally re-includable for later normalization.

#include "controller.h"
#include "fastpin.h"
#include "fastspi_types.h"
#include "dmx.h"

#include "platforms.h"

// Default example pins; must follow platforms.h so board pin tables win.
#include "platforms/default_pins.h"

// Library Dependency Finder (LDF) hint headers
// These headers use #if 0 blocks to hint library dependencies to the LDF scanner
// without actually compiling the code. This works around LDF's limitation of scanning
// headers without evaluating preprocessor paths.
#include "platforms/ldf_headers.h"

// Pass 2 macro cleanup: fl/math/math.h includes fl/stl/undef.h which undefs any
// min/max/abs/round/radians/degrees/map macros re-introduced by platform headers above.
// Then provides type-safe fl:: replacements brought into global scope via using below.
#include "fl/math/math.h"

// Bring fl:: math functions into global namespace for Arduino compatibility
// Teensy platforms define their own template min/max in wiring.h (global namespace),
// so we skip bringing fl::min/fl::max into global scope to avoid ambiguity.
#if !defined(FL_IS_TEENSY)
using fl::min;
using fl::max;
#endif
using fl::abs;
using fl::radians;
using fl::degrees;

// Note: Arduino map() function is defined in global namespace (platforms/stub/Arduino.h)
// fl::map refers to the map container (red-black tree) and our map() function delegate.
#include "fastled_progmem.h"
#include "pixeltypes.h"
#include "hsv2rgb.h"
#include "colorutils.h"
#include "pixelset.h"
#include "colorpalettes.h"

#include "noise.h"
#include "power_mgt.h"
#include "fl/channels/power_prepass.h"

#include "fastspi.h"
#include "chipsets.h"
#include "fl/chipsets/analog.h"
#include "fl/system/engine_events.h"

#include "fl/gfx/leds.h"
#include "fl/gfx/rgbw.h"  // RGBW mode config (wrapped on CFastLED below)
#include "fl/color/rgbw.h"  // colorimetric profile facade

// clockless.h removed - BulkClockless API has been superseded by Channel API

// SPI chipset enumeration (modern type-safe enum class)
#include "fl/chipsets/spi_chipsets.h"

/// Backwards compatibility enum - allows old code to use unscoped names (e.g., APA102 instead of fl::SpiChipset::APA102)
/// @deprecated Use fl::SpiChipset enum class instead for type safety
enum ESPIChipsets {
	LPD6803   = static_cast<int>(fl::SpiChipset::LPD6803),   ///< LPD6803 LED chipset
	LPD8806   = static_cast<int>(fl::SpiChipset::LPD8806),   ///< LPD8806 LED chipset
	WS2801    = static_cast<int>(fl::SpiChipset::WS2801),    ///< WS2801 LED chipset
	WS2803    = static_cast<int>(fl::SpiChipset::WS2803),    ///< WS2803 LED chipset
	SM16716   = static_cast<int>(fl::SpiChipset::SM16716),   ///< SM16716 LED chipset
	MY9221    = static_cast<int>(fl::SpiChipset::MY9221),    ///< MY9221 12-channel LED driver (dual-edge clocked; 4 RGB LEDs per chip)
	P9813     = static_cast<int>(fl::SpiChipset::P9813),     ///< P9813 LED chipset
	APA102    = static_cast<int>(fl::SpiChipset::APA102),    ///< APA102 LED chipset
	SK9822    = static_cast<int>(fl::SpiChipset::SK9822),    ///< SK9822 LED chipset
	SK9822HD  = static_cast<int>(fl::SpiChipset::SK9822HD),  ///< SK9822 LED chipset with 5-bit gamma correction
	DOTSTAR   = static_cast<int>(fl::SpiChipset::DOTSTAR),   ///< APA102 LED chipset alias
	DOTSTARHD = static_cast<int>(fl::SpiChipset::DOTSTARHD), ///< APA102HD LED chipset alias
	APA102HD  = static_cast<int>(fl::SpiChipset::APA102HD),  ///< APA102 LED chipset with 5-bit gamma correction
	HD107     = static_cast<int>(fl::SpiChipset::HD107),     ///< Same as APA102, but in turbo 40-mhz mode.
	HD107S    = static_cast<int>(fl::SpiChipset::HD107S),    ///< Marketed HD107S part name; alias of HD107.
	HD107HD   = static_cast<int>(fl::SpiChipset::HD107HD),   ///< Same as APA102HD, but in turbo 40-mhz mode.
	HD108     = static_cast<int>(fl::SpiChipset::HD108),     ///< 16-bit variant of HD107, always gamma corrected. No SD (standard definition) option available - all HD108s use gamma correction, and a non-gamma corrected version is not planned.
};

/// Smart Matrix Library controller type
/// @see https://github.com/pixelmatix/SmartMatrix
enum ESM { SMART_MATRIX };

/// Octo WS2811 LED Library controller types
/// @see https://www.pjrc.com/teensy/td_libs_OctoWS2811.html
/// @see https://github.com/PaulStoffregen/OctoWS2811
enum OWS2811 { OCTOWS2811,OCTOWS2811_400, OCTOWS2813};

/// WS2812Serial Library controller type
/// @see https://www.pjrc.com/non-blocking-ws2812-led-library/
/// @see https://github.com/PaulStoffregen/WS2812Serial
enum SWS2812 { WS2812SERIAL };

#ifdef HAS_PIXIE
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER> class PIXIE : public PixieController<DATA_PIN, RGB_ORDER> {};
#endif

#ifdef FL_CLOCKLESS_CONTROLLER_DEFINED
/// @addtogroup Chipsets
/// @{
/// @addtogroup ClocklessChipsets
/// @{

/// LED controller for WS2812 LEDs with GRB color order
/// @see WS2812Controller800Khz
template<fl::u8 DATA_PIN> class NEOPIXEL : public WS2812Controller800Khz<DATA_PIN, GRB> {};

/// @brief SM16703 controller class.
/// @copydetails SM16703Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER> 
class SM16703 : public SM16703Controller<DATA_PIN, RGB_ORDER> {};

/// @brief SM16824E controller class.
/// @copydetails SM16824EController
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER> 
class SM16824E : public SM16824EController<DATA_PIN, RGB_ORDER> {};

/// @brief TM1829 controller class.
/// @copydetails TM1829Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class TM1829 : public TM1829Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief TX1813N1 controller class (2020-package 3-in-1 RGB).
/// @details Protocol-compatible with TM1829 per reporter field-testing on
/// 2.2 mm × 2.2 mm 2020-package parts. Uses the TM1829 800 kHz timing.
/// @see TM1829Controller800Khz
/// @see https://github.com/FastLED/FastLED/issues/1362
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class TX1813N1 : public TM1829Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief TM1812 controller class.
/// @copydetails TM1809Controller800Khz
/// @note This legacy controller emits continuous RGB pixels. TM1812 RGBCCT
/// strips with two 5-channel pixels per 12-channel IC use the Channels API
/// with `fl::TIMING_TM1812_RGBWW_800KHZ`; see the RGBWW example.
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class TM1812 : public TM1809Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief TM1809 controller class.
/// @copydetails TM1809Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class TM1809 : public TM1809Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief TM1908 controller class.
/// @details Emits the normal-mode and maximum-current commands required by
/// the Titan Micro Electronics TM1908 V1.2 protocol before every RGB frame.
/// @copydetails TM1908Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class TM1908 : public TM1908Controller<DATA_PIN, RGB_ORDER> {};

/// @brief TM1804 controller class.
/// @copydetails TM1809Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class TM1804 : public TM1809Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief TM1803 controller class.
/// @copydetails TM1803Controller400Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class TM1803 : public TM1803Controller400Khz<DATA_PIN, RGB_ORDER> {}; 

/// @brief UCS1903 controller class.
/// @copydetails UCS1903Controller400Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class UCS1903 : public UCS1903Controller400Khz<DATA_PIN, RGB_ORDER> {};

/// @brief UCS1903B controller class.
/// @copydetails UCS1903BController800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class UCS1903B : public UCS1903BController800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief UCS1904 controller class.
/// @copydetails UCS1904Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class UCS1904 : public UCS1904Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief UCS2903 controller class.
/// @copydetails UCS2903Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class UCS2903 : public UCS2903Controller<DATA_PIN, RGB_ORDER> {};

/// @brief UCS7604 controller class (8-bit @ 800kHz).
/// @copydetails UCS7604Controller8bit
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class UCS7604 : public UCS7604Controller8bit<DATA_PIN, RGB_ORDER> {};

/// @brief UCS7604HD controller class (16-bit @ 800kHz).
/// @copydetails UCS7604Controller16bit
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class UCS7604HD : public UCS7604Controller16bit<DATA_PIN, RGB_ORDER> {};

/// @brief UCS7604HD_1600 controller class (16-bit @ 1600kHz).
/// High-speed variant of UCS7604HD with twice the data rate
/// @copydetails UCS7604Controller16bit1600
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class UCS7604HD_1600 : public UCS7604Controller16bit1600<DATA_PIN, RGB_ORDER> {};

/// @brief WS2812 controller class.
/// @copydetails WS2812Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2812 : public WS2812Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief WS2815 controller class.
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2815 : public WS2815Controller<DATA_PIN, RGB_ORDER> {};

/// @brief WS2816 controller class.
template <fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2816 : public WS2816Controller<DATA_PIN, RGB_ORDER> {};

/// @brief WS2852 controller class.
/// @copydetails WS2812Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2852 : public WS2812Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief WS2812B controller class.
/// @copydetails WS2812Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2812B : public WS2812Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief OptoSupply OSTW2020C1E controller class (2020-package RGB).
/// @details The manufacturer specifies an 800 Kbps, GRB/MSB-first protocol
/// compatible with WS2812 pulse timing and a reset interval greater than
/// 280us. The dedicated controller uses a 300us inter-frame wait.
/// @copydetails OSTW2020C1EController
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class OSTW2020C1E : public OSTW2020C1EController<DATA_PIN, RGB_ORDER> {};

/// @brief WS2812B-Mini-V3 controller class.
/// @copydetails WS2812BMiniV3Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2812BMiniV3 : public WS2812BMiniV3Controller<DATA_PIN, RGB_ORDER> {};

/// @brief WS2812B-V5 controller class (uses same timing as Mini-V3).
/// @copydetails WS2812BV5Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2812BV5 : public WS2812BV5Controller<DATA_PIN, RGB_ORDER> {};

/// @brief GS1903 controller class.
/// @copydetails GS1903Controller
/// @note Previously an alias for WS2812Controller800Khz. The GS1903 datasheet
///       specifies TH0=300ns / TH1=900ns with a ±50ns tolerance, so WS2812's
///       250ns / 875ns fell outside the window and worked only by margin.
///       See https://github.com/FastLED/FastLED/issues/739
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class GS1903 : public GS1903Controller<DATA_PIN, RGB_ORDER> {};

/// @brief SK6812 controller class.
/// @copydetails SK6812Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class SK6812 : public SK6812Controller<DATA_PIN, RGB_ORDER> {};

/// @brief LC8816E 12V RGBW controller class.
/// @details Enables 32-bit RGBW output automatically. The datasheet wire order
/// is GRBW, so use the default GRB order unless the physical strip differs.
/// @copydetails LC8816EController
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class LC8816E : public LC8816EController<DATA_PIN, RGB_ORDER> {};

/// @brief SK6812 WWA controller alias.
/// @details SK6812 WWA (Warm-White / White / Amber) strips use the same 800 kHz
/// timing and wire protocol as regular SK6812 RGB strips. The three bytes per
/// pixel are independent white/amber channel intensities instead of R/G/B.
/// Use the CRGB struct as a 3-byte carrier: \c leds[i].r → channel 1,
/// \c leds[i].g → channel 2, \c leds[i].b → channel 3 (check your strip's
/// physical ordering; swap \c RGB_ORDER if channels look transposed).
/// @see SK6812Controller
/// @see https://github.com/FastLED/FastLED/issues/1347
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class SK6812WWA : public SK6812Controller<DATA_PIN, RGB_ORDER> {};

/// @brief SK6822 controller class.
/// @copydetails SK6822Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class SK6822 : public SK6822Controller<DATA_PIN, RGB_ORDER> {};

/// @brief APA106 controller class.
/// @copydetails SK6822Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class APA106 : public SK6822Controller<DATA_PIN, RGB_ORDER> {};

/// @brief PL9823 controller class.
/// @copydetails PL9823Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class PL9823 : public PL9823Controller<DATA_PIN, RGB_ORDER> {};

/// @brief WS2811 controller class.
/// @copydetails WS2811Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2811 : public WS2811Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief WS2813 controller class.
/// @copydetails WS2813Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2813 : public WS2813Controller<DATA_PIN, RGB_ORDER> {};

/// @brief WS2814 RGBW controller class.
/// @details Enables RGBW output automatically with white in the fourth byte.
/// WS2814 owns this fixed wire format; explicit white-channel setters emit a
/// warning and are ignored.
/// @copydetails WS2814Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2814 : public WS2814Controller<DATA_PIN, RGB_ORDER> {};

/// @brief WS2818 RGB controller class.
/// @details Drives the primary data input. The chipset's backup input is wired
/// according to the strip or module datasheet and does not use a second
/// FastLED data-pin template argument.
/// @copydetails WS2818Controller
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2818 : public WS2818Controller<DATA_PIN, RGB_ORDER> {};

/// @brief APA104 controller class.
/// @copydetails WS2811Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class APA104 : public WS2811Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief WS2811_400 controller class.
/// @copydetails WS2811Controller400Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class WS2811_400 : public WS2811Controller400Khz<DATA_PIN, RGB_ORDER> {};

/// @brief GE8822 controller class.
/// @copydetails GE8822Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class GE8822 : public GE8822Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief GW6205 controller class.
/// @copydetails GW6205Controller800Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class GW6205 : public GW6205Controller800Khz<DATA_PIN, RGB_ORDER> {};

/// @brief GW6205_400 controller class.
/// @copydetails GW6205Controller400Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class GW6205_400 : public GW6205Controller400Khz<DATA_PIN, RGB_ORDER> {};

/// @brief LPD1886 controller class.
/// @copydetails LPD1886Controller1250Khz
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class LPD1886 : public LPD1886Controller1250Khz<DATA_PIN, RGB_ORDER> {};

/// @brief LPD1886_8BIT controller class.
/// @copydetails LPD1886Controller1250Khz_8bit
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class LPD1886_8BIT : public LPD1886Controller1250Khz_8bit<DATA_PIN, RGB_ORDER> {};

/// @brief UCS1912 controller class.
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER>
class UCS1912 : public UCS1912Controller<DATA_PIN, RGB_ORDER> {};

#if defined(DmxSimple_h) || defined(FASTLED_DOXYGEN)
/// @copydoc DMXSimpleController
template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER> class DMXSIMPLE : public DMXSimpleController<DATA_PIN, RGB_ORDER> {};
#endif
#if defined(DmxSerial_h) || defined(FASTLED_DOXYGEN)
/// @copydoc DMXSerialController
template<fl::EOrder RGB_ORDER> class DMXSERIAL : public DMXSerialController<RGB_ORDER> {};
#endif
#endif
/// @} ClocklessChipsets
/// @} Chipsets


/// Blockless output port enum
enum EBlockChipsets {
#ifdef PORTA_FIRST_PIN
	WS2811_PORTA,
	WS2813_PORTA,
	WS2811_400_PORTA,
	TM1803_PORTA,
	UCS1903_PORTA,
#endif
#ifdef PORTB_FIRST_PIN
	WS2811_PORTB,
	WS2813_PORTB,
	WS2811_400_PORTB,
	TM1803_PORTB,
	UCS1903_PORTB,
#endif
#ifdef PORTC_FIRST_PIN
	WS2811_PORTC,
	WS2813_PORTC,
	WS2811_400_PORTC,
	TM1803_PORTC,
	UCS1903_PORTC,
#endif
#ifdef PORTD_FIRST_PIN
	WS2811_PORTD,
	WS2813_PORTD,
	WS2811_400_PORTD,
	TM1803_PORTD,
	UCS1903_PORTD,
#endif
#ifdef HAS_PORTDC
	WS2811_PORTDC,
	WS2813_PORTDC,
	WS2811_400_PORTDC,
	TM1803_PORTDC,
	UCS1903_PORTDC,
#endif
};


/// Typedef for a power consumption calculation function. Used within
/// CFastLED for rescaling brightness before sending the LED data to
/// the strip with CFastLED::show().
/// @param scale the initial brightness scale value
/// @param data max power data, in milliwatts
/// @returns the brightness scale, limited to max power
typedef fl::u8 (*power_func)(fl::u8 scale, fl::u32 data);

/// @brief Flags for FastLED.clear() to control what state gets cleared/reset
///
/// These flags can be combined using bitwise OR (|) to clear multiple
/// settings at once. Each flag controls a different aspect of FastLED's
/// global state.
///
/// @code
/// // Clear only channels
/// FastLED.clear(ClearFlags::CHANNELS);
///
/// // Clear power settings and brightness
/// FastLED.clear(ClearFlags::POWER_SETTINGS | ClearFlags::BRIGHTNESS);
///
/// // Clear everything
/// FastLED.clear(ClearFlags::CHANNELS | ClearFlags::POWER_SETTINGS |
///               ClearFlags::BRIGHTNESS | ClearFlags::REFRESH_RATE |
///               ClearFlags::FPS_COUNTER | ClearFlags::CHANNEL_ENGINES);
/// @endcode
enum class ClearFlags : fl::u32 {
	NONE            = 0,       ///< Clear nothing (no-op)
	CHANNELS        = 1 << 0,  ///< Remove all channels from controller list
	POWER_SETTINGS  = 1 << 1,  ///< Reset power management (setMaxPowerInMilliWatts)
	BRIGHTNESS      = 1 << 2,  ///< Reset global brightness to 255
	REFRESH_RATE    = 1 << 3,  ///< Reset refresh rate limiting to unlimited
	FPS_COUNTER     = 1 << 4,  ///< Reset FPS tracking counter to 0
	CHANNEL_ENGINES = 1 << 5   ///< Clear all channel drivers from ChannelManager
};

/// Enable bitwise OR for ClearFlags
inline ClearFlags operator|(ClearFlags a, ClearFlags b) FL_NO_EXCEPT {
	return static_cast<ClearFlags>(static_cast<fl::u32>(a) | static_cast<fl::u32>(b));
}

/// Enable bitwise AND for ClearFlags
inline ClearFlags operator&(ClearFlags a, ClearFlags b) FL_NO_EXCEPT {
	return static_cast<ClearFlags>(static_cast<fl::u32>(a) & static_cast<fl::u32>(b));
}

/// Enable bitwise OR assignment for ClearFlags
inline ClearFlags& operator|=(ClearFlags& a, ClearFlags b) FL_NO_EXCEPT {
	a = a | b;
	return a;
}

/// High level controller interface for FastLED.
/// This class manages controllers, global settings, and trackings such as brightness
/// Refresh rate below which `show()` and `showColor()` turn temporal
/// dithering off, in Hertz.
///
/// Named because it was a bare `100` at both call sites, which meant the case
/// in `tests/unit/pixel_controller.cpp` that records the resulting cadence had to
/// carry its own copy of the number -- so changing the threshold moved the
/// behaviour without failing anything.
///
/// **This does not agree with the constants the cycle length comes from**, and
/// the gap is the point of naming it. `pixel_controller.h` derives
/// `UPDATES_PER_FULL_DITHER_CYCLE` as `MAX_LIKELY_UPDATE_RATE_HZ /
/// MIN_ACCEPTABLE_DITHER_RATE_HZ` = 400 / 50 = 8, so eight frames is the
/// number that makes a 400 Hz refresh complete a cycle at 50 Hz. At *this*
/// threshold an eight-frame cycle completes at 12.5 Hz -- a quarter of that
/// floor, and near the peak of human flicker sensitivity rather than above
/// it.
///
/// The refresh that would actually reach the floor is
/// `MAX_LIKELY_UPDATE_RATE_HZ`. Raising this to it would disable dithering
/// for most sketches, so it is a decision rather than a cleanup, and it is
/// left as it was. FastLED#4042 owns the flicker budget that settles it;
/// FastLED#4156 R8 asked for the cadence to be written down, and this is
/// where it now is.
#define FL_DITHER_ENABLE_MIN_REFRESH_HZ 100

/// and refresh rates, and provides access functions for driving led data to controllers
/// via the show() / showColor() / clear() methods.
/// This is instantiated as a global object with the name FastLED.
/// @nosubgrouping
class CFastLED {
	friend fl::PowerCodecPolicy fl::powerChannelCodecPolicy(
		const fl::CLEDController& controller) FL_NO_EXCEPT;
	// int m_nControllers;
	fl::u8  mScale;         ///< the current global brightness scale setting
	        fl::u16 mNFPS;          ///< tracking for current frames per second (FPS) value
	fl::u16 mMaxRefreshHz;  ///< frame-rate cap in Hz, 0 = unlimited (u16 saves 2 B over micros, #4788)
	fl::u32 mNPowerData;    ///< max power use parameter
	power_func mPPowerFunc;  ///< function for overriding brightness when using FastLED.show();
	fl::u8  mLastRequestedScale;  ///< brightness the last show()/showColor() was asked for
	fl::u8  mLastShownScale;      ///< brightness the last show()/showColor() applied, after the power limiter
	static fl::vector<fl::ChannelPtr>& channels() FL_NO_EXCEPT; ///< stored ChannelPtrs to keep them alive

public:
	CFastLED() FL_NO_EXCEPT;

	/// Initialize platform-specific subsystems
	///
	/// Performs one-time initialization of platform-specific hardware and subsystems.
	/// This is called automatically on first use but can be called explicitly to ensure
	/// initialization happens at a predictable time.
	///
	/// Safe to call multiple times - subsequent calls are no-ops.
	///
	/// Platform-specific initialization:
	/// - ESP32: Initializes channel bus manager (PARLIO/SPI/RMT/UART) and SPI bus manager
	/// - Other platforms: No-op (no initialization required)
	void init() FL_NO_EXCEPT;

	// Useful when you want to know when an event like onFrameBegin or onFrameEnd is happening.
	// This is disabled on AVR to save space.
	void addListener(fl::EngineEvents::Listener *listener) FL_NO_EXCEPT { fl::EngineEvents::addListener(listener); }
	void removeListener(fl::EngineEvents::Listener *listener) FL_NO_EXCEPT { fl::EngineEvents::removeListener(listener); }

	/// @brief Access the channel event system
	/// @return Reference to the ChannelEvents singleton
	/// @note Use to register callbacks for channel lifecycle events
	/// @code
	/// int id = FastLED.channelEvents().onChannelCreated.add([](const fl::IChannel& ch) { ... });
	/// @endcode
	static fl::ChannelEvents& channelEvents() FL_NO_EXCEPT;

	/// @brief Access the unified cross-platform watchdog timer.
	/// @return Reference to the Watchdog singleton
	/// @note See fl/wdt/watchdog.h and FastLED#2731. Tier 0 surface is universal.
	/// @code
	/// void setup() {
	///     FastLED.watchdog().begin(15000);  // arm with 15s timeout
	///     if (FastLED.watchdog().isInSafeMode()) { while (true) {} }
	/// }
	/// void loop() {
	///     doWork();
	///     FastLED.watchdog().feed();
	///     FastLED.watchdog().markCleanShutdown();
	/// }
	/// @endcode
	static fl::Watchdog& watchdog() FL_NO_EXCEPT;

	/// @name Manual Engine Events
	/// When FASTLED_MANUAL_ENGINE_EVENTS is defined, these methods allow manual control of engine events.
	/// When FASTLED_MANUAL_ENGINE_EVENTS is not defined, these events are triggered automatically by show().
	/// @{
	
	/// Manually trigger the begin frame event
	/// @note This is called automatically by show() unless FASTLED_MANUAL_ENGINE_EVENTS is defined
	void onBeginFrame() FL_NO_EXCEPT;
	
	/// Manually trigger the end show LEDs event
	/// @note This is called automatically by show() unless FASTLED_MANUAL_ENGINE_EVENTS is defined
	void onEndShowLeds() FL_NO_EXCEPT;
	
	/// @} Manual Engine Events

	/// Add a CLEDController instance to the world.  Exposed to the public to allow people to implement their own
	/// CLEDController objects or instances.  There are two ways to call this method (as well as the other addLeds()
	/// variations). The first is with 3 arguments, in which case the arguments are the controller, a pointer to
	/// led data, and the number of leds used by this controller.  The second is with 4 arguments, in which case
	/// the first two arguments are the same, the third argument is an offset into the CRGB data where this controller's
	/// CRGB data begins, and the fourth argument is the number of leds for this controller object.
	/// @param pLed the led controller being added
	/// @param data base pointer to an array of CRGB data structures
	/// @param nLedsOrOffset number of leds (3 argument version) or offset into the data array
	/// @param nLedsIfOffset number of leds (4 argument version)
	/// @returns a reference to the added controller
	static ::CLEDController &addLeds(::CLEDController *pLed, CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT;

	/// @name Channel API
	/// @{

	/// @brief Add a Channel-based LED controller (from ChannelPtr)
	///
	/// Registers a pre-created Channel instance with the FastLED controller list.
	/// Channels provide hardware-accelerated parallel LED output using platform-specific drivers.
	///
	/// @param channel Shared pointer to a Channel instance
	///
	/// Example:
	/// @code
	/// auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
	/// fl::ChannelConfig config(PIN_DATA, timing, fl::span<CRGB>(leds, NUM_LEDS), RGB);
	/// fl::ChannelPtr channel = fl::Channel::create(config);
	/// FastLED.add(channel);
	/// @endcode
	static void add(fl::ChannelPtr channel) FL_NO_EXCEPT;

	/// @brief Add LED channel with runtime configuration (from ChannelConfig)
	///
	/// Creates and registers a Channel-based LED controller with runtime-configurable timing.
	/// Returns a shared_ptr handle for later inspection, reconfiguration, or removal.
	/// FastLED retains its own reference until remove(channel) is called.
	///
	/// @param config Channel configuration (pin, timing, leds, rgb order, settings)
	/// @returns Shared pointer to Channel (extends CLEDController), or nullptr if unsupported
	/// @note Supported platforms: ESP32, ESP32-S2, ESP32-S3, ESP32-C3, ESP32-C6, ESP32-P4
	///
	/// Example:
	/// @code
	/// auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
	/// fl::ChannelConfig config(PIN_DATA, timing, fl::span<CRGB>(leds, NUM_LEDS), RGB);
	/// auto channel = FastLED.add(config);
	/// fill_solid(leds, NUM_LEDS, CRGB::Red);
	/// FastLED.show();
	/// FastLED.remove(channel);  // Unregister and release FastLED's reference
	/// @endcode
	static fl::ChannelPtr add(const fl::ChannelConfig& config) FL_NO_EXCEPT;

	/// Add a channel through one compile-time-selected driver (#4733).
	/// Bus::AUTO resolves to the platform default for Chipset. This path
	/// registers only that driver instead of the runtime all-driver bundle.
	/// Chipset defaults to ClocklessChipset for an erased ChannelConfig;
	/// pass SpiChipsetConfig explicitly for an erased clocked configuration.
	/// A chipset-family mismatch returns nullptr without registering anything.
	template<fl::Bus B, typename Chipset = fl::ClocklessChipset, fl::u8 Which = 0>
	FL_ALWAYS_INLINE fl::ChannelPtr add(const fl::ChannelConfig& config) FL_NO_EXCEPT {
		return addWithFactory(config, fl::TypedChannel<B, Chipset, Which>::factoryFor(config.chipset));
	}

	/// Add a typed configuration, deducing its chipset family.
	/// The template bus and instance take precedence over runtime bus options.
	template<fl::Bus B, typename Chipset, fl::u8 Which = 0>
	FL_ALWAYS_INLINE fl::ChannelPtr add(const fl::ChannelConfigOf<Chipset>& config) FL_NO_EXCEPT {
		const auto factory = fl::TypedChannel<B, Chipset, Which>::factoryFor(config.chipset);
		return addWithFactory(config.toErased(), factory);
	}

	template<fl::ProfileId Profile>
	static fl::ChannelPtr add(const fl::ChannelConfig& config) FL_NO_EXCEPT {
		fl::ChannelPtr channel = fl::Channel::create<Profile>(config);
		if (channel != nullptr) add(channel);
		return channel;
	}

	/// @brief Add multiple LED channels from a config array
	///
	/// Creates and registers multiple Channel-based LED controllers from an array of configurations.
	/// Returns handles for later inspection, reconfiguration, or removal.
	/// FastLED retains its own references until remove(channel) is called for each channel.
	///
	/// @param configs Span of ChannelConfig objects
	/// @returns Vector of ChannelPtrs (one per config), or empty elements if unsupported
	/// @note Supported platforms: ESP32, ESP32-S2, ESP32-S3, ESP32-C3, ESP32-C6, ESP32-P4
	///
	/// Example:
	/// @code
	/// auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
	/// fl::ChannelConfig configs[] = {
	///     fl::ChannelConfig(PIN1, timing, leds1, RGB),
	///     fl::ChannelConfig(PIN2, timing, leds2, RGB)
	/// };
	/// auto channels = FastLED.add(fl::span<const fl::ChannelConfig>(configs, 2));
	/// @endcode
	static fl::vector<fl::ChannelPtr> add(fl::span<const fl::ChannelConfig> configs) FL_NO_EXCEPT;

	/// @brief Add multiple LED channels from an initializer list
	///
	/// Creates and registers multiple Channel-based LED controllers from a brace-enclosed list.
	/// Returns handles for later inspection, reconfiguration, or removal.
	/// FastLED retains its own references until remove(channel) is called for each channel.
	///
	/// @param configs Initializer list of ChannelConfig objects
	/// @returns Vector of ChannelPtrs (one per config)
	///
	/// Example:
	/// @code
	/// auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
	/// auto channels = FastLED.add({
	///     fl::ChannelConfig(PIN1, timing, leds1, RGB),
	///     fl::ChannelConfig(PIN2, timing, leds2, RGB)
	/// });
	/// @endcode
	static fl::vector<fl::ChannelPtr> add(fl::initializer_list<fl::ChannelConfig> configs) FL_NO_EXCEPT;

	/// @brief Add multiple LED channels from a MultiChannelConfig
	///
	/// Creates and registers multiple Channel-based LED controllers from a MultiChannelConfig.
	/// Returns handles for later inspection, reconfiguration, or removal.
	/// FastLED retains its own references until remove(channel) is called for each channel.
	///
	/// @param multiConfig MultiChannelConfig containing multiple channel configurations
	/// @returns Vector of ChannelPtrs (one per config), or empty elements if unsupported
	/// @note Supported platforms: ESP32, ESP32-S2, ESP32-S3, ESP32-C3, ESP32-C6, ESP32-P4
	///
	/// Example:
	/// @code
	/// auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
	/// fl::MultiChannelConfig multiConfig = {
	///     fl::ChannelConfig(PIN1, timing, leds1, RGB),
	///     fl::ChannelConfig(PIN2, timing, leds2, RGB)
	/// };
	/// auto channels = FastLED.add(multiConfig);
	/// @endcode
	static fl::vector<fl::ChannelPtr> add(const fl::MultiChannelConfig& multiConfig) FL_NO_EXCEPT;

	/// @brief Add an RX channel with runtime configuration
	///
	/// Creates a first-class RX channel handle backed by the existing platform RX
	/// device layer. The returned object exposes RX-specific lifecycle methods such
	/// as begin(), wait(), decode(), and getRawEdgeTimes().
	///
	/// @param config RX channel configuration (pin, backend, capture settings)
	/// @returns Shared pointer to RxChannel
	static fl::RxChannelPtr addRx(const fl::RxChannelConfig& config) FL_NO_EXCEPT;

	/// @brief Add an audio input and return an auto-pumped Processor
	///
	/// Creates an audio input from the given config and sets up a scheduler task
	/// that automatically reads samples and feeds them to the Processor
	/// during FastLED.show(). The returned processor can be used to register
	/// event callbacks (onBeat, onVocalStart, etc.) without manual update() calls.
	///
	/// On platforms without audio hardware support, returns a no-op Processor
	/// (callbacks will never fire but the returned pointer is valid).
	///
	/// @param config Audio hardware configuration (e.g., Config::CreateInmp441(...))
	/// @return shared_ptr to Processor, or nullptr on failure
	///
	/// Example:
	/// @code
	/// auto config = fl::audio::Config::CreateInmp441(WS, SD, CLK, fl::Both);
	/// auto audio = FastLED.add(config);
	/// audio->setGain(2.0f);  // Optional: amplify input
	/// audio->onBeat([]{ /* pulse leds */ });
	/// @endcode
	static fl::shared_ptr<fl::audio::Processor> add(const fl::audio::Config& config) FL_NO_EXCEPT;

	/// @brief Add a pre-created audio input and return an auto-pumped Processor
	///
	/// This overload accepts a raw IInput, enabling unit tests and stub
	/// platforms to inject custom audio sources (e.g., MP3-decoded samples)
	/// without real hardware. Available on all platforms.
	///
	/// @param input Shared pointer to an IInput implementation
	/// @return shared_ptr to Processor, or nullptr if input is null
	///
	/// Example (test injection):
	/// @code
	/// auto fakeInput = fl::make_shared<MyTestAudioInput>();
	/// auto audio = FastLED.add(fakeInput);
	/// audio->onBeat([]{ /* test callback */ });
	/// @endcode
	static fl::shared_ptr<fl::audio::Processor> add(fl::shared_ptr<fl::audio::IInput> input) FL_NO_EXCEPT;

	/// @brief Add a UIAudio element and return an auto-pumped Processor
	///
	/// Convenience overload that extracts the audio input from a UIAudio widget.
	///
	/// @param uiAudio Reference to a UIAudio instance
	/// @return shared_ptr to Processor
	///
	/// Example:
	/// @code
	/// fl::UIAudio audio_ui("Audio Input");
	/// auto audio = FastLED.add(audio_ui);
	/// audio->onBeat([]{ /* pulse leds */ });
	/// @endcode
	static fl::shared_ptr<fl::audio::Processor> add(fl::UIAudio& uiAudio) FL_NO_EXCEPT;

	/// @brief Enroll every channel driver available on this platform with `ChannelManager`.
	///
	/// Convenience forwarder to `fl::enableAllDrivers()` (defined out-of-line
	/// in `src/platforms/channel_drivers.impl.cpp.hpp`, linked into libfastled). Use
	/// this to restore 3.10.3-style runtime driver flexibility — every driver
	/// is registered, any affinity string resolves at runtime.
	///
	/// **Tree-shaking (issue #2428).** The body lives in a single TU. If a
	/// sketch never calls `FastLED.enableAllDrivers()`, `-Wl,--gc-sections`
	/// drops that TU and transitively every `BusTraits<Bus::X>` /
	/// `registerWithManager()` / driver factory it references — the
	/// binary-size fix from #2420 / #2421 is preserved structurally, no
	/// "magic include" required at the call site.
	///
	/// Example:
	/// @code
	/// #include "FastLED.h"
	///
	/// void setup() {
	///     FastLED.enableAllDrivers();   // every platform driver registered
	///     fl::ChannelOptions opts; opts.mBus = fl::Bus::RMT;   // #2459
	///     FastLED.add(fl::ChannelConfig(..., opts));
	/// }
	/// @endcode
	static void enableAllDrivers() FL_NO_EXCEPT;

	/// @brief Enable one bus for the runtime `FastLED.add(cfg)` path.
	///
	/// Links only that bus's driver and defers constructing it until a
	/// channel first needs it. `fl::Bus::AUTO` names the platform default
	/// for `Chipset`. Returns `*this`, so calls chain:
	/// @code
	/// FastLED.enable<fl::Bus::RMT>().enable<fl::Bus::FLEX_IO>();
	/// FastLED.add(cfg);
	/// @endcode
	/// `add(cfg)` warns, rather than linking every driver, when the channel's
	/// bus was not enabled. `enableAllDrivers()` remains the catch-all.
	/// Legacy compatibility: if no bus was ever enabled, an AUTO-bus
	/// `add(cfg)` registers the platform default driver for its chipset
	/// family (as 3.10.9 did). An explicit `cfg.options.mBus` still
	/// requires `enable<>()` or `enableAllDrivers()`.
	template<fl::Bus B, typename Chipset = fl::ClocklessChipset, fl::u8 Which = 0>
	CFastLED& enable() FL_NO_EXCEPT {
		fl::bindDriver<B, Chipset, Which>();
		return *this;
	}

	/// @brief Remove a channel from the LED controller list
	///
	/// Removes the channel from the active controller list so it will no longer
	/// be updated by FastLED.show(). The channel object itself remains valid
	/// and can be re-added later if needed.
	///
	/// @param channel Shared pointer to a Channel instance
	/// @note Safe to call multiple times - no error if channel not in list
	/// @note The channel object is not destroyed, only removed from the list
	///
	/// Example:
	/// @code
	/// auto channel = FastLED.add(config);
	/// // ... use channel ...
	/// FastLED.remove(channel);  // Remove from controller list
	/// @endcode
	static void remove(fl::ChannelPtr channel) FL_NO_EXCEPT;

	/// @brief Remove the audio processor
	///
	/// Clears the stored audio processor if it matches the given processor.
	/// If this was the last shared_ptr, the processor and its associated
	/// mic/task will be destroyed via RAII.
	///
	/// @param processor Shared pointer to an Processor instance
	/// @note Safe to call multiple times - no-op if processor doesn't match
	static void remove(fl::shared_ptr<fl::audio::Processor> processor) FL_NO_EXCEPT;

	/// @}

	/// @name Adding analog PWM controllers
	/// Add a three-pin PWM controller for a non-addressable RGB LED or strip.
	/// The controller uses the first CRGB value and applies global brightness,
	/// color correction, and color temperature during FastLED.show().
	/// @param data pointer to one CRGB value for the complete analog output
	/// @param nLedsOrOffset number of CRGB values, or offset with nLedsIfOffset
	/// @param nLedsIfOffset number of CRGB values when an offset is supplied
	/// @tparam CHIPSET three-pin controller template, normally ANALOG_RGB
	/// @tparam RED_PIN PWM pin connected to the red channel
	/// @tparam GREEN_PIN PWM pin connected to the green channel
	/// @tparam BLUE_PIN PWM pin connected to the blue channel
	/// @{
	template<template<fl::u8, fl::u8, fl::u8> class CHIPSET,
	         fl::u8 RED_PIN, fl::u8 GREEN_PIN, fl::u8 BLUE_PIN>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset,
	                                  int nLedsIfOffset = 0) FL_NO_EXCEPT {
		static CHIPSET<RED_PIN, GREEN_PIN, BLUE_PIN> controller;
		return addLeds(&controller, data, nLedsOrOffset, nLedsIfOffset);
	}
	/// @}

	/// @name Adding SPI-based controllers
	/// Add an SPI based CLEDController instance to the world.
	///
	/// There are two ways to call this method (as well as the other addLeds() 
	/// variations).  The first is with 2 arguments, in which case the arguments are  a pointer to
	/// led data, and the number of leds used by this controller.  The second is with 3 arguments, in which case
	/// the first  argument is the same, the second argument is an offset into the CRGB data where this controller's
	/// CRGB data begins, and the third argument is the number of leds for this controller object.
	///
	/// @param data base pointer to an array of CRGB data structures
	/// @param nLedsOrOffset number of leds (3 argument version) or offset into the data array
	/// @param nLedsIfOffset number of leds (4 argument version)
	/// @tparam CHIPSET the chipset type
	/// @tparam DATA_PIN the optional data pin for the leds (if omitted, will default to the first hardware SPI MOSI pin)
	/// @tparam CLOCK_PIN the optional clock pin for the leds (if omitted, will default to the first hardware SPI clock pin)
	/// @tparam RGB_ORDER the rgb ordering for the leds (e.g. what order red, green, and blue data is written out in)
	/// @tparam SPI_DATA_RATE the data rate to drive the SPI clock at, defined using DATA_RATE_MHZ or DATA_RATE_KHZ macros
	/// @returns a reference to the added controller
	/// @{


	// Base template: Causes a compile-time error if an unsupported CHIPSET is used
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN>
	struct ClockedChipsetHelper {
	    // Default implementation, will be specialized for supported chipsets
		static const bool IS_VALID = false;
	};

	// Macro to define a mapping from the ESPIChipeset enum to the controller class
	// in it's various template configurations.
	#define _FL_MAP_CLOCKED_CHIPSET(CHIPSET_ENUM, CONTROLLER_CLASS)                              \
		template<fl::u8 DATA_PIN, fl::u8 CLOCK_PIN>                                              \
		struct ClockedChipsetHelper<CHIPSET_ENUM, DATA_PIN, CLOCK_PIN> {                           \
		    static const bool IS_VALID = true;                                                     \
			typedef CONTROLLER_CLASS<DATA_PIN, CLOCK_PIN> ControllerType;                          \
			/* Controller type with RGB_ORDER specified */                                         \
			template<fl::EOrder RGB_ORDER>															   \
			struct CONTROLLER_CLASS_WITH_ORDER {                                                   \
				typedef CONTROLLER_CLASS<DATA_PIN, CLOCK_PIN, RGB_ORDER> ControllerType;           \
			};                                                                                     \
			/* Controller type with RGB_ORDER and spi frequency specified */                       \
			template<fl::EOrder RGB_ORDER, fl::u32 FREQ>                                              \
			struct CONTROLLER_CLASS_WITH_ORDER_AND_FREQ {                                          \
				typedef CONTROLLER_CLASS<DATA_PIN, CLOCK_PIN, RGB_ORDER, FREQ> ControllerType;     \
			};                                                                                     \
		};

	// Define specializations for each supported CHIPSET
	// Note: Using unscoped enum values for backwards compatibility
	_FL_MAP_CLOCKED_CHIPSET(LPD6803, LPD6803Controller)
	_FL_MAP_CLOCKED_CHIPSET(LPD8806, LPD8806Controller)
	_FL_MAP_CLOCKED_CHIPSET(WS2801, WS2801Controller)
	_FL_MAP_CLOCKED_CHIPSET(WS2803, WS2803Controller)
	_FL_MAP_CLOCKED_CHIPSET(SM16716, SM16716Controller)
	_FL_MAP_CLOCKED_CHIPSET(MY9221, MY9221Controller)
	_FL_MAP_CLOCKED_CHIPSET(P9813, P9813Controller)

	// Both DOTSTAR and APA102 use the same controller class
	_FL_MAP_CLOCKED_CHIPSET(DOTSTAR, APA102Controller)
	_FL_MAP_CLOCKED_CHIPSET(APA102, APA102Controller)

	// Both DOTSTARHD and APA102HD use the same controller class
	_FL_MAP_CLOCKED_CHIPSET(DOTSTARHD, APA102ControllerHD)
	_FL_MAP_CLOCKED_CHIPSET(APA102HD, APA102ControllerHD)

	_FL_MAP_CLOCKED_CHIPSET(HD107, APA102Controller)
	_FL_MAP_CLOCKED_CHIPSET(HD107HD, APA102ControllerHD)

	_FL_MAP_CLOCKED_CHIPSET(HD108, HD108Controller)

	_FL_MAP_CLOCKED_CHIPSET(SK9822, SK9822Controller)
	_FL_MAP_CLOCKED_CHIPSET(SK9822HD, SK9822ControllerHD)


	#if FASTLED_FAKE_SPI_FORWARDS_TO_FAKE_CLOCKLESS
	/// Stubbed out platforms have unique challenges in faking out the SPI based controllers.
	/// Therefore for these platforms we will always delegate to the WS2812 clockless controller.
	/// This is fine because the clockless controllers on the stubbed out platforms are fake anyways.
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::u32 SPI_DATA_RATE, fl::Bus B = fl::Bus::AUTO> ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		// Instantiate the controller using ClockedChipsetHelper
		// Always USE WS2812 clockless controller since it's the common path.
		return addLeds<WS2812, DATA_PIN, RGB_ORDER, B>(data, nLedsOrOffset, nLedsIfOffset);
	}

	/// Add an SPI based CLEDController instance to the world.
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::Bus B = fl::Bus::AUTO> static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		// Always USE WS2812 clockless controller since it's the common path.
		return addLeds<WS2812, DATA_PIN, B>(data, nLedsOrOffset, nLedsIfOffset);
	}


	// The addLeds function using ChipsetHelper
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO>
	::CLEDController& addLeds(CRGB* data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		// Always USE WS2812 clockless controller since it's the common path.
		return addLeds<WS2812, DATA_PIN, RGB_ORDER, B>(data, nLedsOrOffset, nLedsIfOffset);
	}

	#endif  // FASTLED_FAKE_SPI_FORWARDS_TO_FAKE_CLOCKLESS (fake-SPI overloads)

	// Channel-API SPI entry points (#4585). Always declared (templates are only
	// instantiated on use) so host tests can pin the exact code path that
	// `addLeds<ESPIChipsets ...>()` takes when FASTLED_SPI_USES_CHANNEL_API=1,
	// even though the shared test PCH parses FastLED.h with the host default
	// (0). Under FASTLED_SPI_USES_CHANNEL_API the public addLeds<> overloads
	// below forward here verbatim.
	//
	// Compile-time dispatch (#4585, #4636): every SPI chipset routes through
	// the slim `fl::SlimSpiBridgeController`. MY9221 uses the bit-bang
	// `MY9221Controller` instead, because it is dual-edge (DDR) clocked and
	// cannot be carried as SPI bytes. No runtime `fl::Channel` is ever built
	// for legacy `addLeds<>`. C++11 has no `if constexpr`, so the two bodies
	// are separate overloads selected via a `fl::true_type`/`fl::false_type`
	// tag -- only the overload actually called gets instantiated, so the
	// never-taken branch never names `SlimSpiBridgeController<..., MY9221, ...>`.
	//
	// DATA_PIN / CLOCK_PIN / RATE / VARIANT exist only to key the
	// function-local statics exactly like the old per-`addLeds<>`-instantiation
	// `static ChannelPtr sChannel` was keyed: two strips of the same chipset on
	// different pins (or via different overloads) must get distinct controllers.
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::u32 RATE, int VARIANT,
	         fl::EOrder RGB_ORDER, fl::Bus B, fl::u8 B_WHICH>
	static ::CLEDController &addLedsSpiDispatch(CRGB *data, int nLedsOrOffset, int nLedsIfOffset,
	                                             const fl::SpiChipsetConfig &spiCfg, fl::true_type /*useSlim*/) FL_NO_EXCEPT {
		static fl::SlimSpiBridgeController<static_cast<fl::SpiChipset>(CHIPSET), RGB_ORDER, B, B_WHICH> sCtrl(spiCfg);
		return addLeds(&sCtrl, data, nLedsOrOffset, nLedsIfOffset);
	}

	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::u32 RATE, int VARIANT,
	         fl::EOrder RGB_ORDER, fl::Bus B, fl::u8 B_WHICH>
	static ::CLEDController &addLedsSpiDispatch(CRGB *data, int nLedsOrOffset, int nLedsIfOffset,
	                                             const fl::SpiChipsetConfig &spiCfg, fl::false_type /*isMY9221 -> bit-bang*/) FL_NO_EXCEPT {
		(void)spiCfg;
		static MY9221Controller<DATA_PIN, CLOCK_PIN, RGB_ORDER, (RATE ? RATE : DATA_RATE_MHZ(1))> sCtrl;
		// Register (and bind the LED buffer) only once per specialization; a
		// repeated call must not rebind the shared controller's buffer.
		static bool sRegistered = false;
		if (sRegistered) {
			return sCtrl;
		}
		sRegistered = true;
		return addLeds(&sCtrl, data, nLedsOrOffset, nLedsIfOffset);
	}

	// Only explicit-host slim controllers reference the native SPI driver, so
	// AUTO-host and MY9221 sketches never link the ESP-IDF SPI master stack.
	static void registerExplicitSpiHost(const fl::SpiChipsetConfig &spiCfg, fl::true_type /*useSlim*/) FL_NO_EXCEPT {
#if defined(FL_IS_ESP32)
		if (spiCfg.spiBus != fl::Esp32SpiBus::AUTO) {
			fl::platforms::registerNativeSpiDriver();
		}
#else
		(void)spiCfg;
#endif
	}

	static void registerExplicitSpiHost(const fl::SpiChipsetConfig &spiCfg, fl::false_type /*isMY9221*/) FL_NO_EXCEPT {
		(void)spiCfg;
	}

	/// Add an SPI based CLEDController via Channel API.
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::u32 SPI_DATA_RATE, fl::Bus B = fl::Bus::AUTO, fl::u8 B_WHICH = 0>
	::CLEDController &addLedsSpiChannel(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::SpiEncoder encoder = fl::SpiEncoder::spiEncoderForChipset(
			static_cast<fl::SpiChipset>(CHIPSET), SPI_DATA_RATE);
		fl::SpiChipsetConfig spiCfg(DATA_PIN, CLOCK_PIN, encoder);
		typedef typename fl::conditional<CHIPSET != MY9221, fl::true_type, fl::false_type>::type UseSlim;
		return addLedsSpiDispatch<CHIPSET, DATA_PIN, CLOCK_PIN, SPI_DATA_RATE, 0, RGB_ORDER, B, B_WHICH>(data, nLedsOrOffset, nLedsIfOffset, spiCfg, UseSlim());
	}

	/// Add an SPI controller with an explicit ESP-IDF SPI host.
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::u32 SPI_DATA_RATE, fl::Bus B = fl::Bus::AUTO, fl::u8 B_WHICH = 0>
	::CLEDController &addLedsSpiChannel(CRGB *data, int nLeds, fl::Esp32SpiBus spiBus) FL_NO_EXCEPT {
		fl::SpiEncoder encoder = fl::SpiEncoder::spiEncoderForChipset(
			static_cast<fl::SpiChipset>(CHIPSET), SPI_DATA_RATE);
		fl::SpiChipsetConfig spiCfg(DATA_PIN, CLOCK_PIN, encoder, spiBus);
		typedef typename fl::conditional<CHIPSET != MY9221, fl::true_type, fl::false_type>::type UseSlim;
		registerExplicitSpiHost(spiCfg, UseSlim());
		return addLedsSpiDispatch<CHIPSET, DATA_PIN, CLOCK_PIN, SPI_DATA_RATE, 1, RGB_ORDER, B, B_WHICH>(data, nLeds, 0, spiCfg, UseSlim());
	}

	/// Add an SPI based CLEDController via Channel API (default RGB order and speed).
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::Bus B = fl::Bus::AUTO, fl::u8 B_WHICH = 0>
	static ::CLEDController &addLedsSpiChannel(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::SpiEncoder encoder = fl::SpiEncoder::spiEncoderForChipset(
			static_cast<fl::SpiChipset>(CHIPSET));
		fl::SpiChipsetConfig spiCfg(DATA_PIN, CLOCK_PIN, encoder);
		// HD108 defaults to GRB; all other SPI chipsets default to RGB.
		constexpr fl::EOrder order =
			(static_cast<fl::SpiChipset>(CHIPSET) == fl::SpiChipset::HD108)
				? GRB : RGB;
		typedef typename fl::conditional<CHIPSET != MY9221, fl::true_type, fl::false_type>::type UseSlim;
		return addLedsSpiDispatch<CHIPSET, DATA_PIN, CLOCK_PIN, 0, 2, order, B, B_WHICH>(data, nLedsOrOffset, nLedsIfOffset, spiCfg, UseSlim());
	}

	/// Add an SPI based CLEDController via Channel API (default speed).
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO, fl::u8 B_WHICH = 0>
	::CLEDController& addLedsSpiChannel(CRGB* data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::SpiEncoder encoder = fl::SpiEncoder::spiEncoderForChipset(
			static_cast<fl::SpiChipset>(CHIPSET));
		fl::SpiChipsetConfig spiCfg(DATA_PIN, CLOCK_PIN, encoder);
		typedef typename fl::conditional<CHIPSET != MY9221, fl::true_type, fl::false_type>::type UseSlim;
		return addLedsSpiDispatch<CHIPSET, DATA_PIN, CLOCK_PIN, 0, 3, RGB_ORDER, B, B_WHICH>(data, nLedsOrOffset, nLedsIfOffset, spiCfg, UseSlim());
	}

	#if FASTLED_FAKE_SPI_FORWARDS_TO_FAKE_CLOCKLESS
	// Fake-SPI overloads declared above.
	#elif FASTLED_SPI_USES_CHANNEL_API

	/// Add an SPI based CLEDController via Channel API.
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::u32 SPI_DATA_RATE, fl::Bus B = fl::Bus::AUTO, fl::u8 B_WHICH = 0>
	::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		return addLedsSpiChannel<CHIPSET, DATA_PIN, CLOCK_PIN, RGB_ORDER, SPI_DATA_RATE, B, B_WHICH>(data, nLedsOrOffset, nLedsIfOffset);
	}

	/// Add an SPI controller with an explicit ESP-IDF SPI host.
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::u32 SPI_DATA_RATE, fl::Bus B = fl::Bus::AUTO, fl::u8 B_WHICH = 0>
	::CLEDController &addLeds(CRGB *data, int nLeds, fl::Esp32SpiBus spiBus) {
		return addLedsSpiChannel<CHIPSET, DATA_PIN, CLOCK_PIN, RGB_ORDER, SPI_DATA_RATE, B, B_WHICH>(data, nLeds, spiBus);
	}

	/// Add an SPI based CLEDController via Channel API (default RGB order and speed).
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::Bus B = fl::Bus::AUTO, fl::u8 B_WHICH = 0>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		return addLedsSpiChannel<CHIPSET, DATA_PIN, CLOCK_PIN, B, B_WHICH>(data, nLedsOrOffset, nLedsIfOffset);
	}

	/// Add an SPI based CLEDController via Channel API (default speed).
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO, fl::u8 B_WHICH = 0>
	::CLEDController& addLeds(CRGB* data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		return addLedsSpiChannel<CHIPSET, DATA_PIN, CLOCK_PIN, RGB_ORDER, B, B_WHICH>(data, nLedsOrOffset, nLedsIfOffset);
	}

	#else

	/// Add an SPI based CLEDController instance to the world (legacy path).
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::u32 SPI_DATA_RATE, fl::Bus B = fl::Bus::AUTO> ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		// Instantiate the controller using ClockedChipsetHelper
		typedef ClockedChipsetHelper<CHIPSET, DATA_PIN, CLOCK_PIN> CHIP;
		FL_STATIC_ASSERT(CHIP::IS_VALID, "Unsupported chipset");
		typedef typename CHIP::template CONTROLLER_CLASS_WITH_ORDER_AND_FREQ<RGB_ORDER, SPI_DATA_RATE>::ControllerType ControllerTypeWithFreq;
		static ControllerTypeWithFreq c;
		return addLeds(&c, data, nLedsOrOffset, nLedsIfOffset);
	}

	/// Add an SPI controller on a selected ESP-IDF host.
	/// @note SPI1 is reserved for flash/PSRAM; use SPI2 or SPI3.
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::u32 SPI_DATA_RATE, fl::Bus B = fl::Bus::AUTO>
	::CLEDController &addLeds(CRGB *data, int nLeds, fl::Esp32SpiBus spiBus) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		typedef ClockedChipsetHelper<CHIPSET, DATA_PIN, CLOCK_PIN> CHIP;
		FL_STATIC_ASSERT(CHIP::IS_VALID, "Unsupported chipset");
		typedef typename CHIP::template CONTROLLER_CLASS_WITH_ORDER_AND_FREQ<RGB_ORDER, SPI_DATA_RATE>::ControllerType ControllerTypeWithFreq;
		static ControllerTypeWithFreq c;
		c.setSpiBus(spiBus);
		return addLeds(&c, data, nLeds, 0);
	}

	/// Add an SPI based CLEDController instance to the world (legacy path).
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::Bus B = fl::Bus::AUTO> static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		typedef ClockedChipsetHelper<CHIPSET, DATA_PIN, CLOCK_PIN> CHIP;
		FL_STATIC_ASSERT(CHIP::IS_VALID, "Unsupported chipset");
		typedef typename CHIP::ControllerType ControllerType;
		static ControllerType c;
		return addLeds(&c, data, nLedsOrOffset, nLedsIfOffset);
	}

	/// Add an SPI based CLEDController instance to the world (legacy path).
	template<ESPIChipsets CHIPSET, fl::u8 DATA_PIN, fl::u8 CLOCK_PIN, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO>
	::CLEDController& addLeds(CRGB* data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		typedef ClockedChipsetHelper<CHIPSET, DATA_PIN, CLOCK_PIN> CHIP;
		FL_STATIC_ASSERT(CHIP::IS_VALID, "Unsupported chipset");
		typedef typename CHIP::template CONTROLLER_CLASS_WITH_ORDER<RGB_ORDER>::ControllerType ControllerTypeWithOrder;
		static ControllerTypeWithOrder c;
		return addLeds(&c, data, nLedsOrOffset, nLedsIfOffset);
	}
	#endif


#ifdef SPI_DATA
	template<ESPIChipsets CHIPSET, fl::Bus B = fl::Bus::AUTO> static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		return addLeds<CHIPSET, SPI_DATA, SPI_CLOCK, RGB, B>(data, nLedsOrOffset, nLedsIfOffset);
	}

	template<ESPIChipsets CHIPSET, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO> static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		return addLeds<CHIPSET, SPI_DATA, SPI_CLOCK, RGB_ORDER, B>(data, nLedsOrOffset, nLedsIfOffset);
	}

	template<ESPIChipsets CHIPSET, fl::EOrder RGB_ORDER, fl::u32 SPI_DATA_RATE, fl::Bus B = fl::Bus::AUTO> static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		return addLeds<CHIPSET, SPI_DATA, SPI_CLOCK, RGB_ORDER, SPI_DATA_RATE, B>(data, nLedsOrOffset, nLedsIfOffset);
	}

#endif
	/// @} Adding SPI based controllers

#ifdef FL_CLOCKLESS_CONTROLLER_DEFINED
	/// @brief Helper to unwrap controller pointer and call base addLeds
	/// This explicit helper function aids AVR GCC with template-dependent type resolution
	/// during two-phase name lookup, solving compilation issues on older compiler versions.
	template<typename ControllerType>
	static inline ::CLEDController& addLedsImpl(ControllerType* controller, CRGB *data, int nLedsOrOffset, int nLedsIfOffset) FL_NO_EXCEPT {
		::CLEDController* pLed = static_cast<::CLEDController*>(controller);
		return addLeds(pLed, data, nLedsOrOffset, nLedsIfOffset);
	}
	/// @name Adding 3-wire led controllers
	/// Add a clockless (aka 3-wire, also DMX) based CLEDController instance to the world.
	///
	/// There are two ways to call this method (as well as the other addLeds()
	/// variations). The first is with 2 arguments, in which case the arguments are  a pointer to
	/// led data, and the number of leds used by this controller.  The second is with 3 arguments, in which case
	/// the first  argument is the same, the second argument is an offset into the CRGB data where this controller's
	/// CRGB data begins, and the third argument is the number of leds for this controller object.
	///
	/// This method also takes 2 to 3 template parameters for identifying the specific chipset, data pin,
	/// RGB ordering, and SPI data rate
	///
	/// @param data base pointer to an array of CRGB data structures
	/// @param nLedsOrOffset number of leds (3 argument version) or offset into the data array
	/// @param nLedsIfOffset number of leds (4 argument version)
	/// @tparam CHIPSET the chipset type (required)
	/// @tparam DATA_PIN the data pin for the leds (required)
	/// @tparam RGB_ORDER the rgb ordering for the leds (e.g. what order red, green, and blue data is written out in)
	/// @returns a reference to the added controller
	/// @{

	/// Add a clockless based CLEDController instance to the world.
	template<template<fl::u8, fl::EOrder> class CHIPSET, fl::u8 DATA_PIN, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		using Controller = typename fl::detail::ClocklessBusController<CHIPSET<DATA_PIN, RGB_ORDER>, B>::type;
		static Controller c;
		return addLedsImpl(&c, data, nLedsOrOffset, nLedsIfOffset);
	}

	/// Add a clockless based CLEDController instance to the world.
	template<template<fl::u8, fl::EOrder> class CHIPSET, fl::u8 DATA_PIN, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		using Controller = typename fl::detail::ClocklessBusController<CHIPSET<DATA_PIN, RGB>, B>::type;
		static Controller c;
		return addLedsImpl(&c, data, nLedsOrOffset, nLedsIfOffset);
	}

	/// Add a clockless based CLEDController instance to the world.
	template<template<fl::u8> class CHIPSET, fl::u8 DATA_PIN, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		using Controller = typename fl::detail::ClocklessBusController<CHIPSET<DATA_PIN>, B>::type;
		static Controller c;
		return addLedsImpl(&c, data, nLedsOrOffset, nLedsIfOffset);
	}

	template<template<fl::u8> class CHIPSET, fl::u8 DATA_PIN, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(fl::Leds& leds, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		CRGB* rgb = leds;
		return addLeds<CHIPSET, DATA_PIN, B>(rgb, nLedsOrOffset, nLedsIfOffset);
	}

#if defined(__FASTLED_HAS_FIBCC) && (__FASTLED_HAS_FIBCC == 1)
	template<fl::u8 NUM_LANES, template<fl::u8 DATA_PIN, fl::EOrder RGB_ORDER> class CHIPSET, fl::u8 DATA_PIN, fl::EOrder RGB_ORDER=RGB, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLeds) {
		fl::busKeepAlive<B>();
		static fl::__FIBCC<CHIPSET, DATA_PIN, NUM_LANES, RGB_ORDER> c;
		return addLeds(&c, data, nLeds);
	}
#endif

	#ifdef FASTSPI_USE_DMX_SIMPLE
	template<EClocklessChipsets CHIPSET, fl::u8 DATA_PIN, fl::EOrder RGB_ORDER=RGB, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0)
	{
		fl::busKeepAlive<B>();
		switch(CHIPSET) {
			case DMX: { static DMXController<DATA_PIN> controller; return addLeds(&controller, data, nLedsOrOffset, nLedsIfOffset); }
		}
	}
	#endif
	/// @} Adding 3-wire led controllers
#endif

	/// @name Adding 3rd party library controllers
	/// Add a 3rd party library based CLEDController instance to the world.
	///
	/// There are two ways to call this method (as well as the other addLeds()
	/// variations).  The first is with 2 arguments, in which case the arguments are  a pointer to
	/// led data, and the number of leds used by this controller.  The second is with 3 arguments, in which case
	/// the first  argument is the same, the second argument is an offset into the CRGB data where this controller's
	/// CRGB data begins, and the third argument is the number of leds for this controller object. This class includes the SmartMatrix
	/// and OctoWS2811 based controllers
	///
	/// This method also takes 1 to 2 template parameters for identifying the specific chipset and
	/// RGB ordering.
	///
	/// @param data base pointer to an array of CRGB data structures
	/// @param nLedsOrOffset number of leds (3 argument version) or offset into the data array
	/// @param nLedsIfOffset number of leds (4 argument version)
	/// @tparam CHIPSET the chipset type (required)
	/// @tparam RGB_ORDER the rgb ordering for the leds (e.g. what order red, green, and blue data is written out in)
	/// @returns a reference to the added controller
	/// @{

	/// Add a 3rd party library based CLEDController instance to the world.
	template<template<fl::EOrder RGB_ORDER> class CHIPSET, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		static CHIPSET<RGB_ORDER> c;
		return addLeds(&c, data, nLedsOrOffset, nLedsIfOffset);
	}

	/// Add a 3rd party library based CLEDController instance to the world.
	template<template<fl::EOrder RGB_ORDER> class CHIPSET, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) FL_NO_EXCEPT {
		fl::busKeepAlive<B>();
		static CHIPSET<RGB> c;
		return addLeds(&c, data, nLedsOrOffset, nLedsIfOffset);
	}

#ifdef USE_OCTOWS2811
	/// Add a OCTOWS2811 based CLEDController instance to the world.
	/// @see https://www.pjrc.com/teensy/td_libs_OctoWS2811.html
	/// @see https://github.com/PaulStoffregen/OctoWS2811
	template<OWS2811 CHIPSET, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0)
	{
		fl::busKeepAlive<B>();
		switch(CHIPSET) {
			case OCTOWS2811: { static fl::COctoWS2811Controller<RGB_ORDER,WS2811_800kHz> controller; return addLeds(&controller, data, nLedsOrOffset, nLedsIfOffset); }
			case OCTOWS2811_400: { static fl::COctoWS2811Controller<RGB_ORDER,WS2811_400kHz> controller; return addLeds(&controller, data, nLedsOrOffset, nLedsIfOffset); }
#ifdef WS2813_800kHz
      case OCTOWS2813: { static fl::COctoWS2811Controller<RGB_ORDER,WS2813_800kHz> controller; return addLeds(&controller, data, nLedsOrOffset, nLedsIfOffset); }
#endif
		}
	}

	/// Add a OCTOWS2811 library based CLEDController instance to the world.
	/// @see https://www.pjrc.com/teensy/td_libs_OctoWS2811.html
	/// @see https://github.com/PaulStoffregen/OctoWS2811
	template<OWS2811 CHIPSET, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0)
	{
		return addLeds<CHIPSET,GRB,B>(data,nLedsOrOffset,nLedsIfOffset);
	}

#endif

#ifdef USE_WS2812SERIAL
	/// Add a WS2812Serial library based CLEDController instance to the world.
	/// @see https://www.pjrc.com/non-blocking-ws2812-led-library/
	/// @see https://github.com/PaulStoffregen/WS2812Serial
	template<SWS2812 CHIPSET, int DATA_PIN, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0)
	{
		fl::busKeepAlive<B>();
		static CWS2812SerialController<DATA_PIN,RGB_ORDER> controller;
		return addLeds(&controller, data, nLedsOrOffset, nLedsIfOffset);
	}
#endif

#ifdef SmartMatrix_h
	/// Add a SmartMatrix library based CLEDController instance to the world.
	/// @see https://github.com/pixelmatix/SmartMatrix
	template<ESM CHIPSET, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0)
	{
		fl::busKeepAlive<B>();
		switch(CHIPSET) {
			case SMART_MATRIX: { static CSmartMatrixController controller; return addLeds(&controller, data, nLedsOrOffset, nLedsIfOffset); }
		}
	}
#endif
	/// @} Adding 3rd party library controllers


#ifdef FASTLED_HAS_BLOCKLESS

	/// @name Adding parallel output controllers
	/// Add a block based CLEDController instance to the world.
	///
	/// There are two ways to call this method (as well as the other addLeds()
	/// variations).  The first is with 2 arguments, in which case the arguments are  a pointer to
	/// led data, and the number of leds used by this controller.  The second is with 3 arguments, in which case
	/// the first  argument is the same, the second argument is an offset into the CRGB data where this controller's
	/// CRGB data begins, and the third argument is the number of leds for this controller object.
	///
	/// This method also takes a 2 to 3 template parameters for identifying the specific chipset and rgb ordering
	/// RGB ordering, and SPI data rate
	///
	/// @param data base pointer to an array of CRGB data structures
	/// @param nLedsOrOffset number of leds (3 argument version) or offset into the data array
	/// @param nLedsIfOffset number of leds (4 argument version)
	/// @tparam CHIPSET the chipset/port type (required)
	/// @tparam NUM_LANES how many parallel lanes of output to write
	/// @tparam RGB_ORDER the rgb ordering for the leds (e.g. what order red, green, and blue data is written out in)
	/// @returns a reference to the added controller
	/// @{

	/// Add a block based parallel output CLEDController instance to the world.
	template<EBlockChipsets CHIPSET, int NUM_LANES, fl::EOrder RGB_ORDER, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		fl::busKeepAlive<B>();
		switch(CHIPSET) {
		#ifdef PORTA_FIRST_PIN
				case WS2811_PORTA: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTA_FIRST_PIN, fl::TIMING_WS2811_800KHZ_LEGACY, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case WS2811_400_PORTA: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTA_FIRST_PIN, fl::TIMING_WS2811_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
        case WS2813_PORTA: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTA_FIRST_PIN, fl::TIMING_WS2813, RGB_ORDER, 0, false>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case TM1803_PORTA: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTA_FIRST_PIN, fl::TIMING_TM1803_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case UCS1903_PORTA: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTA_FIRST_PIN, fl::TIMING_UCS1903_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
		#endif
		#ifdef PORTB_FIRST_PIN
				case WS2811_PORTB: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTB_FIRST_PIN, fl::TIMING_WS2811_800KHZ_LEGACY, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case WS2811_400_PORTB: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTB_FIRST_PIN, fl::TIMING_WS2811_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
        case WS2813_PORTB: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTB_FIRST_PIN, fl::TIMING_WS2813, RGB_ORDER, 0, false>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case TM1803_PORTB: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTB_FIRST_PIN, fl::TIMING_TM1803_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case UCS1903_PORTB: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTB_FIRST_PIN, fl::TIMING_UCS1903_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
		#endif
		#ifdef PORTC_FIRST_PIN
				case WS2811_PORTC: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTC_FIRST_PIN, fl::TIMING_WS2811_800KHZ_LEGACY, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case WS2811_400_PORTC: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTC_FIRST_PIN, fl::TIMING_WS2811_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
        case WS2813_PORTC: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTC_FIRST_PIN, fl::TIMING_WS2813, RGB_ORDER, 0, false>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case TM1803_PORTC: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTC_FIRST_PIN, fl::TIMING_TM1803_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case UCS1903_PORTC: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTC_FIRST_PIN, fl::TIMING_UCS1903_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
		#endif
		#ifdef PORTD_FIRST_PIN
				case WS2811_PORTD: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTD_FIRST_PIN, fl::TIMING_WS2811_800KHZ_LEGACY, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case WS2811_400_PORTD: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTD_FIRST_PIN, fl::TIMING_WS2811_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
        case WS2813_PORTD: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTD_FIRST_PIN, fl::TIMING_WS2813, RGB_ORDER, 0, false>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case TM1803_PORTD: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTD_FIRST_PIN, fl::TIMING_TM1803_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case UCS1903_PORTD: return addLeds(new fl::InlineBlockClocklessController<NUM_LANES, PORTD_FIRST_PIN, fl::TIMING_UCS1903_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
		#endif
		#ifdef HAS_PORTDC
				case WS2811_PORTDC: return addLeds(new fl::SixteenWayInlineBlockClocklessController<NUM_LANES, fl::TIMING_WS2811_800KHZ_LEGACY, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case WS2811_400_PORTDC: return addLeds(new fl::SixteenWayInlineBlockClocklessController<NUM_LANES, fl::TIMING_WS2811_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
        case WS2813_PORTDC: return addLeds(new fl::SixteenWayInlineBlockClocklessController<NUM_LANES, fl::TIMING_WS2813, RGB_ORDER, 0, false>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case TM1803_PORTDC: return addLeds(new fl::SixteenWayInlineBlockClocklessController<NUM_LANES, fl::TIMING_TM1803_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
				case UCS1903_PORTDC: return addLeds(new fl::SixteenWayInlineBlockClocklessController<NUM_LANES, fl::TIMING_UCS1903_400KHZ, RGB_ORDER>(), data, nLedsOrOffset, nLedsIfOffset);  // ok bare allocation
		#endif
		}
	}

	/// Add a block based parallel output CLEDController instance to the world.
	template<EBlockChipsets CHIPSET, int NUM_LANES, fl::Bus B = fl::Bus::AUTO>
	static ::CLEDController &addLeds(CRGB *data, int nLedsOrOffset, int nLedsIfOffset = 0) {
		return addLeds<CHIPSET,NUM_LANES,GRB,B>(data,nLedsOrOffset,nLedsIfOffset);
	}
	/// @} Adding parallel output controllers
#endif

	/// Set the global brightness scaling
	/// @param scale a 0-255 value for how much to scale all leds before writing them out
	void setBrightness(fl::u8 scale) FL_NO_EXCEPT { mScale = scale; }

	/// Get the current global brightness setting
	/// @returns the current global brightness value
	fl::u8 getBrightness() FL_NO_EXCEPT { return mScale; }

	/// @name Channel Bus Manager Controls
	/// Configure platform-specific channel bus drivers
	/// @{

	/// Enable or disable a channel driver by name at runtime
	/// @param name Driver name to control (case-sensitive, e.g., "RMT", "SPI", "PARLIO")
	/// @param enabled true to enable, false to disable
	/// @note Disabled drivers are skipped during selection
	/// @note Changes take effect immediately on next LED update
	/// @note On platforms without registered drivers, this is a safe no-op
	void setDriverEnabled(const char* name, bool enabled) FL_NO_EXCEPT;

	/// Register a single driver at a priority above the platform default
	/// (compile-time TU-linking variant).
	///
	/// Post-#2428 the default build does NOT auto-register every driver —
	/// only the platform-default driver TU links (via the legacy clockless
	/// `addLeds<>()` controller's `fl::SlimBridgeController` registration).
	/// This template provides the opt-in path to add another driver and
	/// have it win priority dispatch.
	///
	/// Naming `BusTraits<B>::instancePtr()` in the body is the ODR-use that
	/// links the driver TU; the registration with the manager happens at
	/// `kExclusivePriority` (a value above any platform default).
	///
	/// **Must be called before `addLeds<>` / `FastLED.add()`** so newly-
	/// constructed channels see the override during driver resolution.
	/// Legacy clockless `addLeds<>()` controllers route through
	/// `fl::SlimBridgeController<...>`, whose driver is fixed at compile
	/// time by its `DriverTraits` template parameter and registered with
	/// `ChannelManager` in the constructor -- this template does not
	/// rewrite already-constructed controllers.
	///
	/// @tparam B  Bus identifier. The caller must have the per-driver
	///            `bus_traits.h` visible at the call site (which provides
	///            the `BusTraits<B>` specialization).
	template<fl::Bus B, fl::u8 Which = 0>
	void setExclusiveDriver() FL_NO_EXCEPT {
		fl::channelManager().setExclusiveDriver<B, Which>();
	}

	/// Enable only one driver exclusively, runtime form (disables all others)
	/// @param bus Bus enum identifying the driver (typed, typo-safe)
	/// @return true if driver was found and set as exclusive, false otherwise
	/// @note Use for testing specific drivers or debugging
	/// @note Does NOT ODR-use `BusTraits<bus>::instancePtr()` — for compile-time
	///       TU-linking of a non-default driver, use the
	///       `setExclusiveDriver<fl::Bus B>()` template overload above.
	/// @note For drivers whose names aren't in the `fl::Bus` enum (mocks,
	///       custom third-party drivers, RPC-resolved names), use
	///       `fl::ChannelManager::instance().setExclusiveDriverByName(name)`
	///       directly.
	bool setExclusiveDriver(fl::Bus bus, fl::u8 which = 0) FL_NO_EXCEPT;

	/// Check if a driver is enabled by name
	/// @param name Driver name to query (case-sensitive)
	/// @return true if enabled, false if disabled or not registered
	bool isDriverEnabled(const char* name) const FL_NO_EXCEPT;

	/// Get count of registered channel drivers
	/// @return Total number of registered drivers (including unnamed ones)
	fl::size getDriverCount() const FL_NO_EXCEPT;

	/// Get full state of all registered channel drivers
	/// @return Span of driver info (sorted by priority descending)
	/// @note Returned span is valid until next call to any non-const method
	fl::span<const fl::DriverInfo> getDriverInfos() const FL_NO_EXCEPT;

	/// @} Channel Bus Manager Controls

	/// Wait for all channel bus transmissions to complete.
	/// @note Normal animation code does not need to call this after show(); the
	/// next frame waits before reusing driver-owned data.
	/// @note This overload waits indefinitely while cooperatively running system
	/// work. Use wait(timeout_ms) when the caller needs a bounded wait.
	/// @note Safe to call on all platforms (no-op on platforms without channel bus).
	void wait() FL_NO_EXCEPT;

	/// Wait for all channel bus transmissions to complete with timeout.
	/// @param timeout_ms Maximum milliseconds to wait (0 = wait forever).
	/// @return true if all drivers became READY, false if the timeout elapsed.
	bool wait(fl::u32 timeout_ms) FL_NO_EXCEPT;

	/// Set the maximum power to be used, given in volts and milliamps.
	/// @param volts how many volts the leds are being driven at (usually 5)
	/// @param milliamps the maximum milliamps of power draw you want
	inline void setMaxPowerInVoltsAndMilliamps(fl::u8 volts, fl::u32 milliamps) FL_NO_EXCEPT { setMaxPowerInMilliWatts(volts * milliamps); }

	/// Set the maximum power to be used, given in milliwatts
	/// @param milliwatts the max power draw desired, in milliwatts
	inline void setMaxPowerInMilliWatts(fl::u32 milliwatts) FL_NO_EXCEPT {
		mNPowerData = milliwatts;
#if FL_COLOR_PIPELINE_SHARED
		fl::activeFramePowerDispatch() = fl::framePowerDispatch();
		mPPowerFunc = fl::activeFramePowerDispatch()->showBrightness;
#else
		mPPowerFunc = static_cast<power_func>(&calculate_max_brightness_for_power_mW);
#endif
	}

	/// Lowest 5-bit current field the colour-managed APA102-HD path may use
	/// (B1's flicker floor, #4042). APA102's field is a secondary slow PWM:
	/// letting the joint code/field solve lower it buys low-light resolution
	/// at the cost of possible visible flicker at low field values. Default
	/// 31 holds the field fixed, which cannot add flicker; values are clamped
	/// to 1..31. SK9822-HD and chips without documented field semantics keep
	/// the field fixed whatever this says. Affects only channels bound to a
	/// colour profile.
	void setHdFieldFloor(fl::u8 min_field) FL_NO_EXCEPT;
	/// @see setHdFieldFloor()
	fl::u8 getHdFieldFloor() const FL_NO_EXCEPT;

	/// Brightness the most recent show() / showColor() actually applied,
	/// after the power limiter set by setMaxPowerInMilliWatts(). Equal to the
	/// requested brightness when no limit is set or the limit did not bind.
	/// 255 before the first frame.
	fl::u8 getLastShowBrightness() const FL_NO_EXCEPT;

	/// True if the power limiter lowered the brightness of the most recent
	/// show() / showColor() below what it was asked for. Lets a sketch with no
	/// serial console react to hitting its power budget.
	bool isPowerLimited() const FL_NO_EXCEPT;

	/// @name Power Model Configuration
	/// Configure LED power consumption for accurate power management
	/// @{

	/// Set custom RGB LED power consumption model
	/// @param model RGB power consumption model. The model's `exponent` field
	///        drives the brightness-to-power response, so channel weights and
	///        the response curve can be configured in a single call:
	///        @code
	///        FastLED.setPowerModel(PowerModelRGB(40, 40, 40, 2, 0.87f));
	///        @endcode
	/// @example FastLED.setPowerModel(PowerModelRGB(40, 40, 40, 2));
	inline void setPowerModel(const PowerModelRGB& model) FL_NO_EXCEPT {
		set_power_model(model);
	}

	/// Override the MCU's undimmable baseline draw (mW) charged against the
	/// power budget; 0 charges none. Default is per MCU family.
	/// @example FastLED.setMcuPowerMilliWatts(0);
	inline void setMcuPowerMilliWatts(fl::u16 mcu_mW) FL_NO_EXCEPT {
		set_mcu_power_mW(mcu_mW);
	}
	/// @return the MCU baseline draw (mW) currently charged
	inline fl::u16 getMcuPowerMilliWatts() const FL_NO_EXCEPT {
		return get_mcu_power_mW();
	}

	/// Set a non-linear brightness-to-power response exponent
	/// @param exponent 1.0 = linear (default), values below 1.0 model higher power at mid brightness
	/// @note Convenience wrapper: equivalent to setting `model.exponent` and
	///       calling `setPowerModel`. Prefer passing the exponent directly via
	///       `PowerModelRGB(r, g, b, d, e)` to set both in one step.
	/// @note `exponent <= 0` or values within 1e-4 of 1.0 fall back to linear
	///       (identity tables), ignoring the supplied value.
	/// @note This affects power estimation and limiting only, not rendered brightness.
	/// @note Only enabled when `SKETCH_HAS_LARGE_MEMORY==1`; smaller-memory targets keep legacy linear behavior.
	inline void setPowerScalingExponent(float exponent) FL_NO_EXCEPT {
		set_power_scaling_exponent(exponent);
	}

	/// Get the configured brightness-to-power response exponent
	/// @returns the current exponent. Defaults to 1.0 for linear scaling.
	/// @note Returns 1.0 when `SKETCH_HAS_LARGE_MEMORY==0`.
	inline float getPowerScalingExponent() const FL_NO_EXCEPT {
		return get_power_scaling_exponent();
	}

private:
    FL_NO_INLINE static fl::ChannelPtr addWithFactory(const fl::ChannelConfig&, fl::ChannelFactory) FL_NO_EXCEPT;

	// Forward shims for the tiered-wait spin budget (#2818). Full impl
	// lives in src/fl/channels/detail/wait_spin_budget.{h,cpp.hpp}.
	// Declared here so we don't drag the channel-detail include graph
	// into FastLED.h.
	static void _setWaitSpinBudgetUs(fl::u32 budget_us) FL_NO_EXCEPT;
	static fl::u32 _getWaitSpinBudgetUs() FL_NO_EXCEPT;
public:

	/// Override the channel-manager tiered-wait spin budget (microseconds).
	///
	/// `waitForReady()` and per-driver `waitForCondition()` use a tiered
	/// wait: instant check -> bounded microsecond spin -> cooperator yield.
	/// This setter changes the Tier-2 spin budget at runtime. Default is
	/// `FASTLED_WAIT_SPIN_BUDGET_US` (250 us).
	///
	/// Pass `0` to disable the spin tier entirely (always fall through to
	/// the cooperator yield - restores pre-#2818 behavior).
	///
	/// Higher values catch larger DMA tails inside the spin without paying
	/// the FreeRTOS >=1 ms tick floor, at the cost of busy-spinning the
	/// LED-pinned core. See #2815 for design rationale.
	inline void setWaitSpinBudgetUs(fl::u32 budget_us) FL_NO_EXCEPT {
		_setWaitSpinBudgetUs(budget_us);
	}

	/// Get the current tiered-wait spin budget (microseconds).
	inline fl::u32 getWaitSpinBudgetUs() const FL_NO_EXCEPT {
		return _getWaitSpinBudgetUs();
	}

	/// Set custom RGBW LED power consumption model
	/// @param model RGBW power consumption model
	/// @note Future API enhancement - currently uses RGB components only
	/// @example FastLED.setPowerModel(PowerModelRGBW(90, 70, 90, 100, 5));
	inline void setPowerModel(const PowerModelRGBW& model) FL_NO_EXCEPT {
		set_power_model(model);
	}

	/// Set custom RGBWW LED power consumption model
	/// @param model RGBWW power consumption model
	/// @note Future API enhancement - currently uses RGB components only
	/// @example FastLED.setPowerModel(PowerModelRGBWW(85, 65, 85, 95, 95, 5));
	inline void setPowerModel(const PowerModelRGBWW& model) FL_NO_EXCEPT {
		set_power_model(model);
	}

	/// Get current RGB power model
	/// @returns Current RGB power consumption model
	inline PowerModelRGB getPowerModel() const FL_NO_EXCEPT {
		return get_power_model();
	}

	/// Get estimated power consumption in milliwatts
	///
	/// Calculates the estimated power consumption based on current LED buffer contents,
	/// brightness setting, and configured power model. This provides visibility into
	/// power usage for monitoring and debugging.
	///
	/// @param apply_limiter If true (default), applies power limiting to calculate actual power.
	///                      If false, returns requested power before limiting.
	///
	/// @returns Estimated LED power consumption in milliwatts:
	///          - apply_limiter=true: Power AFTER applying max-power cap (actual power)
	///          - apply_limiter=false: Power BEFORE limiting (requested power)
	///
	/// @note Usage examples:
	///       @code
	///       fl::u32 actual = FastLED.getEstimatedPowerInMilliWatts();        // With limiting (default)
	///       fl::u32 requested = FastLED.getEstimatedPowerInMilliWatts(false); // Without limiting
	///       @endcode
	///
	/// @note When apply_limiter=true:
	///       - If power limiting is NOT enabled, returns unrestricted power
	///       - If power limiting IS enabled, returns power after brightness reduction
	///
	/// @note MCU power consumption is NOT included in this calculation.
	///       Add your platform-specific MCU power separately:
	///       @code
	///       fl::u32 mcu_power_mW = 25 * 5;  // 25mA @ 5V = 125mW (Arduino Uno example)
	///       fl::u32 total_power = FastLED.getEstimatedPowerInMilliWatts() + mcu_power_mW;
	///       @endcode
	///
	/// @note Uses the configured power-scaling response.
	///       Default is linear scaling; use `model.exponent` via `setPowerModel()`
	///       or the `setPowerScalingExponent()` convenience wrapper to enable a
	///       non-linear model.
	///
	/// @see setMaxPowerInMilliWatts()
	/// @see setPowerModel()
	/// @see setPowerScalingExponent()
	fl::u32 getEstimatedPowerInMilliWatts(bool apply_limiter = true) const FL_NO_EXCEPT;

	/// @} Power Model Configuration

	/// @name RGBW Colorimetric Fallback Configuration
	/// Legacy process-wide fallback wrappers around
	/// `fl::set_rgbw_colorimetric_profile` /
	/// `fl::get_rgbw_colorimetric_profile`. Prefer passing a profile on the
	/// per-controller `fl::Rgbw` setting for new sketches. See
	/// `agents/docs/cpp-standards.md` → "Public Settings Pattern" for the
	/// rule that global setters live here, not as bare `fl::` free functions.
	/// @{

	/// Install a legacy fallback RGBW diode chromaticity profile for scalar
	/// colorimetric calls. The pointer is stored; caller must keep the
	/// `DiodeProfile` alive for as long as a colorimetric mode may use it.
	/// No-op when `FASTLED_RGBW_COLORIMETRIC` is undefined.
	/// @param profile pointer to a caller-owned `fl::DiodeProfile`, or `nullptr` to revert to `kRgbwDefaultProfile`.
	/// @code
	/// fl::shared_ptr<const fl::color::DiodeProfile> profile =
	///     fl::color::make_diode_profile(fl::color::kRgbwDefaultProfile);
	/// FastLED.addLeds<WS2812, DATA_PIN, GRB>(leds, NUM_LEDS)
	///     .setRgbw(fl::Rgbw(fl::kRGBWDefaultColorTemp,
	///                       fl::RGBW_MODE::kRGBWColorimetric,
	///                       fl::EOrderW::W3,
	///                       profile));
	/// @endcode
	inline void setRgbwColorimetricProfile(const fl::DiodeProfile* profile) FL_NO_EXCEPT {
		fl::set_rgbw_colorimetric_profile(profile);
	}

	/// Currently active RGBW colorimetric profile (defaults to `&fl::kRgbwDefaultProfile`).
	inline const fl::DiodeProfile* getRgbwColorimetricProfile() const FL_NO_EXCEPT {
		return fl::get_rgbw_colorimetric_profile();
	}

	/// @} RGBW Colorimetric Configuration

	/// Update all our controllers with the current led colors, using the passed in brightness
	/// @param scale the brightness value to use in place of the stored value
	/// @warning This function is not interrupt-safe and must not be called from an
	/// interrupt service routine (ISR). On ESP32, doing so can deadlock or trigger
	/// an interrupt-watchdog panic. Have the ISR set a flag, then call show() from
	/// loop() or a normal task after leaving the interrupt context.
	void show(fl::u8 scale) FL_NO_EXCEPT;

	/// Update all our controllers with the current led colors
	/// @warning This function is not interrupt-safe. See show(fl::u8).
	void show() FL_NO_EXCEPT { show(mScale); }

	// Called automatically at the end of show().
	void onEndFrame() FL_NO_EXCEPT;

	/// Clear the leds, wiping the local array of data. Optionally you can also
	/// send the cleared data to the LEDs.
	/// @param writeData whether or not to write out to the leds as well
	void clear(bool writeData = false) FL_NO_EXCEPT;

	/// Clear/reset FastLED state based on the provided flags.
	///
	/// Waits for all pending channel bus transmissions to complete, then
	/// clears the specified settings. Multiple flags can be combined
	/// using bitwise OR (|).
	///
	/// @param flags Settings to clear (REQUIRED). Can be OR'd together:
	///              - ClearFlags::CHANNELS - Remove all channels from controller list
	///              - ClearFlags::POWER_SETTINGS - Reset power management to defaults
	///              - ClearFlags::BRIGHTNESS - Reset brightness to 255
	///              - ClearFlags::REFRESH_RATE - Reset refresh rate limiting
	///              - ClearFlags::FPS_COUNTER - Reset FPS tracking
	///              - ClearFlags::CHANNEL_ENGINES - Clear all channel engines
	///
	/// @code
	/// // Clear only channels
	/// FastLED.clear(ClearFlags::CHANNELS);
	///
	/// // Clear power settings and brightness
	/// FastLED.clear(ClearFlags::POWER_SETTINGS | ClearFlags::BRIGHTNESS);
	/// @endcode
	static void clear(ClearFlags flags) FL_NO_EXCEPT;

	/// Clear out the local data array
	void clearData() FL_NO_EXCEPT;

	/// Set all leds on all controllers to the given color/scale.
	/// @param color what color to set the leds to
	/// @param scale what brightness scale to show at
	void showColor(const CRGB & color, fl::u8 scale) FL_NO_EXCEPT;

	/// Set all leds on all controllers to the given color
	/// @param color what color to set the leds to
	void showColor(const CRGB & color) FL_NO_EXCEPT { showColor(color, mScale); }

	/// Delay for the given number of milliseconds.  Provided to allow the library to be used on platforms
	/// that don't have a delay function (to allow code to be more portable). 
	/// @note This will call show() constantly to drive the dithering engine (and will call show() at least once).
	/// @param ms the number of milliseconds to pause for
	void delay(unsigned long ms) FL_NO_EXCEPT;

	/// Set a global color temperature.  Sets the color temperature for all added led strips,
	/// overriding whatever previous color temperature those controllers may have had.
	/// @param temp A CRGB structure describing the color temperature
	void setTemperature(const CRGB & temp) FL_NO_EXCEPT;

	/// Set a global color correction.  Sets the color correction for all added led strips,
	/// overriding whatever previous color correction those controllers may have had.
	/// @param correction A CRGB structure describin the color correction.
	void setCorrection(const CRGB & correction) FL_NO_EXCEPT;

	/// Set the dithering mode.  Sets the dithering mode for all added led strips, overriding
	/// whatever previous dithering option those controllers may have had.
	/// @param ditherMode what type of dithering to use, either BINARY_DITHER or DISABLE_DITHER
	void setDither(fl::u8 ditherMode = BINARY_DITHER) FL_NO_EXCEPT;

	/// In strict mode a channel that requests color management without an
	/// emitter profile reports a rejected binding instead of silent fallback.
	void setColorManagementStrict(bool strict) FL_NO_EXCEPT {
		fl::detail::colorProfileStrictMode() = strict;
	}
	bool colorManagementStrict() const FL_NO_EXCEPT {
		return fl::detail::colorProfileStrictMode();
	}
	void setDefaultSourceProfile(const fl::SourceProfile& profile) FL_NO_EXCEPT {
		fl::detail::defaultSourceProfile() = profile;
	}
	const fl::SourceProfile& defaultSourceProfile() const FL_NO_EXCEPT {
		return fl::detail::defaultSourceProfile();
	}

	/// Set the maximum refresh rate.  This is global for all leds.  Attempts to
	/// call show() faster than this rate will simply wait.
	/// @note The refresh rate defaults to the slowest refresh rate of all the leds added through addLeds().
	/// If you wish to set/override this rate, be sure to call setMaxRefreshRate() _after_
	/// adding all of your leds.
	/// @param refresh maximum refresh rate in hz
	/// @param constrain constrain refresh rate to the slowest speed yet set
	        void setMaxRefreshRate(fl::u16 refresh, bool constrain=false) FL_NO_EXCEPT;

	/// For debugging, this will keep track of time between calls to countFPS(). Every
	/// `nFrames` calls, it will update an internal counter for the current FPS.
	/// @todo Make this a rolling counter
	/// @param nFrames how many frames to time for determining FPS
	void countFPS(int nFrames=25) FL_NO_EXCEPT;

	/// Get the number of frames/second being written out
	/// @returns the most recently computed FPS value
	        fl::u16 getFPS() FL_NO_EXCEPT { return mNFPS; }

	/// Get how many controllers have been registered
	/// @returns the number of controllers (strips) that have been added with addLeds()
	int count() FL_NO_EXCEPT;

	/// Get a reference to a registered controller
	/// @returns a reference to the Nth controller
	CLEDController & operator[](int x) FL_NO_EXCEPT;

	/// Get the number of leds in the first controller
	/// @returns the number of LEDs in the first controller
	int size() FL_NO_EXCEPT;

	/// Get a pointer to led data for the first controller
	/// @returns pointer to the CRGB buffer for the first controller
	CRGB *leds() FL_NO_EXCEPT;
};

/// Alias of the FastLED instance for legacy purposes
#define FastSPI_LED FastLED
/// Alias of the FastLED instance for legacy purposes
#define FastSPI_LED2 FastLED
#ifndef LEDS
/// Alias of the FastLED instance for legacy purposes
#define LEDS FastLED
#endif

/// Global LED strip management instance
extern CFastLED FastLED;

/// If no pin/port mappings are found, sends a warning message to the user
/// during compilation.
/// @see fastpin.h
#ifndef HAS_HARDWARE_PIN_SUPPORT
#warning "No pin/port mappings found, pin access will be slightly slower. See fastpin.h for info."
#define NO_HARDWARE_PIN_SUPPORT
#endif


#endif


/////////////////////////// Convenience includes for sketches ///////////////////////////

#if !defined(FASTLED_INTERNAL) && !defined(FASTLED_LEAN_AND_MEAN)

#include "fl/stl/string.h"   // Awesome Str class that has stack allocation and heap overflow, copy on write.
#include "fl/math/xymap.h"  // XYMap class for mapping 2D coordinates on seperintine matrices.

#include "fl/math/math.h"  // fl::clamp, fl::map_range, fl::min, fl::max, etc.

#include "fl/log/log.h"  // FL_WARN("time now: " << millis()), FL_WARN_IF(...), FL_PRINT(...), FL_LOG_*() category-specific logging
#include "fl/system/serial.h"  // Arduino-compatible Serial API: fl::Serial.print(), fl::Serial.read(), etc.
#include "fl/stl/assert.h"  // FASTLED_ASSERT(condition, "message");
#include "fl/stl/sstream.h"  // fl::sstream for string stream operations

// The remote RPC system (fl/remote/remote.h) is opt-in: it pulls the JSON
// parser, the RPC server and the scheduler (57 headers) into every sketch
// that includes FastLED.h. Sketches that use it include it directly, or
// define FL_INCLUDE_REMOTE before including FastLED.h.
#if defined(FL_INCLUDE_REMOTE)
#include "fl/remote/remote.h"  // Remote RPC system for JSON-based function calls
#endif

// provides:
//   fl::vector<T> - Standard heap vector
//   fl::vector_inlined<T,N> - Allocate on stack N elements, then overflow to heap vector.
//   fl::vector_fixed<T,N> - Stack allocated fixed size vector, elements will fail to add when full.
#include "fl/stl/vector.h"

// Flexible callbacks in the style of std::function.
#include "fl/stl/function.h"

// Clears the led data and other objects.
// CRGB leds[NUM_LEDS];
// fl::clear(leds)
#include "fl/gfx/clear.h"

// Leds has a CRGB block and an XYMap
#include "fl/gfx/leds.h"

#include "fl/channels/spi.h"  // SPI device and multi-lane SPI support (1-16 lanes)

#include "fl/ui/ui.h"  // Provides UIButton, UISlider, UICheckbox, UINumberField and UITitle, UIDescription, UIHelp, UIGroup.
#include "fl/stl/noexcept.h"
using fl::UITitle;
using fl::UIDescription;
using fl::UIHelp;
using fl::UIButton;  // These names are unique enough that we don't need to namespace them
using fl::UICheckbox;
using fl::UINumberField;
using fl::UISlider;
using fl::UIDropdown;
using fl::UIGroup;
using fl::XYMap;
using fl::round;  // Template version avoids conflicts with ::round
// Only expose fl::delay as global delay() on non-hardware platforms (stub/WASM).
// On real Arduino platforms, Arduino's native delay(uint32_t) is already in scope;
// importing fl::delay there causes an ambiguous-overload error for any third-party
// library (e.g. IRremote) that calls the unqualified delay().
// Users who need fl::delay's async-task-pumping behaviour can call fl::delay() or
// fl::delayMs() explicitly.
#if defined(FASTLED_STUB_IMPL)
using fl::delay;
#endif

// Common fl:: type aliases for global namespace convenience
template<typename T> using fl_vector = fl::vector<T>;
template<typename Key, typename Value, typename Compare = fl::less<Key>> using fl_map = fl::flat_map<Key, Value, Compare>;
using fl_string = fl::string;

// Note: delayMicroseconds and delayMillis are provided by Arduino core
// The fl:: namespace versions are available for explicit use when needed

#define FASTLED_TITLE(text) fl::UITitle g_title(text)
#define FASTLED_DESCRIPTION(text) fl::UIDescription g_description(text)
#define FASTLED_HELP(text) fl::UIHelp g_help(text)


#endif // FASTLED_INTERNAL && !FASTLED_LEAN_AND_MEAN



// Experimental: loop() hijacking.
//
// EngineEvents requires that FastLED.show() be invoked.
// If the user skips that then certain updates will be skipped.
//
// Right now this isn't a big deal, but in the future it could be.
//
// Therefore this experiment is done so that this loop() hijack trick
// can be used to insert code at the start of every loop(), such as a
// scoped object that forces a begin and end frame event.
//
// It's possible to hijack the loop() via a macro so that
// extra code can be injected at the start of every frame.
// When FASTLED_LOOP_RUNS_ASYNC == 1
// then use loop() to also run the async.
// 
// EXAMPLE:
// #define FASTLED_LOOP_RUNS_ASYNC 1
// #include "FastLED.h"
// void loop() {
//     FL_WARN("async will run in the loop");
//     delay(500);
// }

#ifndef FASTLED_LOOP_RUNS_ASYNC
#define FASTLED_LOOP_RUNS_ASYNC 0
#endif

#if FASTLED_LOOP_RUNS_ASYNC == 1
// The loop is set as a macro that re-defines the user loop function
// to sketch_loop()
#define loop() \
     sketch_loop(); \
     void loop() { sketch_loop(); fl::task::run(); } \
     void sketch_loop()
#endif

// Backdoor to get the size of the CLedController object. The one place
// that includes this just uses extern to declare the function.
// Declaration moved to src/fl/system/fastled.h
