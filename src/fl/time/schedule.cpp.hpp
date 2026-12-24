#include "fl/time/schedule.h"
#include "fl/math/math.h"
#include "fl/time/calendar.h"

namespace fl {

namespace {

inline float clamp01(float v) FL_NO_EXCEPT {
    // Reject NaN safely into 0.0f so integer casts never encounter NaN UB.
    if (!(v > 0.0f)) {
        return 0.0f;
    }
    if (v >= 1.0f) {
        return 1.0f;
    }
    return v;
}

inline float applyCurve(float u, RampCurve curve) FL_NO_EXCEPT {
    const float t = clamp01(u);
    switch (curve) {
        case RampCurve::LINEAR:
            return t;
        case RampCurve::SMOOTHSTEP:
            return t * t * (3.0f - 2.0f * t);
        case RampCurve::COSINE:
            return 0.5f * (1.0f - fl::cosf(t * static_cast<float>(FL_PI)));
    }
    return t;
}

inline float lerpGain(float a, float b, float t) FL_NO_EXCEPT {
    const float ca = clamp01(a);
    const float cb = clamp01(b);
    return clamp01(ca + (cb - ca) * clamp01(t));
}

struct TransitionWindows {
    i64 mDawnStart = 0;
    i64 mDawnEnd = 0;
    i64 mDuskStart = 0;
    i64 mDuskEnd = 0;
};

TransitionWindows computeWindows(const SolarDay& day,
                                 const DuskToDawnConfig& cfg) FL_NO_EXCEPT {
    TransitionWindows w;
    if (cfg.mRampDurationSec > 0u) {
        const i64 ramp = static_cast<i64>(cfg.mRampDurationSec);
        // Explicit ramp: dusk begins at sunset (+offset) and completes over
        // mRampDurationSec; dawn finishes at sunrise (+offset).
        w.mDawnEnd = day.mSunriseUtc + static_cast<i64>(cfg.mDawnOffsetSec);
        w.mDawnStart = w.mDawnEnd - ramp;
        w.mDuskStart = day.mSunsetUtc + static_cast<i64>(cfg.mDuskOffsetSec);
        w.mDuskEnd = w.mDuskStart + ramp;
    } else {
        // Natural twilight window: twilight start -> sunrise (dawn) and
        // sunset -> twilight end (dusk).
        w.mDawnStart =
            day.mTwilightStartUtc + static_cast<i64>(cfg.mDawnOffsetSec);
        w.mDawnEnd = day.mSunriseUtc + static_cast<i64>(cfg.mDawnOffsetSec);
        w.mDuskStart = day.mSunsetUtc + static_cast<i64>(cfg.mDuskOffsetSec);
        w.mDuskEnd =
            day.mTwilightEndUtc + static_cast<i64>(cfg.mDuskOffsetSec);
    }
    return w;
}

// Compute normalized night-weight in [0.0, 1.0] smoothly even if offsets
// cause dawn and dusk windows to overlap/invert or spill past local midnight
// from the previous day's dusk or into the next day's dawn.
float computeNightWeight(i64 utc_epoch, const TransitionWindows& w,
                         const SolarDay& prev_day, const SolarDay& next_day,
                         const DuskToDawnConfig& cfg) FL_NO_EXCEPT {
    // Check if previous day's dusk ramp extends past local solar midnight.
    if (prev_day.mStatus == SolarStatus::NORMAL) {
        const TransitionWindows pw = computeWindows(prev_day, cfg);
        if (utc_epoch >= pw.mDuskStart && utc_epoch < pw.mDuskEnd) {
            const float span = static_cast<float>(pw.mDuskEnd - pw.mDuskStart);
            const float u = static_cast<float>(utc_epoch - pw.mDuskStart) / span;
            return applyCurve(u, cfg.mCurve);
        }
    }

    // Check if next day's dawn ramp starts before local solar midnight.
    if (next_day.mStatus == SolarStatus::NORMAL) {
        const TransitionWindows nw = computeWindows(next_day, cfg);
        if (utc_epoch >= nw.mDawnStart && utc_epoch < nw.mDawnEnd) {
            const float span = static_cast<float>(nw.mDawnEnd - nw.mDawnStart);
            const float u = static_cast<float>(utc_epoch - nw.mDawnStart) / span;
            return 1.0f - applyCurve(u, cfg.mCurve);
        }
    }

    // Dawn contribution: 1.0 before mDawnStart, ramping down to 0.0 at mDawnEnd.
    float dawn_night = 0.0f;
    if (utc_epoch < w.mDawnStart) {
        dawn_night = 1.0f;
    } else if (utc_epoch < w.mDawnEnd) {
        const float span = static_cast<float>(w.mDawnEnd - w.mDawnStart);
        const float u = static_cast<float>(utc_epoch - w.mDawnStart) / span;
        dawn_night = 1.0f - applyCurve(u, cfg.mCurve);
    }

    // Dusk contribution: 0.0 before mDuskStart, ramping up to 1.0 at mDuskEnd.
    float dusk_night = 0.0f;
    if (utc_epoch >= w.mDuskEnd) {
        dusk_night = 1.0f;
    } else if (utc_epoch >= w.mDuskStart) {
        const float span = static_cast<float>(w.mDuskEnd - w.mDuskStart);
        const float u = static_cast<float>(utc_epoch - w.mDuskStart) / span;
        dusk_night = applyCurve(u, cfg.mCurve);
    }

    return dawn_night >= dusk_night ? dawn_night : dusk_night;
}

}  // namespace

DuskToDawn::DuskToDawn(const DuskToDawnConfig& cfg) FL_NO_EXCEPT
    : mConfig(cfg) {}

void DuskToDawn::setConfig(const DuskToDawnConfig& cfg) FL_NO_EXCEPT {
    mConfig = cfg;
    mHasCache = false;
}

void DuskToDawn::setLocation(GeoLocation loc) FL_NO_EXCEPT {
    mConfig.mLocation = loc;
    mHasCache = false;
}

void DuskToDawn::ensureDayCached(i64 utc_epoch) FL_NO_EXCEPT {
    if (!mConfig.mLocation.isValid() || utc_epoch < kMinValidUtcEpoch) {
        mCachedDay = SolarDay();
        mPrevDay = SolarDay();
        mNextDay = SolarDay();
        mHasCache = false;
        return;
    }
    const i64 day_idx =
        localSolarDayIndex(utc_epoch, mConfig.mLocation.mLongitude);
    if (!mHasCache || day_idx != mCachedDayIndex) {
        mCachedDay =
            fl::solarDay(utc_epoch, mConfig.mLocation, mConfig.mTwilight);
        // Neighboring days preserve smooth dusk/dawn ramps that cross local
        // solar midnight when positive dusk offsets or negative dawn offsets
        // are configured. Computed once per 24h solar day (O(1) per frame).
        mPrevDay = (utc_epoch > kInt64Min + kSecondsPerDay)
                       ? fl::solarDay(utc_epoch - kSecondsPerDay,
                                      mConfig.mLocation, mConfig.mTwilight)
                       : SolarDay();
        mNextDay = (utc_epoch < kInt64Max - kSecondsPerDay)
                       ? fl::solarDay(utc_epoch + kSecondsPerDay,
                                      mConfig.mLocation, mConfig.mTwilight)
                       : SolarDay();
        mCachedDayIndex = day_idx;
        mHasCache = true;
    }
}

const SolarDay& DuskToDawn::solarDay(i64 utc_epoch) FL_NO_EXCEPT {
    ensureDayCached(utc_epoch);
    return mCachedDay;
}

SolarPhase DuskToDawn::phase(i64 utc_epoch) FL_NO_EXCEPT {
    if (!mConfig.mLocation.isValid() || utc_epoch < kMinValidUtcEpoch) {
        return SolarPhase::NIGHT;
    }
    ensureDayCached(utc_epoch);
    if (mCachedDay.mStatus == SolarStatus::POLAR_DAY) {
        return SolarPhase::DAY;
    }
    if (mCachedDay.mStatus == SolarStatus::POLAR_NIGHT ||
        mCachedDay.mStatus == SolarStatus::INVALID) {
        return SolarPhase::NIGHT;
    }

    if (mPrevDay.mStatus == SolarStatus::NORMAL) {
        const TransitionWindows pw = computeWindows(mPrevDay, mConfig);
        if (utc_epoch >= pw.mDuskStart && utc_epoch < pw.mDuskEnd) {
            return SolarPhase::DUSK;
        }
    }
    if (mNextDay.mStatus == SolarStatus::NORMAL) {
        const TransitionWindows nw = computeWindows(mNextDay, mConfig);
        if (utc_epoch >= nw.mDawnStart && utc_epoch < nw.mDawnEnd) {
            return SolarPhase::DAWN;
        }
    }

    const TransitionWindows w = computeWindows(mCachedDay, mConfig);
    if (utc_epoch < w.mDawnStart || utc_epoch >= w.mDuskEnd) {
        return SolarPhase::NIGHT;
    }
    const bool in_dawn = utc_epoch < w.mDawnEnd;
    const bool in_dusk = utc_epoch >= w.mDuskStart;
    if (in_dawn && in_dusk) {
        const i64 mid = (w.mDawnEnd + w.mDuskStart) / 2;
        return utc_epoch < mid ? SolarPhase::DAWN : SolarPhase::DUSK;
    }
    if (in_dawn) {
        return SolarPhase::DAWN;
    }
    if (in_dusk) {
        return SolarPhase::DUSK;
    }
    return SolarPhase::DAY;
}

float DuskToDawn::gain(i64 utc_epoch) FL_NO_EXCEPT {
    if (!mConfig.mLocation.isValid() || utc_epoch < kMinValidUtcEpoch) {
        return clamp01(mConfig.mFallbackGain);
    }
    ensureDayCached(utc_epoch);
    if (mCachedDay.mStatus == SolarStatus::INVALID) {
        return clamp01(mConfig.mFallbackGain);
    }
    if (mCachedDay.mStatus == SolarStatus::POLAR_DAY) {
        return clamp01(mConfig.mDayGain);
    }
    if (mCachedDay.mStatus == SolarStatus::POLAR_NIGHT) {
        return clamp01(mConfig.mNightGain);
    }

    const TransitionWindows w = computeWindows(mCachedDay, mConfig);
    const float night_weight =
        computeNightWeight(utc_epoch, w, mPrevDay, mNextDay, mConfig);
    return lerpGain(mConfig.mDayGain, mConfig.mNightGain, night_weight);
}

u8 DuskToDawn::gain8(i64 utc_epoch) FL_NO_EXCEPT {
    const float g = clamp01(gain(utc_epoch));
    const i32 scaled = static_cast<i32>(g * 255.0f + 0.5f);
    if (scaled <= 0) {
        return 0u;
    }
    if (scaled >= 255) {
        return 255u;
    }
    return static_cast<u8>(scaled);
}

u16 DuskToDawn::gain16(i64 utc_epoch) FL_NO_EXCEPT {
    const float g = clamp01(gain(utc_epoch));
    const i32 scaled = static_cast<i32>(g * 65535.0f + 0.5f);
    if (scaled <= 0) {
        return 0u;
    }
    if (scaled >= 65535) {
        return 65535u;
    }
    return static_cast<u16>(scaled);
}

}  // namespace fl
