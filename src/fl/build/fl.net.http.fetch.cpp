/// @file fl.net.http.fetch.cpp
/// @brief Isolate fetch's platform references from unused networking code.
#define FL_BUILDING_FASTLED_LIBRARY 1

#include "platforms/new.h"

// IWYU pragma: begin_keep
#include "fl/system/arduino.h"
// IWYU pragma: end_keep

#include "fl/net/http/fetch.cpp.hpp"
#include "platforms/wasm/js_fetch.cpp.hpp" // ok platform headers
