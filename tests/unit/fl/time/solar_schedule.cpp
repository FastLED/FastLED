// Unit tests for fl::time (Layer 1: UTC calendar, NOAA solar ephemeris,
// DuskToDawn scheduler, and wall_clock).

#include "fl/time/calendar.h"
#include "fl/time/schedule.h"
#include "fl/time/solar.h"
#include "fl/time/wall_clock.h"
#include "fl/math/math.h"
#include "test.h"

using namespace fl;

namespace {

// Helper to build a UTC epoch cleanly using fl::dateTimeToUtcEpoch.
i64 makeUtc(i32 year, u8 month, u8 day, u8 hour, u8 minute, u8 second = 0) {
    UtcDateTime dt;
    dt.mYear = year;
    dt.mMonth = month;
    dt.mDay = day;
    dt.mHour = hour;
    dt.mMinute = minute;
    dt.mSecond = second;
    return dateTimeToUtcEpoch(dt);
}

} // namespace

FL_TEST_CASE("fl::time::calendar — epoch <-> UtcDateTime round-trip & leap years") {
    // 1970-01-01 00:00:00 UTC
    {
        const UtcDateTime dt = utcEpochToDateTime(0);
        FL_CHECK_EQ(dt.mYear, 1970);
        FL_CHECK_EQ(dt.mMonth, 1);
        FL_CHECK_EQ(dt.mDay, 1);
        FL_CHECK_EQ(dt.mHour, 0);
        FL_CHECK_EQ(dt.mMinute, 0);
        FL_CHECK_EQ(dt.mSecond, 0);
        FL_CHECK_EQ(dateTimeToUtcEpoch(dt), 0LL);
    }

    // 2024-02-29 23:59:59 UTC (leap day)
    {
        const i64 ep = 1709251199LL;
        const UtcDateTime dt = utcEpochToDateTime(ep);
        FL_CHECK_EQ(dt.mYear, 2024);
        FL_CHECK_EQ(dt.mMonth, 2);
        FL_CHECK_EQ(dt.mDay, 29);
        FL_CHECK_EQ(dt.mHour, 23);
        FL_CHECK_EQ(dt.mMinute, 59);
        FL_CHECK_EQ(dt.mSecond, 59);
        FL_CHECK_EQ(dateTimeToUtcEpoch(dt), ep);
    }

    // 2026-12-23 12:34:56 UTC
    {
        const i64 ep = makeUtc(2026, 12, 23, 12, 34, 56);
        const UtcDateTime dt = utcEpochToDateTime(ep);
        FL_CHECK_EQ(dt.mYear, 2026);
        FL_CHECK_EQ(dt.mMonth, 12);
        FL_CHECK_EQ(dt.mDay, 23);
        FL_CHECK_EQ(dt.mHour, 12);
        FL_CHECK_EQ(dt.mMinute, 34);
        FL_CHECK_EQ(dt.mSecond, 56);
    }

    // Post-2038 (64-bit safety): 2040-06-21 00:00:00 UTC
    {
        const i64 ep = makeUtc(2040, 6, 21, 0, 0, 0);
        FL_CHECK(ep > 2147483647LL);
        const UtcDateTime dt = utcEpochToDateTime(ep);
        FL_CHECK_EQ(dt.mYear, 2040);
        FL_CHECK_EQ(dt.mMonth, 6);
        FL_CHECK_EQ(dt.mDay, 21);
        FL_CHECK_EQ(dateTimeToUtcEpoch(dt), ep);
    }
}

