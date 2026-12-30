#pragma once

// IWYU pragma: private

/// @file platforms/arm/nrf52/pin_nrf52.hpp
/// Nordic nRF52 (Adafruit Feather nRF52, etc.) pin implementation (header-only)
///
/// Provides zero-overhead wrappers for nRF52 pin functions.
///
/// Native path: Direct Nordic SDK register manipulation (no Arduino.h dependency)
///
/// IMPORTANT: Uses enum class types from fl/pin.h for type safety.

// ============================================================================
// Native nRF52 Path: Direct Nordic SDK register manipulation
// ============================================================================

#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
#include "platforms/arm/nrf52/pin_map_nrf52.h"

// Include Nordic SDK headers for native GPIO and peripheral access
FL_EXTERN_C_BEGIN
#include <nrf.h>           // IWYU pragma: keep
#include <nrf_gpio.h>      // IWYU pragma: keep
#ifdef NRF_SAADC
#include <nrf_saadc.h>     // IWYU pragma: keep
#endif
#ifdef NRF_PWM0
#include <nrf_pwm.h>       // IWYU pragma: keep
#endif
FL_EXTERN_C_END

namespace fl {
namespace platforms {

inline void pinMode(int pin, PinMode mode) FL_NO_EXCEPT {
    u32 hw_pin = 0;
    if (!nrf52ResolvePin(pin, hw_pin)) {
        return;
    }
    switch (mode) {
        case PinMode::Input:
            nrf_gpio_cfg_input(hw_pin, NRF_GPIO_PIN_NOPULL);
            break;
        case PinMode::Output:
            nrf_gpio_cfg_output(hw_pin);
            break;
        case PinMode::InputPullup:
            nrf_gpio_cfg_input(hw_pin, NRF_GPIO_PIN_PULLUP);
            break;
        case PinMode::InputPulldown:
            nrf_gpio_cfg_input(hw_pin, NRF_GPIO_PIN_PULLDOWN);
            break;
    }
}

inline void digitalWrite(int pin, PinValue val) FL_NO_EXCEPT {
    u32 hw_pin = 0;
    if (!nrf52ResolvePin(pin, hw_pin)) {
        return;
    }
    if (val == PinValue::High) {
        nrf_gpio_pin_set(hw_pin);
    } else {
        nrf_gpio_pin_clear(hw_pin);
    }
}

inline PinValue digitalRead(int pin) FL_NO_EXCEPT {
    u32 hw_pin = 0;
    if (!nrf52ResolvePin(pin, hw_pin)) {
        return PinValue::Low;
    }
    u32 local_pin = hw_pin;
    NRF_GPIO_Type* port = nrf_gpio_pin_port_decode(&local_pin);
    const u32 mask = 1u << local_pin;
    const u32 reg = (port->DIR & mask) ? port->OUT : port->IN;
    return (reg & mask) ? PinValue::High : PinValue::Low;
}

inline u16 analogRead(int pin) FL_NO_EXCEPT {
    // SAADC (Successive Approximation ADC) requires complex initialization
    // For now, return 0 as a safe default - full implementation would require:
    // 1. SAADC channel configuration
    // 2. Buffer allocation
    // 3. Conversion trigger and wait
    // 4. Result reading
    // This is typically handled by Arduino core's analogRead() wrapper
    (void)pin;  // Suppress unused parameter warning
    return 0;
}

inline void analogWrite(int pin, u16 val) FL_NO_EXCEPT {
    // PWM on nRF52 requires complex PWM peripheral configuration
    // For now, this is a no-op - full implementation would require:
    // 1. PWM instance allocation
    // 2. Pin assignment to PWM channel
    // 3. Duty cycle configuration
    // 4. PWM start
    // This is typically handled by Arduino core's analogWrite() wrapper
    (void)pin;
    (void)val;
}

inline void setPwm16(int pin, u16 val) FL_NO_EXCEPT {
    // nRF52 PWM peripheral natively supports 15-bit resolution (0-32767)
    // For 16-bit input, scale down by 1 bit
    // However, without Arduino core support, we'd need direct PWM peripheral access
    (void)pin;
    (void)val;
}

inline void setAdcRange(AdcRange range) FL_NO_EXCEPT {
    // SAADC reference voltage configuration
    // nRF52 SAADC supports: 0.6V internal, VDD/4 (default)
    // Full implementation requires SAADC peripheral configuration
#ifdef NRF_SAADC
    switch (range) {
        case AdcRange::Default:
            // VDD/4 (default) - 0.825V with VDD=3.3V
            // SAADC->CONFIG.REFSEL = SAADC_CONFIG_REFSEL_VDD1_4;
            break;
        case AdcRange::Range0_1V1:
            // 0.6V internal reference (closest to 1.1V)
            // SAADC->CONFIG.REFSEL = SAADC_CONFIG_REFSEL_Internal;
            break;
        case AdcRange::Range0_3V3:
            // For 3.0V range, would need external reference or VDD
            // SAADC doesn't have exact 3.0V internal reference
            break;
        case AdcRange::Range0_1V5:
        case AdcRange::Range0_2V2:
        case AdcRange::Range0_5V:
        case AdcRange::External:
            // Not supported on nRF52 SAADC, use default
            break;
    }
#else
    (void)range;  // Suppress unused parameter warning if SAADC not available
#endif
}

// ============================================================================
// PWM Frequency Control
// ============================================================================

inline bool needsPwmIsrFallback(int /*pin*/, u32 /*frequency_hz*/) {
    return true;
}

inline int setPwmFrequencyNative(int /*pin*/, u32 /*frequency_hz*/) {
    return -4;
}

inline u32 getPwmFrequencyNative(int /*pin*/) {
    return 0;
}

}  // namespace platforms
}  // namespace fl
