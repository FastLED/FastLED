#pragma once

#include "fl/stl/noexcept.h"

namespace fl { namespace net { namespace http { namespace detail {

/// Gregorian UTC fields, with an absolute year (not tm_year). No time_t
/// conversion: comparisons remain valid beyond 2038 and ASN.1 UTCTime's 2050
/// transition. Leap seconds are rejected rather than normalized silently.
struct CertificateTime {
    int year, month, day, hour, minute, second;
};

inline bool certificate_time_valid(const CertificateTime& value) FL_NO_EXCEPT {
    if (value.year < 1 || value.year > 9999 || value.month < 1 || value.month > 12 ||
        value.day < 1 || value.hour < 0 || value.hour > 23 ||
        value.minute < 0 || value.minute > 59 || value.second < 0 || value.second > 59)
        return false;
    const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = value.year % 4 == 0 && (value.year % 100 != 0 || value.year % 400 == 0);
    const int max_day = days[value.month - 1] + (value.month == 2 && leap ? 1 : 0);
    return value.day <= max_day;
}

/// Lexicographic UTC comparison. Callers validate fields first.
inline int certificate_time_compare(const CertificateTime& a, const CertificateTime& b) FL_NO_EXCEPT {
    if (a.year != b.year) return a.year < b.year ? -1 : 1;
    if (a.month != b.month) return a.month < b.month ? -1 : 1;
    if (a.day != b.day) return a.day < b.day ? -1 : 1;
    if (a.hour != b.hour) return a.hour < b.hour ? -1 : 1;
    if (a.minute != b.minute) return a.minute < b.minute ? -1 : 1;
    if (a.second != b.second) return a.second < b.second ? -1 : 1;
    return 0;
}

/// Both validity endpoints are inclusive. Invalid fields or a reversed
/// interval fail closed, including when the invalid value is the clock.
inline bool certificate_dates_valid(const CertificateTime& from, const CertificateTime& to,
                                    const CertificateTime& now) FL_NO_EXCEPT {
    return certificate_time_valid(from) && certificate_time_valid(to) && certificate_time_valid(now) &&
        certificate_time_compare(from, to) <= 0 && certificate_time_compare(from, now) <= 0 &&
        certificate_time_compare(now, to) <= 0;
}

} } } } // namespace fl::net::http::detail
