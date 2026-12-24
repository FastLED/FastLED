/// @file platforms.esp.32.world_clock+.cpp
/// @brief Unity build entry-point for the ESP32 WorldClock backend, split out
/// of `platforms+.cpp` so its WiFi/SNTP/TLS/HTTP/NVS references reach the
/// linker only when a sketch uses `fl::net::WorldClock`.

// Marks FastLED's own translation units. Sketch-side startup symbols
// (esp32_lazy_serial0_main.h) must not be emitted here (FastLED#5365).
#define FL_BUILDING_FASTLED_LIBRARY 1

#include "platforms/new.h"

// IWYU pragma: begin_keep
#include "fl/system/arduino.h"
// IWYU pragma: end_keep

#include "platforms/esp/32/world_clock/_build.cpp.hpp"
