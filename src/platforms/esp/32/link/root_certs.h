// IWYU pragma: private
#pragma once

/// @file platforms/esp/32/link/root_certs.h
/// @brief Minimal root CA PEM bundle declaration for FastLED Link (fastled.dev).
///
/// Embeds only the three root CAs used by Cloudflare/Render Universal SSL
/// and Let's Encrypt (GTS Root R4, GTS Root R1, ISRG Root X1 -- ~4.5 KB total)
/// instead of linking ESP-IDF's full ~69 KB Mozilla x509_crt_bundle.
/// Self-hosted brokers can override this via fl::net::link::Options::root_cert_pem.

#include "fl/stl/noexcept.h"

namespace fl {
namespace platforms {
namespace link_detail {

const char* defaultRootCertPem() FL_NO_EXCEPT;

}  // namespace link_detail
}  // namespace platforms
}  // namespace fl
