/// @file fl.net.ble_wifi+.cpp
/// @brief Unity build entry-point for `fl::net::BleWifi`, split out of
/// `fl.net+.cpp` so its reference to the platform BLE Wi-Fi provisioning
/// backend reaches the linker only when a sketch uses `fl::net::BleWifi`.

// Marks FastLED's own translation units. Sketch-side startup symbols
// (esp32_lazy_serial0_main.h) must not be emitted here (FastLED#5365).
#define FL_BUILDING_FASTLED_LIBRARY 1

#include "platforms/new.h"

// IWYU pragma: begin_keep
#include "fl/system/arduino.h"
// IWYU pragma: end_keep

#include "fl/net/ble_wifi/_build.cpp.hpp"
