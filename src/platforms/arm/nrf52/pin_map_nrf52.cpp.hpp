// IWYU pragma: private

/// @file platforms/arm/nrf52/pin_map_nrf52.cpp.hpp
/// @brief Implementation of nrf52ResolvePin() (#5910, #5918, #5919).

#include "platforms/arm/nrf52/is_nrf52.h"

#if defined(FL_IS_NRF52)

#include "platforms/arm/nrf52/pin_map_nrf52.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/has_include.h"

FL_EXTERN_C_BEGIN
#if FL_HAS_INCLUDE(<variant.h>)
#include <variant.h>  // IWYU pragma: keep -- PINS_COUNT, g_ADigitalPinMap
#endif
FL_EXTERN_C_END

namespace fl {
namespace platforms {

bool nrf52ResolvePin(int pin, u32& hw_pin) FL_NO_EXCEPT {
#if defined(PINS_COUNT)
    if (pin < 0 || pin >= static_cast<fl::i32>(PINS_COUNT)) {
        return false;
    }
    hw_pin = g_ADigitalPinMap[pin];
    return true;
#else
    if (pin < 0) {
        return false;
    }
    hw_pin = static_cast<u32>(pin);
    return true;
#endif
}

}  // namespace platforms
}  // namespace fl

#endif  // FL_IS_NRF52
