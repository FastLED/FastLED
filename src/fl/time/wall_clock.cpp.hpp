#include "fl/time/wall_clock.h"
#include "fl/stl/chrono.h"
#include "fl/stl/mutex.h"
#include "fl/time/calendar.h"
#include "platforms/wall_clock.h"

namespace fl {

namespace {

struct WallClockSeedState {
    fl::mutex mMutex;
    i64 mSeedEpoch = 0;
    u64 mSeedUptimeMs = 0;
    bool mSeeded = false;
};

WallClockSeedState& seedState() FL_NO_EXCEPT {
    static WallClockSeedState s;
    return s;
}

}  // namespace

i64 utcEpoch() FL_NO_EXCEPT {
    WallClockSeedState& st = seedState();
    {
        fl::unique_lock<fl::mutex> lock(st.mMutex);
        if (st.mSeeded) {
            const u64 now_ms = fl::millis64();
            const u64 delta_sec =
                now_ms >= st.mSeedUptimeMs
                    ? ((now_ms - st.mSeedUptimeMs) / 1000ULL)
                    : 0ULL;
            const u64 max_i64 = static_cast<u64>(kInt64Max);
            const u64 base = static_cast<u64>(st.mSeedEpoch);
            if (delta_sec >= max_i64 - base) {
                return kInt64Max;
            }
            return static_cast<i64>(base + delta_sec);
        }
    }
    return fl::platforms::utcEpoch();
}

bool isUtcValid() FL_NO_EXCEPT {
    return utcEpoch() >= kMinValidUtcEpoch;
}

bool seedUtcEpoch(i64 utc_epoch) FL_NO_EXCEPT {
    if (utc_epoch < kMinValidUtcEpoch) {
        return false;
    }
    WallClockSeedState& st = seedState();
    fl::unique_lock<fl::mutex> lock(st.mMutex);
    st.mSeedEpoch = utc_epoch;
    st.mSeedUptimeMs = fl::millis64();
    st.mSeeded = true;
    return true;
}

void clearSeededUtcEpoch() FL_NO_EXCEPT {
    WallClockSeedState& st = seedState();
    fl::unique_lock<fl::mutex> lock(st.mMutex);
    st.mSeeded = false;
}

}  // namespace fl
