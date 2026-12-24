// IWYU pragma: private
#pragma once

/// @file platforms/esp/32/sntp_lock.h
/// @brief Lock-free, zero-static-constructor SNTP coordination guard for ESP32.
///
/// Shared between ESP32 Link (platforms/esp/32/link/) and ESP32 WorldClock
/// (platforms/esp/32/world_clock/) so concurrent services never race on
/// esp_sntp_stop() / esp_sntp_init() or thrash each other's in-flight NTP sync.
/// Zero <esp_sntp.h> includes: dead-stripped to 0 bytes when unused.

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {
namespace esp32_sntp {

/// Try to claim exclusive ownership of SNTP initialization/restart.
/// Samples the monotonic ESP timer strictly AFTER acquiring ownership so
/// concurrent callers cannot bypass cooldown with stale pre-acquisition reads.
/// Returns false if another caller is currently initializing SNTP or if fewer
/// than `min_retry_ms` have elapsed since the previous SNTP start.
bool tryAcquire(u32 min_retry_ms) FL_NO_EXCEPT;

/// Release SNTP initialization ownership. When `did_start` is true, records
/// the current monotonic timestamp as the start time for cooldown enforcement.
void release(bool did_start) FL_NO_EXCEPT;

}  // namespace esp32_sntp
}  // namespace platforms
}  // namespace fl
