#pragma once

// IWYU pragma: private

/// @file _build.cpp.hpp
/// @brief Unity build header for platforms/wch/

#include "platforms/wch/is_ch32.h"

#if defined(FL_IS_WCH)
// fl::platforms::print/read over the Arduino core's Serial.
#include "platforms/arduino/io_arduino.hpp"
#endif
