#pragma once

// IWYU pragma: private

/// @file platforms/arm/nrf52/pin_probe_nrf52.hpp
/// Pin-probe skip table for Nordic nRF52 boards (FastLED #5912).
///
/// On the Seeed XIAO nRF52840 Sense (variant `Seeed_XIAO_nRF52840_Sense`),
/// only Arduino pins D0..D10 (0..10) are safe external header GPIOs.
/// Pins 11..32 drive onboard RGB LEDs, VBAT sense/enable, LSM6DS3TR-C IMU
/// power/I2C/INT, PDM microphone, BQ25100 battery charger, P25Q16H QSPI flash,
/// and NFC antenna pads -- probing them risks hanging QSPI or pulsing power
/// rails.

#include "fl/stl/has_include.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

#if FL_HAS_INCLUDE(<variant.h>)
FL_EXTERN_C_BEGIN
#include <variant.h>  // IWYU pragma: keep -- PINS_COUNT
FL_EXTERN_C_END
#endif

namespace fl {
namespace platforms {

inline const char* pinProbeSkipReason(int pin) FL_NO_EXCEPT {
    if (pin < 0) {
        return "not-a-gpio";
    }
#if defined(ARDUINO_Seeed_XIAO_nRF52840_Sense) || \
    defined(TARGET_XIAOBLE_NRF52840_SENSE) ||     \
    defined(ARDUINO_Seeed_XIAO_nRF52840)
    if (pin <= 10) {
        return nullptr;  // External header D0..D10
    }
    if (pin <= 13) {
        return "onboard-led";
    }
    if (pin == 14 || pin == 32) {
        return "vbat-sense";
    }
    if (pin >= 15 && pin <= 18) {
        return "onboard-imu";
    }
    if (pin >= 19 && pin <= 21) {
        return "onboard-pdm-mic";
    }
    if (pin == 22 || pin == 23) {
        return "battery-charger";
    }
    if (pin >= 24 && pin <= 29) {
        return "qspi-flash";
    }
    if (pin == 30 || pin == 31) {
        return "nfc-antenna";
    }
    return "not-a-gpio";
#elif defined(PINS_COUNT)
    return (pin >= static_cast<fl::i32>(PINS_COUNT)) ? "not-a-gpio" : nullptr;
#else
    return (pin >= 48) ? "not-a-gpio" : nullptr;
#endif
}

inline const char* pinProbeDriveSkipReason(int /*pin*/) FL_NO_EXCEPT {
    return nullptr;
}

}  // namespace platforms
}  // namespace fl
