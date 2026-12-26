#pragma once
// IWYU pragma: private

/// @file release_output_pin.h
/// @brief Take a pin away from a peripheral that no longer sends to it

#include "platforms/is_platform.h"

#ifdef FL_IS_ESP32

#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace detail {

/// @brief Hold `pin` LOW as a plain GPIO if it still carries `signal`.
///
/// Neither esp_lcd_del_i80_bus() nor stopping I2S detaches the pins, so an old
/// pin repeats whatever the peripheral sends next. LOW is the idle level of a
/// strip, which would float on an input. A pin that another driver has taken
/// over in the meantime carries another signal and is left alone.
void releaseOutputPin(int pin, u32 signal) FL_NO_EXCEPT;

} // namespace detail
} // namespace fl

#endif // FL_IS_ESP32
