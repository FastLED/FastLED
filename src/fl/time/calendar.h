#pragma once

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {

/// Minimum valid Unix UTC epoch (2023-11-14 22:13:20 UTC).
/// Matches fl::net::Link's SNTP validity threshold so unsynced RTCs (1970)
/// are cleanly distinguished from synchronized wall clocks.
constexpr i64 kMinValidUtcEpoch = 1700000000LL;

/// Seconds in one UTC calendar day.
constexpr i64 kSecondsPerDay = 86400LL;

/// Minimum and maximum i64 values without depending on <climits>.
constexpr i64 kInt64Max = 9223372036854775807LL;
constexpr i64 kInt64Min = (-kInt64Max - 1LL);

/// Broken-down UTC calendar date and time.
struct UtcDateTime {
    i32 mYear = 1970;
    u8 mMonth = 1;   ///< 1..12
    u8 mDay = 1;     ///< 1..31
    u8 mHour = 0;    ///< 0..23
    u8 mMinute = 0;  ///< 0..59
    u8 mSecond = 0;  ///< 0..59
};

/// Floor-divide a UTC Unix timestamp by 86400 to get days since 1970-01-01.
/// Overflow-free across the entire i64 range including INT64_MIN.
constexpr i64 daysSinceEpoch(i64 utc_epoch) FL_NO_EXCEPT {
    return utc_epoch >= 0
               ? (utc_epoch / kSecondsPerDay)
               : (((utc_epoch + 1) / kSecondsPerDay) - 1);
}

/// Seconds elapsed since UTC midnight [0, 86399] without signed overflow.
constexpr i64 secondsOfUtcDay(i64 utc_epoch) FL_NO_EXCEPT {
    return utc_epoch >= 0
               ? (utc_epoch % kSecondsPerDay)
               : (((utc_epoch % kSecondsPerDay) + kSecondsPerDay) %
                  kSecondsPerDay);
}

/// UTC midnight (00:00:00) timestamp for the UTC day containing utc_epoch.
/// Saturates to INT64_MIN instead of overflowing on extreme negative inputs.
constexpr i64 dayStartUtc(i64 utc_epoch) FL_NO_EXCEPT {
    return (utc_epoch < kInt64Min + secondsOfUtcDay(utc_epoch))
               ? kInt64Min
               : (utc_epoch - secondsOfUtcDay(utc_epoch));
}

/// Convert Unix UTC epoch seconds to broken-down UTC date/time using
/// Howard Hinnant's civil-from-days algorithm (64-bit safe, no libc gmtime).
inline UtcDateTime utcEpochToDateTime(i64 utc_epoch) FL_NO_EXCEPT {
    const i64 z_days = daysSinceEpoch(utc_epoch);
    const i64 sec_of_day = secondsOfUtcDay(utc_epoch);

    const i64 z = z_days + 719468LL;
    const i64 era = (z >= 0 ? z : z - 146096LL) / 146097LL;
    const u32 doe = static_cast<u32>(z - era * 146097LL);
    const u32 yoe =
        (doe - doe / 1460u + doe / 36524u - doe / 146096u) / 365u;
    i64 y = static_cast<i64>(yoe) + era * 400LL;
    const u32 doy = doe - (365u * yoe + yoe / 4u - yoe / 100u);
    const u32 mp = (5u * doy + 2u) / 153u;
    const u32 d = doy - (153u * mp + 2u) / 5u + 1u;
    const u32 m = mp < 10u ? mp + 3u : mp - 9u;
    if (m <= 2u) {
        y += 1;
    }

    UtcDateTime out;
    out.mYear = static_cast<i32>(y);
    out.mMonth = static_cast<u8>(m);
    out.mDay = static_cast<u8>(d);
    out.mHour = static_cast<u8>(sec_of_day / 3600LL);
    out.mMinute = static_cast<u8>((sec_of_day % 3600LL) / 60LL);
    out.mSecond = static_cast<u8>(sec_of_day % 60LL);
    return out;
}

/// Convert broken-down UTC date/time to Unix UTC epoch seconds using
/// Howard Hinnant's days-from-civil algorithm (64-bit safe, post-2038 safe).
inline i64 dateTimeToUtcEpoch(const UtcDateTime& dt) FL_NO_EXCEPT {
    i64 y = static_cast<i64>(dt.mYear);
    const u32 m = static_cast<u32>(dt.mMonth);
    const u32 d = static_cast<u32>(dt.mDay);
    if (m <= 2u) {
        y -= 1;
    }
    const i64 era = (y >= 0 ? y : y - 399LL) / 400LL;
    const u32 yoe = static_cast<u32>(y - era * 400LL);
    const u32 doy =
        (153u * (m > 2u ? m - 3u : m + 9u) + 2u) / 5u + d - 1u;
    const u32 doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    const i64 days = era * 146097LL + static_cast<i64>(doe) - 719468LL;

    return days * kSecondsPerDay +
           static_cast<i64>(dt.mHour) * 3600LL +
           static_cast<i64>(dt.mMinute) * 60LL +
           static_cast<i64>(dt.mSecond);
}

}  // namespace fl
