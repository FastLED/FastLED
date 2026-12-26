// IWYU pragma: private

/// @file release_output_pin.cpp.hpp
/// @brief Implementation of releaseOutputPin()

#include "platforms/is_platform.h"

#ifdef FL_IS_ESP32

#include "platforms/esp/32/core/release_output_pin.h"
#include "platforms/esp/32/core/rom_gpio_compat.h"

// IWYU pragma: begin_keep
#include "driver/gpio.h"
#include "soc/gpio_reg.h"
#include "soc/gpio_sig_map.h"
#include "soc/soc.h"
// IWYU pragma: end_keep

namespace fl {
namespace detail {

void releaseOutputPin(int pin, u32 signal) FL_NO_EXCEPT {
    if (pin < 0 || !GPIO_IS_VALID_OUTPUT_GPIO(pin)) {
        return;
    }
    const u32 current = REG_GET_FIELD(GPIO_FUNC0_OUT_SEL_CFG_REG + pin * 4,
                                      GPIO_FUNC0_OUT_SEL);
    if (current != signal) {
        return;
    }
    const gpio_num_t gpio = static_cast<gpio_num_t>(pin);
    gpio_set_level(gpio, 0);
    esp_rom_gpio_connect_out_signal(static_cast<u32>(pin), SIG_GPIO_OUT_IDX,
                                    false, false);
    gpio_set_direction(gpio, GPIO_MODE_OUTPUT);
}

} // namespace detail
} // namespace fl

#endif // FL_IS_ESP32
