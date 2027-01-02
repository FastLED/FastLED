/// @file fl.net.wifi_portal+.cpp
/// @brief Unity build entry-point for `fl::net::WifiPortal`, split out of
/// `fl.net+.cpp` so its reference to the platform Wi-Fi captive portal
/// backend reaches the linker only when a sketch uses `fl::net::WifiPortal`.

// Marks FastLED's own translation units. Sketch-side startup symbols
// (esp32_lazy_serial0_main.h) must not be emitted here (FastLED#5365).
#define FL_BUILDING_FASTLED_LIBRARY 1

#include "platforms/new.h"

// IWYU pragma: begin_keep
#include "fl/system/arduino.h"
// IWYU pragma: end_keep

#include "fl/net/wifi_portal/_build.cpp.hpp"
