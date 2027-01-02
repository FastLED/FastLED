/// @file platforms.esp.32.fetch+.cpp
/// @brief Isolate ESP fetch so unused fetch links no worker, HTTP or TLS code.
#define FL_BUILDING_FASTLED_LIBRARY 1
#include "platforms/new.h"
// IWYU pragma: begin_keep
#include "fl/system/arduino.h"
// IWYU pragma: end_keep
#include "platforms/esp/32/fetch/_build.cpp.hpp"