FL_TEST_CASE("fl::time::solar — NOAA accuracy across cities, seasons, and UTC midnight wrap") {
    // Tolerance: <= 120 seconds (2 minutes) vs NOAA reference calculator.
    constexpr i64 kTolSec = 120;

    // 1. San Jose, CA (37.3382 N, -121.8863 E) — Winter solstice 2026-12-21
    //    NOAA ref: Sunrise ~15:18 UTC (07:18 PST), Sunset ~00:54 UTC Dec 22 (16:54 PST)
    //    Also tests UTC midnight wraparound: querying at 2026-12-22 02:00 UTC (18:00 PST Dec 21)
    //    must still resolve the Dec 21 local solar day!
    {
        const GeoLocation sj{37.3382f, -121.8863f};
        const SolarDay d = solarDay(makeUtc(2026, 12, 22, 2, 0, 0), sj, Twilight::CIVIL);
        FL_CHECK_EQ(d.mStatus, SolarStatus::NORMAL);
        const i64 expectedRise = makeUtc(2026, 12, 21, 15, 18, 0);
        const i64 expectedSet = makeUtc(2026, 12, 22, 0, 54, 0);
        FL_CHECK(fl::abs(d.mSunriseUtc - expectedRise) <= kTolSec);
        FL_CHECK(fl::abs(d.mSunsetUtc - expectedSet) <= kTolSec);
        FL_CHECK(d.mTwilightStartUtc < d.mSunriseUtc);
        FL_CHECK(d.mSunriseUtc < d.mSolarNoonUtc);
        FL_CHECK(d.mSolarNoonUtc < d.mSunsetUtc);
        FL_CHECK(d.mSunsetUtc < d.mTwilightEndUtc);
    }

    // 2. San Jose, CA — Summer solstice 2026-06-21
    //    NOAA ref: Sunrise ~12:47 UTC (05:47 PDT), Sunset ~03:32 UTC Jun 22 (20:32 PDT)
    {
        const GeoLocation sj{37.3382f, -121.8863f};
        const SolarDay d = solarDay(makeUtc(2026, 6, 21, 20, 0, 0), sj, Twilight::CIVIL);
        FL_CHECK_EQ(d.mStatus, SolarStatus::NORMAL);
        const i64 expectedRise = makeUtc(2026, 6, 21, 12, 47, 0);
        const i64 expectedSet = makeUtc(2026, 6, 22, 3, 32, 0);
        FL_CHECK(fl::abs(d.mSunriseUtc - expectedRise) <= kTolSec);
        FL_CHECK(fl::abs(d.mSunsetUtc - expectedSet) <= kTolSec);
    }

    // 3. London, UK (51.5074 N, -0.1278 E) — Spring equinox 2026-03-20
    //    NOAA ref: Sunrise ~06:03 UTC, Sunset ~18:13 UTC
    {
        const GeoLocation london{51.5074f, -0.1278f};
        const SolarDay d = solarDay(makeUtc(2026, 3, 20, 12, 0, 0), london, Twilight::CIVIL);
        FL_CHECK_EQ(d.mStatus, SolarStatus::NORMAL);
        const i64 expectedRise = makeUtc(2026, 3, 20, 6, 3, 0);
        const i64 expectedSet = makeUtc(2026, 3, 20, 18, 13, 0);
        FL_CHECK(fl::abs(d.mSunriseUtc - expectedRise) <= kTolSec);
        FL_CHECK(fl::abs(d.mSunsetUtc - expectedSet) <= kTolSec);
    }

    // 4. Tokyo, Japan (35.6762 N, +139.6503 E) — Autumn equinox 2026-09-23
    //    NOAA ref: Sunrise ~20:29 UTC Sep 22 (05:29 JST), Sunset ~08:37 UTC Sep 23 (17:37 JST)
    //    Tests positive longitude UTC previous-day sunrise wraparound!
    {
        const GeoLocation tokyo{35.6762f, 139.6503f};
        const SolarDay d = solarDay(makeUtc(2026, 9, 23, 3, 0, 0), tokyo, Twilight::CIVIL);
        FL_CHECK_EQ(d.mStatus, SolarStatus::NORMAL);
        const i64 expectedRise = makeUtc(2026, 9, 22, 20, 29, 0);
        const i64 expectedSet = makeUtc(2026, 9, 23, 8, 37, 0);
        FL_CHECK(fl::abs(d.mSunriseUtc - expectedRise) <= kTolSec);
        FL_CHECK(fl::abs(d.mSunsetUtc - expectedSet) <= kTolSec);
    }

    // 5. Sydney, Australia (-33.8688 S, +151.2093 E) — Dec 21 (Southern summer)
    //    NOAA ref: Sunrise ~18:40 UTC Dec 20 (05:40 AEDT), Sunset ~09:05 UTC Dec 21 (20:05 AEDT)
    {
        const GeoLocation sydney{-33.8688f, 151.2093f};
        const SolarDay d = solarDay(makeUtc(2026, 12, 21, 2, 0, 0), sydney, Twilight::CIVIL);
        FL_CHECK_EQ(d.mStatus, SolarStatus::NORMAL);
        const i64 expectedRise = makeUtc(2026, 12, 20, 18, 40, 0);
        const i64 expectedSet = makeUtc(2026, 12, 21, 9, 5, 0);
        FL_CHECK(fl::abs(d.mSunriseUtc - expectedRise) <= kTolSec);
        FL_CHECK(fl::abs(d.mSunsetUtc - expectedSet) <= kTolSec);
    }
}

