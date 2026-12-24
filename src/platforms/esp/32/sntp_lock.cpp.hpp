// IWYU pragma: private

/// @file platforms/esp/32/sntp_lock.cpp.hpp
/// @brief Lock-free, zero-static-constructor ESP32 SNTP coordination guard.

#include "platforms/esp/32/sntp_lock.h"
#include "fl/net/sntp_cooldown.h"
#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

namespace fl {
namespace platforms {
namespace esp32_sntp {

namespace {

// Zero-initialized BSS state: zero static constructors, safe from reset,
// 32-bit atomics only, dead-stripped to 0 bytes by --gc-sections when unused.
fl::net::SntpCooldownLock& lockState() FL_NO_EXCEPT {
    static fl::net::SntpCooldownLock sState;
    return sState;
}

}  // namespace

bool tryAcquire(u32 now_ms, u32 min_retry_ms) FL_NO_EXCEPT {
    return lockState().tryAcquire(now_ms, min_retry_ms);
}

void release(u32 now_ms, bool did_start) FL_NO_EXCEPT {
    lockState().release(now_ms, did_start);
}

}  // namespace esp32_sntp
}  // namespace platforms
}  // namespace fl

#endif  // FL_IS_ESP32
