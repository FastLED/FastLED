#pragma once
// IWYU pragma: private
// ok no namespace fl

#include "platforms/esp/esp_version.h"

#if ESP_IDF_VERSION_4_OR_HIGHER
#include "esp_rom_gpio.h"
#else
// IWYU pragma: begin_keep
#include "rom/gpio.h"
// IWYU pragma: end_keep
#define esp_rom_gpio_connect_out_signal gpio_matrix_out
#define esp_rom_gpio_connect_in_signal gpio_matrix_in
#define esp_rom_gpio_pad_select_gpio gpio_pad_select_gpio
#endif

#if ESP_IDF_VERSION_5_OR_HIGHER
// Latch a pad at its present level, or release it. These run from ROM, so they
// cost no flash; driver/gpio.h's gpio_hold_en() and gpio_hold_dis() do.
// IWYU pragma: begin_keep
#if defined(CONFIG_IDF_TARGET_ESP32)
#include "esp32/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32S2)
#include "esp32s2/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
#include "esp32s3/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
#include "esp32c3/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32C5)
#include "esp32c5/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
#include "esp32c6/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32H2)
#include "esp32h2/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32P4)
#include "esp32p4/rom/gpio.h"
#else
#include "driver/gpio.h"
#define rom_gpio_pad_hold(pin) gpio_hold_en(static_cast<gpio_num_t>(pin))
#define rom_gpio_pad_unhold(pin) gpio_hold_dis(static_cast<gpio_num_t>(pin))
#endif
// IWYU pragma: end_keep
#if !ESP_IDF_VERSION_6_OR_HIGHER && !defined(rom_gpio_pad_hold)
#define rom_gpio_pad_hold gpio_pad_hold
#define rom_gpio_pad_unhold gpio_pad_unhold
#endif
#endif