FL_TEST_CASE("fl::time::solar — polar day, polar night, invalid location, and solarPosition") {
    // Tromso, Norway (69.6492 N, 18.9553 E)
    const GeoLocation tromso{69.6492f, 18.9553f};
    {
        // Midnight sun on June 21
        const SolarDay summer = solarDay(makeUtc(2026, 6, 21, 12, 0, 0), tromso);
        FL_CHECK_EQ(summer.mStatus, SolarStatus::POLAR_DAY);

        // Polar night on Dec 21
        const SolarDay winter = solarDay(makeUtc(2026, 12, 21, 12, 0, 0), tromso);
        FL_CHECK_EQ(winter.mStatus, SolarStatus::POLAR_NIGHT);
    }

    // Invalid coordinates
    {
        const GeoLocation bad{95.0f, 0.0f};
        FL_CHECK_FALSE(bad.isValid());
        const SolarDay d = solarDay(makeUtc(2026, 6, 21, 12, 0, 0), bad);
        FL_CHECK_EQ(d.mStatus, SolarStatus::INVALID);
    }

    // Solar position elevation sanity at San Jose noon vs midnight
    {
        const GeoLocation sj{37.3382f, -121.8863f};
        const SolarPosition noon = solarPosition(makeUtc(2026, 6, 21, 20, 10, 0), sj);
        const SolarPosition midnight = solarPosition(makeUtc(2026, 6, 21, 8, 10, 0), sj);
        FL_CHECK(noon.mElevationDeg > 70.0f);
        FL_CHECK(midnight.mElevationDeg < -20.0f);
    }
}

