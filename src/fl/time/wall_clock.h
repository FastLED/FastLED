#pragma once

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {

/// Read the current UTC wall-clock epoch in seconds since 1970-01-01 UTC.
/// Uses any explicitly seeded epoch (advancing via monotonic micros64()), or
/// falls back to the platform OS/SNTP wall clock (`fl::platforms::utcEpoch()`).
/// Returns 0 if no valid wall clock is available yet.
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
