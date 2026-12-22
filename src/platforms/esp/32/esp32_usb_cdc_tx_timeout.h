#pragma once

// IWYU pragma: private

// Sketch-side compile-time timeout config for ESP32 Arduino USB-CDC / HWCDC
// builds (#5677 / #5679). Keeps Arduino symbols strictly out of
// src/platforms/esp/: this header only declares C-linkage hooks implemented in
// src/platforms/arduino/esp32_lazy_serial0_main.cpp.hpp using weak references
// so sketches that never use Serial incur zero HWCDC/USBCDC linkage.
//
// Override the default 20 ms timeout at compile time with
// `-DFL_ESP32_USB_CDC_TX_TIMEOUT_MS=0` (or `#define` before `#include <FastLED.h>`),
// or at runtime in setup() via `fl::serial_set_tx_timeout_ms(...)`.

// ok no namespace fl

#include "fl/stl/compiler_control.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "platforms/esp/is_esp.h"  // ok platform headers
#include "platforms/esp/32/esp32_lazy_serial0_gate.h"

#ifndef FL_ESP32_USB_CDC_TX_TIMEOUT_MS
#define FL_ESP32_USB_CDC_TX_TIMEOUT_MS 20
#endif

#if defined(FL_IS_ESP32) && defined(ARDUINO_ARCH_ESP32) && \
    defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT

extern "C" void fl_esp32_arduino_cap_usb_cdc_tx_timeout(fl::u32 timeout_ms) FL_NO_EXCEPT;

#if !defined(FL_BUILDING_FASTLED_LIBRARY)
// Expose the sketch's compile-time timeout value to the library startup hook
// (ESP_SYSTEM_INIT_FN / flLoopTask) so a sketch-local
// `#define FL_ESP32_USB_CDC_TX_TIMEOUT_MS` before `#include <FastLED.h>`
// overrides the library default.
extern "C" FL_LINK_WEAK fl::u32 fl_esp32_usb_cdc_tx_timeout_ms(void) FL_NO_EXCEPT {
    return static_cast<fl::u32>(FL_ESP32_USB_CDC_TX_TIMEOUT_MS);
}

#if !FL_ESP32_ARDUINO_LAZY_SERIAL0 || defined(FL_ESP32_USER_APP_MAIN)
// Anchor the library TU containing ESP_SYSTEM_INIT_FN(fl_usb_cdc_tx_timeout)
// so archive linking extracts it even if a sketch only includes FastLED.h and
// calls Serial without calling another function in platforms+.o. `--gc-sections`
// discards the unused pointer itself while keeping the KEEP()'d init entry.
static void (*const fl_esp32_usb_cdc_tx_timeout_anchor)(fl::u32)
    __attribute__((used)) = &fl_esp32_arduino_cap_usb_cdc_tx_timeout;
#endif
#endif  // !defined(FL_BUILDING_FASTLED_LIBRARY)

#endif  // defined(FL_IS_ESP32) && defined(ARDUINO_ARCH_ESP32) && ARDUINO_USB_CDC_ON_BOOT
