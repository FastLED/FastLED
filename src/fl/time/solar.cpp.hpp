#include "fl/time/solar.h"
#include "fl/math/math.h"
#include "fl/time/calendar.h"

namespace fl {
namespace time_detail {

// J2000.0 epoch (2000-01-01 12:00:00 UTC) as Unix epoch seconds.
constexpr i64 kJ2000UtcEpoch = 946728000LL;
constexpr double kOfficialZenithDeg = 90.833;

constexpr double degToRad(double deg) FL_NO_EXCEPT {
    return deg * (FL_PI / 180.0);
}

constexpr double radToDeg(double rad) FL_NO_EXCEPT {
    return rad * (180.0 / FL_PI);
}

inline double normalizeDeg360(double deg) FL_NO_EXCEPT {
    double r = fl::fmod(deg, 360.0);
    if (r < 0.0) {
        r += 360.0;
    }
    if (r >= 360.0) {
        r = 0.0;
    }
    return r;
}

inline double clampDouble(double v, double lo, double hi) FL_NO_EXCEPT {
    if (v < lo) {
        return lo;
    }
    if (v > hi) {
        return hi;
    }
    return v;
}

inline double twilightZenithDeg(Twilight tw) FL_NO_EXCEPT {
    switch (tw) {
        case Twilight::OFFICIAL:
            return kOfficialZenithDeg;
        case Twilight::CIVIL:
            return 96.0;
        case Twilight::NAUTICAL:
            return 102.0;
        case Twilight::ASTRONOMICAL:
            return 108.0;
    }
    return 96.0;
}

struct SolarEphemeris {
    double mDeclRad = 0.0;
    double mEqTimeMin = 0.0;
};

// Standard NOAA Solar Calculation Spreadsheet equations.
// Takes base_utc (integer seconds) + rel_sec (small offset) and subtracts
// kJ2000UtcEpoch in 64-bit integer math BEFORE converting to double so even
// 32-bit-double AVR targets retain sub-minute solar accuracy.
// All trig arguments are reduced modulo 360 deg into [0, 2*pi) so low-memory
// targets using FastLED's software sin/cos range reduction stay exact.
SolarEphemeris computeEphemeris(i64 base_utc, double rel_sec) FL_NO_EXCEPT {
    const i64 sec_since_j2000 = base_utc - kJ2000UtcEpoch;
    const double days_since_j2000 =
        (static_cast<double>(sec_since_j2000) + rel_sec) / 86400.0;
    const double t = days_since_j2000 / 36525.0;

    const double l0 =
        normalizeDeg360(280.46646 + t * (36000.76983 + t * 0.0003032));
    const double mean_anom =
        normalizeDeg360(357.52911 + t * (35999.05029 - 0.0001537 * t));
    const double e =
        0.016708634 - t * (0.000042037 + 0.0000001267 * t);

    const double anom_rad = degToRad(mean_anom);
    const double anom2_rad = degToRad(normalizeDeg360(2.0 * mean_anom));
    const double anom3_rad = degToRad(normalizeDeg360(3.0 * mean_anom));
    const double c =
        fl::sin(anom_rad) * (1.914602 - t * (0.004817 + 0.000014 * t)) +
        fl::sin(anom2_rad) * (0.019993 - 0.000101 * t) +
        fl::sin(anom3_rad) * 0.000289;

    const double true_long = l0 + c;
    const double omega = normalizeDeg360(125.04 - 1934.136 * t);
    const double omega_rad = degToRad(omega);
    const double app_long =
        normalizeDeg360(true_long - 0.00569 - 0.00478 * fl::sin(omega_rad));

    const double eps0 =
        23.0 +
        (26.0 +
         (21.448 -
          t * (46.8150 + t * (0.00059 - t * 0.001813))) /
             60.0) /
            60.0;
    const double eps = eps0 + 0.00256 * fl::cos(omega_rad);
    const double eps_rad = degToRad(eps);

    const double sin_decl = clampDouble(
        fl::sin(eps_rad) * fl::sin(degToRad(app_long)), -1.0, 1.0);
    const double decl_rad = fl::asin(sin_decl);

    const double tan_half_eps = fl::tan(eps_rad * 0.5);
    const double y = tan_half_eps * tan_half_eps;
    const double l0_2_rad = degToRad(normalizeDeg360(2.0 * l0));
    const double l0_4_rad = degToRad(normalizeDeg360(4.0 * l0));

    const double eq_rad =
        y * fl::sin(l0_2_rad) -
        2.0 * e * fl::sin(anom_rad) +
        4.0 * e * y * fl::sin(anom_rad) * fl::cos(l0_2_rad) -
        0.5 * y * y * fl::sin(l0_4_rad) -
        1.25 * e * e * fl::sin(anom2_rad);

    SolarEphemeris out;
    out.mDeclRad = decl_rad;
    out.mEqTimeMin = 4.0 * radToDeg(eq_rad);
    return out;
}

// Compute cos(hour_angle) for a given latitude, declination, and zenith angle.
// Returns < -1.0 for polar day (never sets), > +1.0 for polar night (never rises).
double computeCosHourAngle(double lat_rad, double decl_rad,
                           double zenith_deg) FL_NO_EXCEPT {
    const double cos_lat = fl::cos(lat_rad);
    const double cos_decl = fl::cos(decl_rad);
    const double denom = cos_lat * cos_decl;
    if (denom <= 1e-12 && denom >= -1e-12) {
        // Exact geographic pole: elevation equals +/- declination.
        const double elev_deg =
            radToDeg(lat_rad >= 0.0 ? decl_rad : -decl_rad);
        return elev_deg >= (90.0 - zenith_deg) ? -2.0 : 2.0;
    }
    return (fl::cos(degToRad(zenith_deg)) -
            fl::sin(lat_rad) * fl::sin(decl_rad)) /
           denom;
}

inline i64 roundToI64(double v) FL_NO_EXCEPT {
    return static_cast<i64>(v >= 0.0 ? (v + 0.5) : (v - 0.5));
}

}  // namespace time_detail

i64 localSolarDayIndex(i64 utc_epoch, float longitude_deg) FL_NO_EXCEPT {
    if (!(longitude_deg >= -180.0f && longitude_deg <= 180.0f)) {
        return daysSinceEpoch(utc_epoch);
    }
    const i64 lon_offset_sec =
        time_detail::roundToI64(static_cast<double>(longitude_deg) * 240.0);
    if (lon_offset_sec > 0 && utc_epoch > kInt64Max - lon_offset_sec) {
        return daysSinceEpoch(kInt64Max);
    }
    if (lon_offset_sec < 0 && utc_epoch < kInt64Min - lon_offset_sec) {
        return daysSinceEpoch(kInt64Min);
    }
    return daysSinceEpoch(utc_epoch + lon_offset_sec);
}

SolarPosition solarPosition(i64 utc_epoch, GeoLocation loc) FL_NO_EXCEPT {
    SolarPosition pos;
    if (!loc.isValid() ||
        utc_epoch < kMinSolarUtcEpoch ||
        utc_epoch > kMaxSolarUtcEpoch) {
        return pos;
    }

    const time_detail::SolarEphemeris eph =
        time_detail::computeEphemeris(utc_epoch, 0.0);
    const double sec_of_day =
        static_cast<double>(secondsOfUtcDay(utc_epoch));
    double tst_min =
        fl::fmod(sec_of_day / 60.0 + eph.mEqTimeMin +
                     4.0 * static_cast<double>(loc.mLongitude),
                 1440.0);
    if (tst_min < 0.0) {
        tst_min += 1440.0;
    }
    const double ha_deg = tst_min * 0.25 - 180.0;
    const double ha_rad = time_detail::degToRad(ha_deg);
    const double lat_rad =
        time_detail::degToRad(static_cast<double>(loc.mLatitude));

    const double cos_zen = time_detail::clampDouble(
        fl::sin(lat_rad) * fl::sin(eph.mDeclRad) +
            fl::cos(lat_rad) * fl::cos(eph.mDeclRad) * fl::cos(ha_rad),
        -1.0, 1.0);
    const double zen_rad = fl::acos(cos_zen);
    const double zen_deg = time_detail::radToDeg(zen_rad);

    pos.mElevationDeg = static_cast<float>(90.0 - zen_deg);

    const double sin_zen = fl::sin(zen_rad);
    const double az_denom = fl::cos(lat_rad) * sin_zen;
    if (az_denom > 1e-12 || az_denom < -1e-12) {
        const double cos_az = time_detail::clampDouble(
            (fl::sin(lat_rad) * cos_zen - fl::sin(eph.mDeclRad)) / az_denom,
            -1.0, 1.0);
        const double az_base = time_detail::radToDeg(fl::acos(cos_az));
        const double az_deg =
            ha_deg > 0.0 ? time_detail::normalizeDeg360(az_base + 180.0)
                         : time_detail::normalizeDeg360(540.0 - az_base);
        pos.mAzimuthDeg = static_cast<float>(az_deg);
    } else {
        pos.mAzimuthDeg = 0.0f;
    }

    return pos;
}

SolarDay solarDay(i64 utc_epoch, GeoLocation loc, Twilight tw) FL_NO_EXCEPT {
    SolarDay out;
    if (!loc.isValid() ||
        utc_epoch < kMinSolarUtcEpoch ||
        utc_epoch > kMaxSolarUtcEpoch) {
        out.mStatus = SolarStatus::INVALID;
        return out;
    }

    const double lat_rad =
        time_detail::degToRad(static_cast<double>(loc.mLatitude));
    const double lon_deg = static_cast<double>(loc.mLongitude);

    // Anchor all offsets relative to day_start_utc so double values stay small
    // (~[-43200, +129600]) and preserve sub-second resolution even on 32-bit
    // double AVR targets.
    const i64 day_idx = localSolarDayIndex(utc_epoch, loc.mLongitude);
    const i64 day_start_utc = day_idx * kSecondsPerDay;
    const double lon_offset_sec = lon_deg * 240.0;
    const double approx_noon_rel = 43200.0 - lon_offset_sec;

    // Refine solar noon once using the Equation of Time at approximate noon.
    const time_detail::SolarEphemeris noon_eph0 =
        time_detail::computeEphemeris(day_start_utc, approx_noon_rel);
    const double noon_rel0 = approx_noon_rel - noon_eph0.mEqTimeMin * 60.0;
    const time_detail::SolarEphemeris noon_eph =
        time_detail::computeEphemeris(day_start_utc, noon_rel0);
    const double refined_noon_rel = approx_noon_rel - noon_eph.mEqTimeMin * 60.0;
    out.mSolarNoonUtc =
        day_start_utc + time_detail::roundToI64(refined_noon_rel);

    const double cos_ha_off = time_detail::computeCosHourAngle(
        lat_rad, noon_eph.mDeclRad, time_detail::kOfficialZenithDeg);

    // Do not early-return on noon-only declination: on polar-cusp days,
    // declination drift between midnight and noon can create a genuine sunrise
    // or sunset even when noon's cos_ha is slightly outside [-1, +1].
    const double ha_off_sec0 =
        cos_ha_off < -1.0
            ? 43200.0
            : (cos_ha_off > 1.0
                   ? 0.0
                   : time_detail::radToDeg(fl::acos(cos_ha_off)) * 240.0);

    // Mean local solar day bounds (continuous across localSolarDayIndex flips).
    const double day_begin_rel = -lon_offset_sec;
    const double day_end_rel = 86400.0 - lon_offset_sec;

    struct RefinedEvent {
        i64 mUtc = 0;
        bool mFound = false;
        bool mPolarDay = false;
    };

    // One-pass refinement at the actual sunrise/sunset epochs eliminates
    // solstice/equinox declination drift (< 30s accuracy vs NOAA).
    auto refineEvent = [&](double guess_rel, double zenith_deg, bool is_sunset,
                           double fallback_rel) -> RefinedEvent {
        RefinedEvent res;
        const time_detail::SolarEphemeris e =
            time_detail::computeEphemeris(day_start_utc, guess_rel);
        const double ch =
            time_detail::computeCosHourAngle(lat_rad, e.mDeclRad, zenith_deg);
        if (ch < -1.0) {
            res.mUtc = day_start_utc +
                       time_detail::roundToI64(is_sunset ? day_end_rel
                                                         : day_begin_rel);
            res.mFound = false;
            res.mPolarDay = true;
            return res;
        }
        if (ch > 1.0) {
            res.mUtc = day_start_utc + time_detail::roundToI64(fallback_rel);
            res.mFound = false;
            res.mPolarDay = false;
            return res;
        }
        const double ha_sec = time_detail::radToDeg(fl::acos(ch)) * 240.0;
        const double event_noon_rel = approx_noon_rel - e.mEqTimeMin * 60.0;
        res.mUtc = day_start_utc +
                   time_detail::roundToI64(event_noon_rel +
                                           (is_sunset ? ha_sec : -ha_sec));
        res.mFound = true;
        return res;
    };

    const RefinedEvent rise = refineEvent(refined_noon_rel - ha_off_sec0,
                                          time_detail::kOfficialZenithDeg,
                                          false, refined_noon_rel);
    const RefinedEvent set = refineEvent(refined_noon_rel + ha_off_sec0,
                                         time_detail::kOfficialZenithDeg,
                                         true, refined_noon_rel);

    const bool have_rise = rise.mFound && rise.mUtc < out.mSolarNoonUtc;
    const bool have_set = set.mFound && out.mSolarNoonUtc < set.mUtc;

    if (!have_rise && !have_set) {
        out.mStatus = (rise.mPolarDay && set.mPolarDay)
                          ? SolarStatus::POLAR_DAY
                          : SolarStatus::POLAR_NIGHT;
        return out;
    }

    if (have_rise && have_set) {
        out.mStatus = SolarStatus::NORMAL;
        out.mSunriseUtc = rise.mUtc;
        out.mSunsetUtc = set.mUtc;
    } else if (!have_rise && rise.mPolarDay && have_set) {
        // Exiting midnight sun: already above horizon at local solar midnight,
        // genuine sunset occurs before end of day. Do not publish a fake sunrise.
        out.mStatus = SolarStatus::SUNSET_ONLY;
        out.mSunsetUtc = set.mUtc;
    } else if (have_rise && !have_set && set.mPolarDay) {
        // Entering midnight sun: genuine sunrise occurs, sun remains above
        // horizon through local solar midnight. Do not publish a fake sunset.
        out.mStatus = SolarStatus::SUNRISE_ONLY;
        out.mSunriseUtc = rise.mUtc;
    } else {
        out.mStatus = SolarStatus::POLAR_NIGHT;
        return out;
    }

    const double tw_zenith = time_detail::twilightZenithDeg(tw);
    if (tw == Twilight::OFFICIAL) {
        out.mTwilightStartUtc = have_rise ? out.mSunriseUtc : 0;
        out.mTwilightEndUtc = have_set ? out.mSunsetUtc : 0;
    } else {
        const double cos_ha_tw =
            time_detail::computeCosHourAngle(lat_rad, noon_eph.mDeclRad, tw_zenith);
        if (cos_ha_tw < -1.0) {
            // High-latitude "white night": anchor to mean local solar day bounds
            // so transitions across localSolarDayIndex boundaries stay continuous.
            if (have_rise) {
                out.mTwilightStartUtc =
                    day_start_utc + time_detail::roundToI64(day_begin_rel);
            }
            if (have_set) {
                out.mTwilightEndUtc =
                    day_start_utc + time_detail::roundToI64(day_end_rel);
            }
        } else {
            const double ha_tw_sec0 =
                time_detail::radToDeg(
                    fl::acos(time_detail::clampDouble(cos_ha_tw, -1.0, 1.0))) *
                240.0;
            if (have_rise) {
                const RefinedEvent tw_start = refineEvent(
                    refined_noon_rel - ha_tw_sec0, tw_zenith, false,
                    static_cast<double>(out.mSunriseUtc - day_start_utc));
                out.mTwilightStartUtc = tw_start.mUtc;
            }
            if (have_set) {
                const RefinedEvent tw_end = refineEvent(
                    refined_noon_rel + ha_tw_sec0, tw_zenith, true,
                    static_cast<double>(out.mSunsetUtc - day_start_utc));
                out.mTwilightEndUtc = tw_end.mUtc;
            }
        }
        if (have_rise && out.mTwilightStartUtc > out.mSunriseUtc) {
            out.mTwilightStartUtc = out.mSunriseUtc;
        }
        if (have_set && out.mTwilightEndUtc < out.mSunsetUtc) {
            out.mTwilightEndUtc = out.mSunsetUtc;
        }
    }

    return out;
}

}  // namespace fl