FL_TEST_CASE("fl::time::DuskToDawn — smooth ramps, fail-open, polar, and cache invalidation") {
    const GeoLocation sj{37.3382f, -121.8863f};

    // 1. Fail-open when UTC time is unsynced (< kMinValidUtcEpoch) or location unset
    {
        DuskToDawn sched;
        FL_CHECK_EQ(sched.gain(makeUtc(2026, 12, 21, 20, 0, 0)), 1.0f);
        FL_CHECK_EQ(sched.gain8(makeUtc(2026, 12, 21, 20, 0, 0)), 255);

        DuskToDawnConfig cfg;
        cfg.mLocation = sj;
        cfg.mFallbackGain = 0.75f;
        sched.setConfig(cfg);
        FL_CHECK_CLOSE(sched.gain(1000LL), 0.75f, 0.001f);
        FL_CHECK_CLOSE(sched.gain(kMinValidUtcEpoch - 1), 0.75f, 0.001f);
    }

    // 2. Full 24h cycle in San Jose (natural civil twilight ramp)
    {
        DuskToDawnConfig cfg;
        cfg.mLocation = sj;
        cfg.mTwilight = Twilight::CIVIL;
        cfg.mCurve = RampCurve::SMOOTHSTEP;
        DuskToDawn sched(cfg);

        const SolarDay d = sched.solarDay(makeUtc(2026, 12, 21, 20, 0, 0));
        FL_CHECK_EQ(d.mStatus, SolarStatus::NORMAL);

        // Midday -> DAY, gain = 0.0
        FL_CHECK_EQ(sched.phase(d.mSolarNoonUtc), SolarPhase::DAY);
        FL_CHECK_EQ(sched.gain(d.mSolarNoonUtc), 0.0f);
        FL_CHECK_EQ(sched.gain8(d.mSolarNoonUtc), 0);

        // Mid-dusk -> DUSK, gain strictly between 0 and 1 (smoothstep midpoint = 0.5)
        const i64 midDusk = (d.mSunsetUtc + d.mTwilightEndUtc) / 2;
        FL_CHECK_EQ(sched.phase(midDusk), SolarPhase::DUSK);
        FL_CHECK_CLOSE(sched.gain(midDusk), 0.5f, 0.05f);

        // Late evening (after civil dusk, across UTC midnight) -> NIGHT, gain = 1.0
        const i64 evening = d.mTwilightEndUtc + 3600;
        FL_CHECK_EQ(sched.phase(evening), SolarPhase::NIGHT);
        FL_CHECK_EQ(sched.gain(evening), 1.0f);
        FL_CHECK_EQ(sched.gain8(evening), 255);
        FL_CHECK_EQ(sched.gain16(evening), 65535);

        // Pre-dawn -> NIGHT, gain = 1.0
        const i64 preDawn = d.mTwilightStartUtc - 1800;
        FL_CHECK_EQ(sched.phase(preDawn), SolarPhase::NIGHT);
        FL_CHECK_EQ(sched.gain(preDawn), 1.0f);

        // Mid-dawn -> DAWN, gain strictly between 0 and 1 (~0.5)
        const i64 midDawn = (d.mTwilightStartUtc + d.mSunriseUtc) / 2;
        FL_CHECK_EQ(sched.phase(midDawn), SolarPhase::DAWN);
        FL_CHECK_CLOSE(sched.gain(midDawn), 0.5f, 0.05f);
    }

    // 3. Explicit ramp duration (900 s = 15 min)
    {
        DuskToDawnConfig cfg;
        cfg.mLocation = sj;
        cfg.mRampDurationSec = 900;
        cfg.mCurve = RampCurve::LINEAR;
        DuskToDawn sched(cfg);

        const SolarDay d = sched.solarDay(makeUtc(2026, 12, 21, 20, 0, 0));
        FL_CHECK_CLOSE(sched.gain(d.mSunsetUtc), 0.0f, 0.001f);
        FL_CHECK_CLOSE(sched.gain(d.mSunsetUtc + 450), 0.5f, 0.01f);
        FL_CHECK_CLOSE(sched.gain(d.mSunsetUtc + 900), 1.0f, 0.001f);
        FL_CHECK_CLOSE(sched.gain(d.mSunriseUtc - 900), 1.0f, 0.001f);
        FL_CHECK_CLOSE(sched.gain(d.mSunriseUtc - 450), 0.5f, 0.01f);
        FL_CHECK_CLOSE(sched.gain(d.mSunriseUtc), 0.0f, 0.001f);
    }

    // 4. Polar day/night gain
    {
        DuskToDawnConfig cfg;
        cfg.mLocation = GeoLocation{69.6492f, 18.9553f};
        DuskToDawn sched(cfg);
        FL_CHECK_EQ(sched.gain(makeUtc(2026, 6, 21, 12, 0, 0)), 0.0f);
        FL_CHECK_EQ(sched.phase(makeUtc(2026, 6, 21, 12, 0, 0)), SolarPhase::DAY);
        FL_CHECK_EQ(sched.gain(makeUtc(2026, 12, 21, 12, 0, 0)), 1.0f);
        FL_CHECK_EQ(sched.phase(makeUtc(2026, 12, 21, 12, 0, 0)), SolarPhase::NIGHT);
    }

    // 5. Cache invalidation when changing location on the same timestamp
    {
        const i64 ts2 = makeUtc(2026, 6, 21, 15, 0, 0); // 08:00 PDT (DAY in SJ) vs 00:00 JST (NIGHT in Tokyo)
        DuskToDawnConfig cfg;
        cfg.mLocation = sj;
        DuskToDawn sched(cfg);
        FL_CHECK_EQ(sched.phase(ts2), SolarPhase::DAY);
        FL_CHECK_EQ(sched.gain(ts2), 0.0f);

        sched.setLocation(GeoLocation{35.6762f, 139.6503f});
        FL_CHECK_EQ(sched.phase(ts2), SolarPhase::NIGHT);
        FL_CHECK_EQ(sched.gain(ts2), 1.0f);
    }
}

