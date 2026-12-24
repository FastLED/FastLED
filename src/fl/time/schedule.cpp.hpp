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

struct DayContribution {
    float mDaylight = 0.0f;  // 0.0 = full night, 1.0 = full day
    SolarPhase mPhase = SolarPhase::NIGHT;
};

// Evaluate a single SolarDay's continuous daylight envelope [0.0, 1.0].
// Using min(dawn_up, dusk_down) guarantees continuity even when aggressive
// offsets cause dawn and dusk to overlap or invert within the same day.
DayContribution evalDay(i64 utc_epoch, const SolarDay& day,
                        const DuskToDawnConfig& cfg) FL_NO_EXCEPT {
    DayContribution out;
    if (day.mStatus != SolarStatus::NORMAL) {
        return out;
    }

    const TransitionWindows w = computeWindows(day, cfg);
    float dawn_up = 1.0f;
    bool in_dawn = false;
    if (utc_epoch < w.mDawnStart) {
        dawn_up = 0.0f;
    } else if (utc_epoch < w.mDawnEnd) {
        const float span = static_cast<float>(w.mDawnEnd - w.mDawnStart);
        const float u = static_cast<float>(utc_epoch - w.mDawnStart) / span;
        dawn_up = applyCurve(u, cfg.mCurve);
        in_dawn = true;
    }

    float dusk_down = 1.0f;
    bool in_dusk = false;
    if (utc_epoch >= w.mDuskEnd) {
        dusk_down = 0.0f;
    } else if (utc_epoch >= w.mDuskStart) {
        const float span = static_cast<float>(w.mDuskEnd - w.mDuskStart);
        const float u = static_cast<float>(utc_epoch - w.mDuskStart) / span;
        dusk_down = 1.0f - applyCurve(u, cfg.mCurve);
        in_dusk = true;
    }

    if (dawn_up <= dusk_down) {
        out.mDaylight = dawn_up;
        if (dawn_up <= 0.0f) {
            out.mPhase = SolarPhase::NIGHT;
        } else if (in_dawn) {
            out.mPhase = SolarPhase::DAWN;
        } else if (in_dusk) {
            out.mPhase = SolarPhase::DUSK;
        } else {
            out.mPhase = SolarPhase::DAY;
        }
    } else {
        out.mDaylight = dusk_down;
        if (dusk_down <= 0.0f) {
            out.mPhase = SolarPhase::NIGHT;
        } else if (in_dusk) {
            out.mPhase = SolarPhase::DUSK;
        } else if (in_dawn) {
            out.mPhase = SolarPhase::DAWN;
        } else {
            out.mPhase = SolarPhase::DAY;
        }
    }
    return out;
}

// Blend {prev, cur, next} continuously via max(daylight) so overlapping
// adjacent-day ramps (e.g. dusk extending past midnight or next dawn starting
// before midnight) never produce step discontinuities.
DayContribution evalCombined(i64 utc_epoch, const SolarDay& prev_day,
                             const SolarDay& cur_day, const SolarDay& next_day,
                             const DuskToDawnConfig& cfg) FL_NO_EXCEPT {
    DayContribution best = evalDay(utc_epoch, cur_day, cfg);
    const DayContribution prev_c = evalDay(utc_epoch, prev_day, cfg);
    if (prev_c.mDaylight > best.mDaylight) {
        best = prev_c;
    }
    const DayContribution next_c = evalDay(utc_epoch, next_day, cfg);
    if (next_c.mDaylight > best.mDaylight) {
        best = next_c;
    }
    return best;
}

inline bool isValidScheduleTime(i64 utc_epoch) FL_NO_EXCEPT {
    return utc_epoch >= kMinValidUtcEpoch && utc_epoch <= kMaxSolarUtcEpoch;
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
    if (!mConfig.mLocation.isValid() || !isValidScheduleTime(utc_epoch)) {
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
        mPrevDay = (utc_epoch >= kMinSolarUtcEpoch + kSecondsPerDay)
                       ? fl::solarDay(utc_epoch - kSecondsPerDay,
                                      mConfig.mLocation, mConfig.mTwilight)
                       : SolarDay();
        mNextDay = (utc_epoch <= kMaxSolarUtcEpoch - kSecondsPerDay)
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
    if (!mConfig.mLocation.isValid() || !isValidScheduleTime(utc_epoch)) {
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

    return evalCombined(utc_epoch, mPrevDay, mCachedDay, mNextDay, mConfig)
        .mPhase;
}

float DuskToDawn::gain(i64 utc_epoch) FL_NO_EXCEPT {
    if (!mConfig.mLocation.isValid() || !isValidScheduleTime(utc_epoch)) {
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

    const DayContribution c =
        evalCombined(utc_epoch, mPrevDay, mCachedDay, mNextDay, mConfig);
    const float night_weight = clamp01(1.0f - c.mDaylight);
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
