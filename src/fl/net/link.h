#pragma once

/// @file fl/net/link.h
/// @brief Public include for fl::net::Link (FastLED Link remote OTA client).
///
/// The declarations live in fl/net/link/link.h, next to the implementation,
/// which is compiled as its own translation unit (fl/build/fl.net.link+.cpp)
/// so sketches that never use FastLED Link do not link the WiFi/TLS/HTTP stack.

#include "fl/net/link/link.h"  // IWYU pragma: export
