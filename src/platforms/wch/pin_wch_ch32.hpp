#pragma once

// IWYU pragma: private

/// @file pin_wch_ch32.hpp
/// Adapters from FastLED's typed pin API to the OpenWCH Arduino core.

#include "fl/stl/noexcept.h"
#include "fl/system/arduino.h"
#include "fl/system/pin.h"

namespace fl {
namespace platforms {

inline void (pinMode)(int pin, PinMode mode) FL_NO_EXCEPT {
    u32 coreMode = INPUT;
    switch (mode) {
        case PinMode::Input:
            coreMode = INPUT;
            break;
        case PinMode::Output:
            coreMode = OUTPUT;
            break;
        case PinMode::InputPullup:
            coreMode = INPUT_PULLUP;
            break;
        case PinMode::InputPulldown:
            coreMode = INPUT_PULLDOWN;
            break;
    }
    ::pinMode(static_cast<u32>(pin), coreMode);
}

inline void (digitalWrite)(int pin, PinValue value) FL_NO_EXCEPT {
    ::digitalWrite(static_cast<u32>(pin), value == PinValue::High ? HIGH : LOW);
}

inline PinValue (digitalRead)(int pin) FL_NO_EXCEPT {
    return ::digitalRead(static_cast<u32>(pin)) ? PinValue::High : PinValue::Low;
}

inline u16 (analogRead)(int pin) FL_NO_EXCEPT {
    return static_cast<u16>(::analogRead(static_cast<u32>(pin)));
}

inline void (analogWrite)(int pin, u16 value) FL_NO_EXCEPT {
    ::analogWrite(static_cast<u32>(pin), value);
}

inline void setPwm16(int pin, u16 value) FL_NO_EXCEPT {
    ::analogWriteResolution(16);
    ::analogWrite(static_cast<u32>(pin), value);
    ::analogWriteResolution(8);
}

inline void setAdcRange(AdcRange /*range*/) FL_NO_EXCEPT {
    // The ADC reference is VDD; there is nothing to select.
}

inline bool needsPwmIsrFallback(int /*pin*/, u32 /*frequencyHz*/) FL_NO_EXCEPT {
    return false;
}

inline int setPwmFrequencyNative(int /*pin*/, u32 /*frequencyHz*/) FL_NO_EXCEPT {
    // The core keeps one frequency for all pins and applies it at the next
    // analogWrite(), so a per-pin request cannot be honored.
    return -4;
}

inline u32 getPwmFrequencyNative(int /*pin*/) FL_NO_EXCEPT { return 0; }

}  // namespace platforms
}  // namespace fl
