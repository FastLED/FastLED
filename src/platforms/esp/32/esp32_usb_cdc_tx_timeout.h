#pragma once

// IWYU pragma: private

// Sketch-side startup TX timeout cap for ESP32 Arduino USB-CDC / HWCDC builds
// (#5677 / #5679). Keeps Arduino symbols strictly out of src/platforms/esp/:
// this header only declares C-linkage hooks implemented in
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

#ifndef FL_ESP32_USER_INIT
#define FL_ESP32_USER_INIT 0
#endif

#if defined(FL_IS_ESP32) && defined(ARDUINO_ARCH_ESP32) && \
    defined(ARDUINO_USB_CDC_ON_BOOT) && ARDUINO_USB_CDC_ON_BOOT

extern "C" void fl_esp32_arduino_cap_usb_cdc_tx_timeout(fl::u32 timeout_ms) FL_NO_EXCEPT;

#if !defined(FL_BUILDING_FASTLED_LIBRARY)
#if FL_ESP32_ARDUINO_LAZY_SERIAL0 && !defined(FL_ESP32_USER_APP_MAIN)
// Expose the sketch's compile-time timeout value to the library's flLoopTask()
// so a sketch-local `#define FL_ESP32_USB_CDC_TX_TIMEOUT_MS` before
// `#include <FastLED.h>` overrides the library default.
extern "C" FL_LINK_WEAK fl::u32 fl_esp32_usb_cdc_tx_timeout_ms(void) FL_NO_EXCEPT {
    return static_cast<fl::u32>(FL_ESP32_USB_CDC_TX_TIMEOUT_MS);
}
#elif !FL_ESP32_USER_INIT
// Outside the lazy-Serial0 replacement (Arduino-ESP32 < 3.3.2, >= 4.0,
// TinyUSB USBCDC with ARDUINO_USB_MODE=0, FL_ESP32_STOCK_ARDUINO_MAIN=1, or
// custom app_main()), stock app_main() calls initArduino() -> init() AFTER all
// global constructors (including USBCDC USBSerial(0)) and BEFORE setup().
// Overriding the core's weak empty init() weakly from the sketch TU (read
// before libFrameworkArduino.a) caps tx_timeout_ms automatically without
// pulling HWCDC/USBCDC into sketches that never use Serial.
// Define FL_ESP32_USER_INIT=1 before including FastLED.h if the sketch defines
// its own init() in the same translation unit.
extern "C" FL_LINK_WEAK void init(void) {  // ok no FL_NO_EXCEPT: matches Arduino.h extern "C" void init(void) under -fexceptions
    fl_esp32_arduino_cap_usb_cdc_tx_timeout(
        static_cast<fl::u32>(FL_ESP32_USB_CDC_TX_TIMEOUT_MS));
}
#endif
#endif  // !defined(FL_BUILDING_FASTLED_LIBRARY)

#endif  // defined(FL_IS_ESP32) && defined(ARDUINO_ARCH_ESP32) && ARDUINO_USB_CDC_ON_BOOT
