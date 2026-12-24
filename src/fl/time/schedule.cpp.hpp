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

inline i64 clampOffsetSec(i32 offset_sec) FL_NO_EXCEPT {
    constexpr i64 kMaxOffset = 43200LL;  // +-12 hours
    const i64 v = static_cast<i64>(offset_sec);
    if (v < -kMaxOffset) {
        return -kMaxOffset;
    }
    if (v > kMaxOffset) {
        return kMaxOffset;
    }
    return v;
}

inline i64 clampRampSec(u32 ramp_sec) FL_NO_EXCEPT {
    constexpr u32 kMaxRamp = 43200u;  // 12 hours
    return static_cast<i64>(ramp_sec > kMaxRamp ? kMaxRamp : ramp_sec);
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
    const i64 dawn_off = clampOffsetSec(cfg.mDawnOffsetSec);
    const i64 dusk_off = clampOffsetSec(cfg.mDuskOffsetSec);
    if (cfg.mRampDurationSec > 0u) {
        const i64 ramp = clampRampSec(cfg.mRampDurationSec);
        // Explicit ramp: dusk begins at sunset (+offset) and completes over
        // ramp; dawn finishes at sunrise (+offset).
        w.mDawnEnd = day.mSunriseUtc + dawn_off;
        w.mDawnStart = w.mDawnEnd - ramp;
        w.mDuskStart = day.mSunsetUtc + dusk_off;
        w.mDuskEnd = w.mDuskStart + ramp;
    } else {
        // Natural twilight window: twilight start -> sunrise (dawn) and
        // sunset -> twilight end (dusk).
        w.mDawnStart = day.mTwilightStartUtc + dawn_off;
        w.mDawnEnd = day.mSunriseUtc + dawn_off;
        w.mDuskStart = day.mSunsetUtc + dusk_off;
        w.mDuskEnd = day.mTwilightEndUtc + dusk_off;
    }
    return w;
}

struct DayContribution {
    float mDaylight = 0.0f;  // 0.0 = full night, 1.0 = full day
    SolarPhase mPhase = SolarPhase::NIGHT;
};

// Evaluate a single SolarDay's continuous daylight envelope [0.0, 1.0].
// Supports NORMAL, POLAR_DAY, SUNSET_ONLY, and SUNRISE_ONLY cleanly.
// Using min(dawn_up, dusk_down) guarantees continuity even when offsets cause
// dawn and dusk to overlap or invert within the same day.
DayContribution evalDay(i64 utc_epoch, const SolarDay& day,
                        const DuskToDawnConfig& cfg,
                        bool is_primary_day) FL_NO_EXCEPT {
    DayContribution out;
    if (day.mStatus == SolarStatus::POLAR_DAY) {
        if (is_primary_day) {
            out.mDaylight = 1.0f;
            out.mPhase = SolarPhase::DAY;
        }
        return out;
    }
    if (day.mStatus != SolarStatus::NORMAL &&
        day.mStatus != SolarStatus::SUNSET_ONLY &&
        day.mStatus != SolarStatus::SUNRISE_ONLY) {
        return out;
    }

    const TransitionWindows w = computeWindows(day, cfg);
    const bool has_dawn = (day.mStatus == SolarStatus::NORMAL ||
                           day.mStatus == SolarStatus::SUNRISE_ONLY);
    const bool has_dusk = (day.mStatus == SolarStatus::NORMAL ||
                           day.mStatus == SolarStatus::SUNSET_ONLY);

    float dawn_up = 1.0f;
    bool in_dawn = false;
    if (has_dawn) {
        if (utc_epoch < w.mDawnStart) {
            dawn_up = 0.0f;
        } else if (utc_epoch < w.mDawnEnd) {
            const float span = static_cast<float>(w.mDawnEnd - w.mDawnStart);
            const float u = static_cast<float>(utc_epoch - w.mDawnStart) / span;
            dawn_up = applyCurve(u, cfg.mCurve);
            in_dawn = true;
        }
    } else if (!is_primary_day) {
        // For SUNSET_ONLY as a neighbor day, keep its daylight active from its
        // solar noon through its (possibly midnight-shifted) dusk ramp.
        if (utc_epoch < day.mSolarNoonUtc) {
            return out;
        }
    }

    float dusk_down = 1.0f;
    bool in_dusk = false;
    if (has_dusk) {
        if (utc_epoch >= w.mDuskEnd) {
            dusk_down = 0.0f;
        } else if (utc_epoch >= w.mDuskStart) {
            const float span = static_cast<float>(w.mDuskEnd - w.mDuskStart);
            const float u = static_cast<float>(utc_epoch - w.mDuskStart) / span;
            dusk_down = 1.0f - applyCurve(u, cfg.mCurve);
            in_dusk = true;
        }
    } else if (!is_primary_day) {
        // For SUNRISE_ONLY as a neighbor day, keep its daylight active from its
        // (possibly pre-midnight-shifted) dawn ramp up to its solar noon.
        if (utc_epoch >= day.mSolarNoonUtc) {
            return out;
        }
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
// adjacent-day ramps (clamped to +-12h offsets and <=12h ramps, so only
// K-1, K, K+1 can reach day K) never produce step discontinuities.
DayContribution evalCombined(i64 utc_epoch, const SolarDay& prev_day,
                             const SolarDay& cur_day, const SolarDay& next_day,
                             const DuskToDawnConfig& cfg) FL_NO_EXCEPT {
    DayContribution best = evalDay(utc_epoch, cur_day, cfg, true);
    const DayContribution prev_c = evalDay(utc_epoch, prev_day, cfg, false);
    if (prev_c.mDaylight > best.mDaylight) {
        best = prev_c;
    }
    const DayContribution next_c = evalDay(utc_epoch, next_day, cfg, false);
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
        // Anchor all three cached days on the cached day's mean local solar
        // noon (depends solely on day_idx, clamped within solar epoch bounds).
        const i64 lon_off = static_cast<i64>(
            static_cast<double>(mConfig.mLocation.mLongitude) * 240.0);
        i64 day_center = day_idx * kSecondsPerDay + 43200LL - lon_off;
        if (day_center > kMaxSolarUtcEpoch) {
            day_center = kMaxSolarUtcEpoch;
        }
        if (day_center < kMinSolarUtcEpoch) {
            day_center = kMinSolarUtcEpoch;
        }
        mCachedDay =
            fl::solarDay(day_center, mConfig.mLocation, mConfig.mTwilight);
        mPrevDay = (day_center >= kMinSolarUtcEpoch + kSecondsPerDay)
                       ? fl::solarDay(day_center - kSecondsPerDay,
                                      mConfig.mLocation, mConfig.mTwilight)
                       : SolarDay();
        mNextDay = (day_center <= kMaxSolarUtcEpoch - kSecondsPerDay)
                       ? fl::solarDay(day_center + kSecondsPerDay,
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
