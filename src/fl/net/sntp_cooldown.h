// IWYU pragma: private
#pragma once

/// @file fl/net/sntp_cooldown.h
/// @brief Lock-free, zero-static-constructor 32-bit atomic SNTP cooldown gate.
///
/// Used by src/platforms/esp/32/sntp_lock.cpp.hpp to coordinate SNTP init/retry
/// between fl::net::Link and fl::net::WorldClock, and directly unit-tested on
/// host without duplicating state-machine logic.

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {

struct SntpCooldownLock {
    u32 mBusy = 0u;
    u32 mHasRun = 0u;
    u32 mLastStartMs = 0u;

    /// Try to claim exclusive SNTP init ownership if not busy and cooldown elapsed.
    /// Samples `clock_ms()` strictly AFTER acquiring ownership so concurrent
    /// `release()` calls cannot race a stale pre-acquisition timestamp.
    /// Uses unsigned 32-bit subtraction for wraparound-safe elapsed timing.
    template <typename ClockFn>
    inline bool tryAcquireWithClock(ClockFn&& clock_ms,
                                    u32 min_retry_ms) FL_NO_EXCEPT {
        u32 expected = 0u;
        if (!__atomic_compare_exchange_n(&mBusy, &expected, 1u, false,
                                         __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
            return false;
        }
        const bool has_run = __atomic_load_n(&mHasRun, __ATOMIC_RELAXED) != 0u;
        if (has_run) {
            const u32 now_ms = clock_ms();
            const u32 last_ms =
                __atomic_load_n(&mLastStartMs, __ATOMIC_RELAXED);
            const u32 elapsed = static_cast<u32>(now_ms - last_ms);
            if (elapsed < min_retry_ms) {
                __atomic_store_n(&mBusy, 0u, __ATOMIC_RELEASE);
                return false;
            }
        }
        return true;
    }

    /// Try to claim exclusive SNTP init ownership with a caller-supplied
    /// monotonic timestamp (prefer `tryAcquireWithClock` when multiple threads
    /// can race between sampling the clock and acquiring ownership).
    inline bool tryAcquire(u32 now_ms, u32 min_retry_ms) FL_NO_EXCEPT {
        return tryAcquireWithClock(
            [now_ms]() FL_NO_EXCEPT { return now_ms; }, min_retry_ms);
    }

    /// Release ownership; when `did_start` is true, arms cooldown from `now_ms`.
    inline void release(u32 now_ms, bool did_start) FL_NO_EXCEPT {
        if (did_start) {
            __atomic_store_n(&mLastStartMs, now_ms, __ATOMIC_RELAXED);
            __atomic_store_n(&mHasRun, 1u, __ATOMIC_RELAXED);
        }
        __atomic_store_n(&mBusy, 0u, __ATOMIC_RELEASE);
    }
};

}  // namespace net
}  // namespace fl
