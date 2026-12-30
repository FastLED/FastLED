#pragma once

// IWYU pragma: private

/// @file platforms/arm/nrf52/pin_map_nrf52.h
/// @brief Shared Arduino-pin -> Nordic P0/P1 hardware pin resolver for nRF52.
///
/// Passing raw Arduino pin indices directly to Nordic HAL functions
/// (`nrf_gpio_*`, `nrf_spim_pins_set`, `nrf_gpiote_*`) drives the wrong
/// silicon pads on boards whose variant mapping is non-identity (on Seeed
/// XIAO nRF52840 Sense, Arduino D0/D1 are P0.02/P0.03; raw 0/1 clobbers
/// P0.00/P0.01, the 32.768 kHz LFXO crystal!). Always resolve through
/// `g_ADigitalPinMap[]` bounded by `PINS_COUNT`. See FastLED #5910, #5918, #5919.

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {

/// Translate an Arduino digital pin index to its Nordic physical pin number
/// (0..31 = P0.x, 32..47 = P1.x). Returns false if out of range.
bool nrf52ResolvePin(int pin, u32& hw_pin) FL_NO_EXCEPT;

}  // namespace platforms
}  // namespace fl
