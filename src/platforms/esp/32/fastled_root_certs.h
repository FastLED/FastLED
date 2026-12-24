// IWYU pragma: private
#pragma once

/// @file platforms/esp/32/fastled_root_certs.h
/// @brief Shared minimal root CA PEM bundle for FastLED ESP32 HTTPS clients.
///
/// Embeds only GTS Root R4, GTS Root R1, and ISRG Root X1 (~4.5 KB total),
/// covering Cloudflare/Render Universal SSL (fastled.dev, ipwho.is, get.geojs.io)
/// and Let's Encrypt without pulling in ESP-IDF's ~69 KB Mozilla bundle.
/// Dead-stripped to 0 bytes by --gc-sections when unused, and shared once
/// when both fl::net::Link and fl::net::WorldClock are linked.

#include "fl/stl/noexcept.h"

namespace fl {
namespace platforms {
namespace esp32_root_certs {

const char* defaultRootCertPem() FL_NO_EXCEPT;

}  // namespace esp32_root_certs
}  // namespace platforms
}  // namespace fl
