#pragma once

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {

/// Supported UTC epoch range for solar ephemeris (+-10,000 years around 1970).
/// Keeps all integer day*86400 and J2000 offset arithmetic overflow-free.
constexpr i64 kMinSolarUtcEpoch = -315576000000LL;
constexpr i64 kMaxSolarUtcEpoch = 315576000000LL;

/// Geographic coordinates in decimal degrees.
struct GeoLocation {
    float mLatitude = 0.0f;   ///< Degrees north [-90, +90]
    float mLongitude = 0.0f;  ///< Degrees east [-180, +180]
    bool mSet = false;        ///< True when coordinates were explicitly assigned

    constexpr GeoLocation() FL_NO_EXCEPT = default;
    constexpr GeoLocation(float latitude, float longitude) FL_NO_EXCEPT
        : mLatitude(latitude), mLongitude(longitude), mSet(true) {}

    constexpr bool isValid() const FL_NO_EXCEPT {
        return mSet &&
               mLatitude >= -90.0f && mLatitude <= 90.0f &&
               mLongitude >= -180.0f && mLongitude <= 180.0f;
    }
};

/// Solar depression threshold for twilight boundaries.
enum class Twilight : u8 {
    OFFICIAL = 0,      ///< 90.833 deg zenith (geometric horizon + refraction + radius)
    CIVIL = 1,         ///< 96.0 deg zenith (-6 deg elevation)
    NAUTICAL = 2,      ///< 102.0 deg zenith (-12 deg elevation)
    ASTRONOMICAL = 3,  ///< 108.0 deg zenith (-18 deg elevation)
};

/// Result status for a computed solar day.
enum class SolarStatus : u8 {
    INVALID = 0,       ///< Invalid coordinates or timestamp
    NORMAL = 1,        ///< Sun both rises and sets on this solar day
    POLAR_DAY = 2,     ///< Midnight sun (sun stays above horizon all day)
    POLAR_NIGHT = 3,   ///< Polar night (sun stays below horizon all day)
    SUNSET_ONLY = 4,   ///< Polar-day exit cusp: sun starts above horizon and sets
    SUNRISE_ONLY = 5,  ///< Polar-day entry cusp: sun rises and stays above horizon
};

/// Instantaneous topocentric solar position.
struct SolarPosition {
    float mElevationDeg = 0.0f;  ///< Degrees above horizon [-90, +90]
    float mAzimuthDeg = 0.0f;    ///< Degrees clockwise from true north [0, 360)
};

/// Sunrise, sunset, solar noon, and twilight timestamps (UTC epoch seconds)
/// for the local solar day containing a given UTC timestamp.
/// Invariant for NORMAL days:
///   mTwilightStartUtc <= mSunriseUtc < mSolarNoonUtc < mSunsetUtc <= mTwilightEndUtc
struct SolarDay {
    i64 mSunriseUtc = 0;
    i64 mSunsetUtc = 0;
    i64 mSolarNoonUtc = 0;
    i64 mTwilightStartUtc = 0;  ///< Morning twilight start (dawn)
    i64 mTwilightEndUtc = 0;    ///< Evening twilight end (dusk)
    SolarStatus mStatus = SolarStatus::INVALID;
};

/// Compute the local solar day index for a UTC timestamp and longitude.
/// Shifts by approximate solar longitude offset (4 min/deg) so solar noon
/// always falls near the center of the local solar day regardless of UTC
/// midnight wraparound (e.g. evening in the Americas or morning in Asia).
i64 localSolarDayIndex(i64 utc_epoch, float longitude_deg) FL_NO_EXCEPT;

/// Compute instantaneous solar elevation and azimuth using NOAA solar equations.
SolarPosition solarPosition(i64 utc_epoch, GeoLocation loc) FL_NO_EXCEPT;

/// Compute sunrise, sunset, solar noon, and twilight boundaries for the local
/// solar day containing utc_epoch using NOAA solar equations.
SolarDay solarDay(i64 utc_epoch, GeoLocation loc,
                  Twilight tw = Twilight::CIVIL) FL_NO_EXCEPT;

}  // namespace fl
