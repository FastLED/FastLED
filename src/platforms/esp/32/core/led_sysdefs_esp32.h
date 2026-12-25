// ok no namespace fl
#pragma once

// IWYU pragma: private
#include "fl/stl/stdint.h"
#include "fl/stl/has_include.h"
#include "sdkconfig.h"

// Arduino supplies F_CPU on the command line; bare IDF supplies sdkconfig.
#ifndef F_CPU
#if defined(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ)
#define F_CPU (CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ * 1000000L)
#elif defined(CONFIG_ESP32_DEFAULT_CPU_FREQ_MHZ)
#define F_CPU (CONFIG_ESP32_DEFAULT_CPU_FREQ_MHZ * 1000000L)
#elif defined(CONFIG_ESP32S3_DEFAULT_CPU_FREQ_MHZ)
#define F_CPU (CONFIG_ESP32S3_DEFAULT_CPU_FREQ_MHZ * 1000000L)
#endif
#endif

#ifndef ESP32
#define ESP32
#endif

#define FASTLED_ESP32

#if CONFIG_IDF_TARGET_ARCH_RISCV
#define FASTLED_RISCV
#else
#define FASTLED_XTENSA
#endif

// Handling for older versions of ESP32 Arduino core
#if !defined(ESP_IDF_VERSION)
// Older versions of ESP_IDF only supported ESP32
#define CONFIG_IDF_TARGET_ESP32 1
// Define missing version macros.  Hard code older version 3.0 since actual version is unknown
#define ESP_IDF_VERSION_VAL(major, minor, patch) ((major << 16) | (minor << 8) | (patch))
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(3, 0, 0)
#else
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(4, 0, 0)
#define CONFIG_IDF_TARGET_ESP32 1
#endif
#endif

// Use system millis timer
#define FASTLED_HAS_MILLIS

typedef volatile fl::u32 RoReg;
typedef volatile fl::u32 RwReg;
typedef unsigned long prog_uint32_t;


// Default to NOT using PROGMEM here
#ifndef FASTLED_USE_PROGMEM
# define FASTLED_USE_PROGMEM 0
#endif

#ifndef FASTLED_ALLOW_INTERRUPTS
# define FASTLED_ALLOW_INTERRUPTS 1
# define INTERRUPT_THRESHOLD 0
#endif

// ESP-IDF provides thread-safe C++ guard functions; do not define NEED_CXX_BITS (#4994).

// These can be overridden
#   define FASTLED_ESP32_RAW_PIN_ORDER

// IRAM_ATTR places a function in internal RAM. FL_IRAM is empty on ESP32, see
// fl/stl/compiler_control.h.
#if FL_HAS_INCLUDE("esp_attr.h") && !defined(IRAM_ATTR)
  #ifdef __cplusplus
    extern "C" {
    #include "esp_attr.h"
    }
  #else
    #include "esp_attr.h"
  #endif
#endif

#ifndef IRAM_ATTR
  #define IRAM_ATTR __attribute__((section(".iram1.text")))
#endif
