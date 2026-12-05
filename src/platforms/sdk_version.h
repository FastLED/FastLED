// ok no namespace fl
#pragma once

/// @file platforms/sdk_version.h
/// Dispatch header for FL_PLATFORM_SDK_VERSION, the vendor SDK version
/// string reported by fl::platformSdkVersion() (FastLED#4720).
///
/// A platform header may define FL_PLATFORM_SDK_VERSION as a string
/// literal such as "5.5.4". Platforms without a versioned vendor SDK
/// fall back to "n/a".

#include "platforms/is_platform.h"

#if defined(FL_IS_ESP32)
#include "platforms/esp/32/core/sdk_version_esp32.h"
#endif

#ifndef FL_PLATFORM_SDK_VERSION
#define FL_PLATFORM_SDK_VERSION "n/a"
#endif
