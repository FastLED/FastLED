// ok no namespace fl
#pragma once

// IWYU pragma: private

/// @file platforms/esp/32/core/sdk_version_esp32.h
/// ESP-IDF version string for FL_PLATFORM_SDK_VERSION ("major.minor.patch").

#include "fl/stl/compiler_control.h"
#include "fl/stl/has_include.h"

// Only report a version the toolchain actually supplied; esp_version.h
// back-fills 3.0.0 when <esp_idf_version.h> is missing, which would be a
// made-up value here. Without the header, sdk_version.h falls back to "n/a".
#if FL_HAS_INCLUDE(<esp_idf_version.h>)
#include "platforms/esp/esp_version.h"
#define FL_PLATFORM_SDK_VERSION                                               \
    FL_STRINGIFY(ESP_IDF_VERSION_MAJOR) "." FL_STRINGIFY(                     \
        ESP_IDF_VERSION_MINOR) "." FL_STRINGIFY(ESP_IDF_VERSION_PATCH)
#endif
