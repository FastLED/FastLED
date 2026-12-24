#pragma once

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {

/// Read the current UTC wall-clock epoch in seconds since 1970-01-01 UTC.
/// Uses any explicitly seeded epoch (advancing via monotonic `fl::millis64()`),
/// or falls back to the platform OS/SNTP wall clock (`fl::platforms::utcEpoch()`).
/// Returns 0 if no valid wall clock is available yet.
///
/// @note On targets where `fl::millis64()` extends a 32-bit `millis()` counter,
///       call `utcEpoch()` (or `fl::millis64()`) at least once every 49.7 days
///       and re-seed periodically from SNTP/RTC for long-running bare-metal runs.
i64 utcEpoch() FL_NO_EXCEPT;

/// True when `utcEpoch() >= kMinValidUtcEpoch`.
bool isUtcValid() FL_NO_EXCEPT;

/// Seed a monotonic-backed UTC wall clock (useful on bare MCUs without OS RTC,
/// host-provisioned deployments, or deterministic tests).
/// Returns false and leaves state unchanged if `utc_epoch < kMinValidUtcEpoch`.
bool seedUtcEpoch(i64 utc_epoch) FL_NO_EXCEPT;

/// Clear any software-seeded UTC offset so `utcEpoch()` resumes reading the
/// platform OS/SNTP wall clock directly.
void clearSeededUtcEpoch() FL_NO_EXCEPT;

}  // namespace fl
