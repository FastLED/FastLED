// IWYU pragma: private

/// @file platforms/esp/32/sntp_lock.cpp.hpp
/// @brief Lock-free, zero-static-constructor ESP32 SNTP coordination guard.

#include "platforms/esp/32/sntp_lock.h"
#include "fl/net/sntp_cooldown.h"
#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

// IWYU pragma: begin_keep
#include <esp_timer.h>
// IWYU pragma: end_keep

namespace fl {
namespace platforms {
namespace esp32_sntp {

namespace {

inline u32 nowMs32() FL_NO_EXCEPT {
    return static_cast<u32>(static_cast<u64>(esp_timer_get_time() / 1000LL));
}

// Zero-initialized BSS state: zero static constructors, safe from reset,
// 32-bit atomics only, dead-stripped to 0 bytes by --gc-sections when unused.
fl::net::SntpCooldownLock& lockState() FL_NO_EXCEPT {
    static fl::net::SntpCooldownLock sState;
    return sState;
}

}  // namespace

bool tryAcquire(u32 min_retry_ms) FL_NO_EXCEPT {
    return lockState().tryAcquireWithClock(nowMs32, min_retry_ms);
}

void release(bool did_start) FL_NO_EXCEPT {
    lockState().release(did_start ? nowMs32() : 0u, did_start);
}

}  // namespace esp32_sntp
}  // namespace platforms
}  // namespace fl

#endif  // FL_IS_ESP32