FL_TEST_CASE("fl::time::wall_clock — seedUtcEpoch & isUtcValid") {
    // Seeding a valid UTC epoch makes isUtcValid() true and advances monotonically.
    const i64 seed = makeUtc(2026, 12, 23, 18, 0, 0);
    FL_CHECK(seedUtcEpoch(seed));
    FL_CHECK(isUtcValid());
    const i64 now = utcEpoch();
    FL_CHECK(now >= seed);
    FL_CHECK(now <= seed + 10);

    // Reject invalid epochs (< kMinValidUtcEpoch)
    FL_CHECK_FALSE(seedUtcEpoch(0));
    FL_CHECK_FALSE(seedUtcEpoch(kMinValidUtcEpoch - 1));
    clearSeededUtcEpoch();
}

FL_TEST_CASE("fl::time — edge cases (NaN, poles, white nights, OFFICIAL boundary, overlapping offsets, COSINE, pre-1970)") {
    // 1. Pre-1970 negative UTC epoch round-trip (1969-12-31 23:59:59 UTC = -1)
    {
        const UtcDateTime dt = utcEpochToDateTime(-1LL);
        FL_CHECK_EQ(dt.mYear, 1969);
        FL_CHECK_EQ(dt.mMonth, 12);
        FL_CHECK_EQ(dt.mDay, 31);
        FL_CHECK_EQ(dt.mHour, 23);
        FL_CHECK_EQ(dt.mMinute, 59);
        FL_CHECK_EQ(dt.mSecond, 59);
        FL_CHECK_EQ(dateTimeToUtcEpoch(dt), -1LL);
    }

    // 2. NaN/Inf location & NaN gains must not produce NaN or UB
    {
        const float nan_val = 0.0f / 0.0f;
        const GeoLocation nan_loc(nan_val, -121.0f);
        FL_CHECK_FALSE(nan_loc.isValid());
        FL_CHECK_EQ(solarDay(makeUtc(2026, 6, 21, 12, 0, 0), nan_loc).mStatus,
                    SolarStatus::INVALID);
        FL_CHECK_EQ(localSolarDayIndex(makeUtc(2026, 6, 21, 12, 0, 0), nan_val),
                    daysSinceEpoch(makeUtc(2026, 6, 21, 12, 0, 0)));

        DuskToDawnConfig cfg;
        cfg.mFallbackGain = nan_val;
        DuskToDawn sched(cfg);
        FL_CHECK_EQ(sched.gain(1000LL), 0.0f);
        FL_CHECK_EQ(sched.gain8(1000LL), 0);
        FL_CHECK_EQ(sched.gain16(1000LL), 0);
    }

    // 3. Exact North/South pole (lat = +-90) and antimeridian (lon = +-180)
    {
        FL_CHECK_EQ(solarDay(makeUtc(2026, 6, 21, 12, 0, 0), GeoLocation(90.0f, 0.0f)).mStatus,
                    SolarStatus::POLAR_DAY);
        FL_CHECK_EQ(solarDay(makeUtc(2026, 12, 21, 12, 0, 0), GeoLocation(90.0f, 0.0f)).mStatus,
                    SolarStatus::POLAR_NIGHT);
        FL_CHECK_EQ(solarDay(makeUtc(2026, 6, 21, 12, 0, 0), GeoLocation(-90.0f, 0.0f)).mStatus,
                    SolarStatus::POLAR_NIGHT);
        const SolarDay anti = solarDay(makeUtc(2026, 3, 20, 0, 0, 0), GeoLocation(0.0f, 180.0f));
        FL_CHECK_EQ(anti.mStatus, SolarStatus::NORMAL);
    }

    // 4. White nights (61 N in June: sun sets below horizon, but stays above -6 deg CIVIL twilight)
    {
        const GeoLocation helsinki(61.0f, 25.0f);
        const SolarDay d = solarDay(makeUtc(2026, 6, 21, 12, 0, 0), helsinki, Twilight::CIVIL);
        FL_CHECK_EQ(d.mStatus, SolarStatus::NORMAL);
        FL_CHECK(d.mTwilightStartUtc < d.mSunriseUtc);
        FL_CHECK(d.mSunsetUtc < d.mTwilightEndUtc);
    }

    // 5. Twilight::OFFICIAL + mRampDurationSec == 0 exact boundary consistency
    {
        DuskToDawnConfig cfg;
        cfg.mLocation = GeoLocation(37.3382f, -121.8863f);
        cfg.mTwilight = Twilight::OFFICIAL;
        cfg.mRampDurationSec = 0;
        DuskToDawn sched(cfg);
        const SolarDay d = sched.solarDay(makeUtc(2026, 12, 21, 20, 0, 0));

        // Exact sunrise instant -> DAY and gain 0.0
        FL_CHECK_EQ(sched.phase(d.mSunriseUtc), SolarPhase::DAY);
        FL_CHECK_EQ(sched.gain(d.mSunriseUtc), 0.0f);
        FL_CHECK_EQ(sched.phase(d.mSunriseUtc - 1), SolarPhase::NIGHT);
        FL_CHECK_EQ(sched.gain(d.mSunriseUtc - 1), 1.0f);

        // Exact sunset instant -> NIGHT and gain 1.0
        FL_CHECK_EQ(sched.phase(d.mSunsetUtc - 1), SolarPhase::DAY);
        FL_CHECK_EQ(sched.gain(d.mSunsetUtc - 1), 0.0f);
        FL_CHECK_EQ(sched.phase(d.mSunsetUtc), SolarPhase::NIGHT);
        FL_CHECK_EQ(sched.gain(d.mSunsetUtc), 1.0f);
    }

    // 6. Overlapping/inverted offsets remain continuous (no hard step snap) + COSINE curve
    {
        DuskToDawnConfig cfg;
        cfg.mLocation = GeoLocation(37.3382f, -121.8863f);
        cfg.mRampDurationSec = 3600;
        cfg.mCurve = RampCurve::COSINE;
        // Shift dawn +6h and dusk -6h on a 9.5h winter day -> windows overlap smoothly!
        cfg.mDawnOffsetSec = 6 * 3600;
        cfg.mDuskOffsetSec = -6 * 3600;
        DuskToDawn sched(cfg);
        const SolarDay d = sched.solarDay(makeUtc(2026, 12, 21, 20, 0, 0));

        float prev = sched.gain(d.mSunriseUtc);
        for (i64 t = d.mSunriseUtc + 60; t <= d.mSunsetUtc; t += 60) {
            const float cur = sched.gain(t);
            FL_CHECK(cur >= 0.0f);
            FL_CHECK(cur <= 1.0f);
            FL_CHECK(fl::abs(cur - prev) < 0.05f);
            prev = cur;
        }
    }

    // 7. Extreme i64 boundaries (INT64_MIN / INT64_MAX) never overflow
    {
        FL_CHECK_EQ(dayStartUtc(kInt64Min), kInt64Min);
        const UtcDateTime dt_min = utcEpochToDateTime(kInt64Min);
        FL_CHECK(dt_min.mHour < 24);
        FL_CHECK_EQ(localSolarDayIndex(kInt64Max, 180.0f), daysSinceEpoch(kInt64Max));
        FL_CHECK_EQ(localSolarDayIndex(kInt64Min, -180.0f), daysSinceEpoch(kInt64Min));
        FL_CHECK_EQ(solarDay(kInt64Max, GeoLocation(37.0f, -121.0f)).mStatus,
                    SolarStatus::INVALID);
        FL_CHECK(seedUtcEpoch(kInt64Max));
        FL_CHECK_EQ(utcEpoch(), kInt64Max);
        clearSeededUtcEpoch();
    }

    // 8. Dusk ramp extending past local solar midnight remains continuous across day rollover
    {
        DuskToDawnConfig cfg;
        cfg.mLocation = GeoLocation(37.3382f, -121.8863f);
        cfg.mRampDurationSec = 3600;
        cfg.mCurve = RampCurve::LINEAR;
        // Dec 21 San Jose sunset ~16:54 PST -> +7h offset puts dusk ramp at 23:54..00:54 PST
        // crossing local solar midnight (~00:07 PST = 08:07 UTC)!
        cfg.mDuskOffsetSec = 7 * 3600;
        DuskToDawn sched(cfg);
        const SolarDay d = sched.solarDay(makeUtc(2026, 12, 21, 20, 0, 0));
        const i64 ramp_mid = d.mSunsetUtc + cfg.mDuskOffsetSec + 1800; // after local midnight
        FL_CHECK_EQ(sched.phase(ramp_mid), SolarPhase::DUSK);
        FL_CHECK_CLOSE(sched.gain(ramp_mid), 0.5f, 0.02f);
    }

    // 9. Adjacent-day overlapping dusk/next-dawn transitions stay continuous (no step jump)
    {
        DuskToDawnConfig cfg;
        cfg.mLocation = GeoLocation(37.3382f, -121.8863f);
        cfg.mRampDurationSec = 3600;
        cfg.mCurve = RampCurve::LINEAR;
        const SolarDay d = solarDay(makeUtc(2026, 12, 21, 20, 0, 0), cfg.mLocation);
        const SolarDay next = solarDay(makeUtc(2026, 12, 22, 20, 0, 0), cfg.mLocation);
        cfg.mDawnOffsetSec = static_cast<i32>(d.mSunsetUtc + 5400 - next.mSunriseUtc);
        DuskToDawn sched(cfg);
        const float before = sched.gain(d.mSunsetUtc + 1799);
        const float at = sched.gain(d.mSunsetUtc + 1800);
        FL_CHECK(fl::abs(at - before) < 0.01f);
        FL_CHECK_CLOSE(at, 0.5f, 0.02f);
    }

    // 10. Upper solar UTC bound is enforced even when cache day index matches
    {
        DuskToDawnConfig cfg;
        cfg.mLocation = GeoLocation(0.0f, -122.0f);
        cfg.mDayGain = 0.0f;
        cfg.mNightGain = 0.0f;
        cfg.mFallbackGain = 1.0f;
        DuskToDawn sched(cfg);
        FL_CHECK_EQ(sched.gain(kMaxSolarUtcEpoch - 1), 0.0f);
        FL_CHECK_EQ(sched.gain(kMaxSolarUtcEpoch + 1), 1.0f);
        FL_CHECK_EQ(sched.solarDay(kMaxSolarUtcEpoch + 1).mStatus, SolarStatus::INVALID);
    }

    // 11. Polar-day cusp exit (lat 66.0 N, lon 0, 2026-06-30) reports SUNSET_ONLY
    //     without publishing a fake sunrise, while DuskToDawn honors the real sunset.
    {
        const GeoLocation arctic_edge(66.0f, 0.0f);
        const SolarDay cusp =
            solarDay(makeUtc(2026, 6, 30, 12, 0, 0), arctic_edge, Twilight::OFFICIAL);
        FL_CHECK_EQ(cusp.mStatus, SolarStatus::SUNSET_ONLY);
        FL_CHECK_EQ(cusp.mSunriseUtc, 0LL);
        FL_CHECK(cusp.mSunsetUtc > cusp.mSolarNoonUtc);

        DuskToDawnConfig cfg;
        cfg.mLocation = arctic_edge;
        cfg.mTwilight = Twilight::OFFICIAL;
        DuskToDawn sched(cfg);
        FL_CHECK_EQ(sched.phase(makeUtc(2026, 6, 30, 12, 0, 0)), SolarPhase::DAY);
        FL_CHECK_EQ(sched.gain(makeUtc(2026, 6, 30, 12, 0, 0)), 0.0f);
        FL_CHECK_EQ(sched.phase(cusp.mSunsetUtc + 60), SolarPhase::NIGHT);
        FL_CHECK_EQ(sched.gain(cusp.mSunsetUtc + 60), 1.0f);
    }

    // 12. Near-pole autumn equinox sunset (lat 89.9 N, lon 0, 2026-09-24)
    //     bisection converges within 0.05 deg of the official -0.833 deg horizon.
    {
        const GeoLocation near_pole(89.9f, 0.0f);
        const SolarDay d =
            solarDay(makeUtc(2026, 9, 24, 12, 0, 0), near_pole, Twilight::OFFICIAL);
        FL_CHECK(d.mStatus == SolarStatus::SUNSET_ONLY || d.mStatus == SolarStatus::NORMAL);
        FL_CHECK(d.mSunsetUtc > d.mSolarNoonUtc);
        const SolarPosition at_set = solarPosition(d.mSunsetUtc, near_pole);
        FL_CHECK_CLOSE(at_set.mElevationDeg, -0.833f, 0.05f);
    }
}
