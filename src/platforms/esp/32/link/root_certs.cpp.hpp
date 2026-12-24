// IWYU pragma: private

/// @file platforms/esp/32/link/root_certs.cpp.hpp
/// @brief Minimal root CA PEM bundle definition for FastLED Link (fastled.dev).

#include "platforms/esp/32/link/root_certs.h"
#include "platforms/esp/32/fastled_root_certs.h"
#include "platforms/link.h"

#ifdef FL_LINK_HAS_PLATFORM_IMPL

namespace fl {
namespace platforms {
namespace link_detail {

const char* defaultRootCertPem() FL_NO_EXCEPT {
    return esp32_root_certs::defaultRootCertPem();
}

}  // namespace link_detail
}  // namespace platforms
}  // namespace fl

#endif  // FL_LINK_HAS_PLATFORM_IMPL
