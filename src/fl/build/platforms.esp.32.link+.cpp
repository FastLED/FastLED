/// @file platforms.esp.32.link+.cpp
/// @brief Unity build entry-point for the ESP32 FastLED Link backend, split out
/// of `platforms+.cpp` so its WiFi/TLS/HTTP/NVS references reach the linker
/// only when a sketch uses `fl::net::Link`. The strong link chain is
/// sketch -> `fl.net.link+.cpp` (`fl::net::Link`) -> `ILink::create()` here.

// Marks FastLED's own translation units. Sketch-side startup symbols
// (esp32_lazy_serial0_main.h) must not be emitted here (FastLED#5365).
#define FL_BUILDING_FASTLED_LIBRARY 1

#include "platforms/new.h"

// IWYU pragma: begin_keep
#include "fl/system/arduino.h"
// IWYU pragma: end_keep

#include "platforms/esp/32/link/_build.cpp.hpp"
