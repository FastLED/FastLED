#pragma once

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"
#include "fl/time/solar.h"

namespace fl {

/// Current lighting phase along the dusk-to-dawn cycle.
enum class SolarPhase : u8 {
    DAY = 0,
    DUSK = 1,
    NIGHT = 2,
    DAWN = 3,
};

/// Interpolation curve for dusk/dawn transitions.
enum class RampCurve : u8 {
    LINEAR = 0,
    SMOOTHSTEP = 1,
    COSINE = 2,
};

/// Configuration for DuskToDawn lighting schedule.
struct DuskToDawnConfig {
    GeoLocation mLocation;
    Twilight mTwilight = Twilight::CIVIL;
    RampCurve mCurve = RampCurve::SMOOTHSTEP;
    i32 mDuskOffsetSec = 0;      ///< Shift dusk earlier (<0) or later (>0), clamped to [-43200, +43200]
    i32 mDawnOffsetSec = 0;      ///< Shift dawn earlier (<0) or later (>0), clamped to [-43200, +43200]
    u32 mRampDurationSec = 0;    ///< 0 => natural twilight window; otherwise clamped to <= 43200 s
    float mDayGain = 0.0f;       ///< Output gain during daytime [0.0, 1.0]
    float mNightGain = 1.0f;     ///< Output gain during nighttime [0.0, 1.0]
    float mFallbackGain = 1.0f;  ///< Fail-open gain when UTC or location is invalid
};

/// Day-cached O(1) per-frame dusk-to-dawn gain scheduler.
///
/// Recomputes solar ephemeris at most once per local solar day (or when
/// configuration/location changes). Safe for 60+ FPS render loops with zero
/// dynamic allocation.
class DuskToDawn {
  public:
    DuskToDawn() FL_NO_EXCEPT = default;
    explicit DuskToDawn(const DuskToDawnConfig& cfg) FL_NO_EXCEPT;

    void setConfig(const DuskToDawnConfig& cfg) FL_NO_EXCEPT;
    void setLocation(GeoLocation loc) FL_NO_EXCEPT;
    const DuskToDawnConfig& config() const FL_NO_EXCEPT { return mConfig; }

    /// Compute normalized output gain in [0.0f, 1.0f] for utc_epoch.
    float gain(i64 utc_epoch) FL_NO_EXCEPT;

    /// Compute 8-bit output gain in [0, 255] for utc_epoch.
    u8 gain8(i64 utc_epoch) FL_NO_EXCEPT;

    /// Compute 16-bit output gain in [0, 65535] for utc_epoch.
    u16 gain16(i64 utc_epoch) FL_NO_EXCEPT;

    /// Current solar phase (DAY, DUSK, NIGHT, DAWN) for utc_epoch.
    SolarPhase phase(i64 utc_epoch) FL_NO_EXCEPT;

    /// Cached SolarDay for the local solar day containing utc_epoch.
    const SolarDay& solarDay(i64 utc_epoch) FL_NO_EXCEPT;

  private:
    void ensureDayCached(i64 utc_epoch) FL_NO_EXCEPT;

    DuskToDawnConfig mConfig;
    i64 mCachedDayIndex = 0;
    bool mHasCache = false;
    SolarDay mCachedDay;
    SolarDay mPrevDay;
    SolarDay mNextDay;
};

}  // namespace fl
