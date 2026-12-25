#pragma once

// ok no namespace fl

/// @file platforms/pin.h
/// Trampoline dispatcher for platform-specific pin implementations
///
/// This file selects the appropriate platform-specific pin.hpp file based on
/// compile-time platform detection. It is included ONLY by fl/pin.cpp to
/// maintain the compilation boundary.
///
/// Uses FL_IS_* macros from is_platform.h for standardized platform detection.

#include "platforms/is_platform.h"

// Platform-specific pin implementations (header-only .hpp files)
// Uses standardized FL_IS_* macros for platform detection
#if defined(FL_IS_ESP32)
    #include "platforms/esp/32/pin_esp32.hpp"
#elif defined(FL_IS_ESP8266)
    #include "platforms/esp/8266/pin_esp8266.hpp"
#elif defined(FL_IS_AVR)
    #include "platforms/avr/pin_avr.hpp"
#elif defined(FL_IS_TEENSY)
    #include "platforms/arm/teensy/pin_teensy.hpp"
#elif defined(FL_IS_STM32)
    #include "platforms/arm/stm32/pin_stm32.hpp"
#elif defined(FL_IS_SAMD)
    #include "platforms/arm/samd/pin_samd.hpp"
#elif defined(FL_IS_SAME53)
    #include "platforms/arm/same53/pin_same53.hpp"
#elif defined(FL_IS_SAM)
    #include "platforms/arm/sam/pin_sam.hpp"
#elif defined(FL_IS_RP)
    #include "platforms/arm/rp/pin_rp.hpp"
#elif defined(FL_IS_NRF51)
    #include "platforms/arm/nrf51/pin_nrf51.hpp"
#elif defined(FL_IS_NRF52)
    #include "platforms/arm/nrf52/pin_nrf52.hpp"
#elif defined(FL_IS_RENESAS)
    #include "platforms/arm/renesas/pin_renesas.hpp"
#elif defined(FL_IS_ARM_LPC_845) || defined(FL_IS_ARM_LPC_804)
    #include "platforms/arm/lpc/pin_lpc.hpp"
#elif defined(FL_IS_ARM_LPC)
    // LPC11xx / LPC11Uxx / LPC15xx: no verified target or backend (#5108, #5110)
    #include "platforms/shared/pin_noop.hpp"
#elif defined(FL_IS_SILABS)
    #include "platforms/arm/silabs/pin_silabs.hpp"
#elif defined(FL_IS_APOLLO3)
    #include "platforms/apollo3/pin_apollo3.hpp"
#elif defined(FL_IS_WCH)
    #include "platforms/wch/pin_wch_ch32.hpp"
#elif defined(FL_IS_CI13XX)
    #include "platforms/ci13xx/pin_ci13xx.hpp"
#elif defined(FL_IS_STUB)
    // Stub platform for testing — tracks pin state via fl::stub::setPinState
    #include "platforms/stub/pin_stub.hpp"
#elif defined(FL_IS_WASM)
    // WASM platform uses no-op pin implementation
    #include "platforms/shared/pin_noop.hpp"
#elif defined(ARDUINO)
    // Arduino-compatible platform without specific pin implementation
    #error "Platform-specific pin implementation not defined for this Arduino variant. Please add support in src/platforms/pin.h or update the platform detection logic."
#else
    // Non-Arduino builds (host tests, native builds)
    #include "platforms/shared/pin_noop.hpp"
#endif

#include "fl/stl/noexcept.h"

namespace fl {
namespace platforms {
// Called when a native PWM channel is released. Platforms that keep track of
// the native frequency define a non-template releasePwmFrequencyNative(int),
// which overload resolution prefers over this no-op.
template <typename T = void>
inline void releasePwmFrequencyNative(int /*pin*/) FL_NO_EXCEPT {}
}  // namespace platforms
}  // namespace fl
