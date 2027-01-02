#pragma once

#include "fl/stl/noexcept.h"

namespace fl { namespace net { namespace http { namespace detail {

/// Gregorian UTC fields, with an absolute year (not tm_year). No time_t
/// conversion: comparisons remain valid beyond 2038 and ASN.1 UTCTime's 2050
/// transition. Leap seconds are rejected rather than normalized silently.
struct CertificateTime {
    int year, month, day, hour, minute, second;
};

bool certificate_time_valid(const CertificateTime& value) FL_NO_EXCEPT;

/// Lexicographic UTC comparison. Callers validate fields first.
int certificate_time_compare(const CertificateTime& a, const CertificateTime& b) FL_NO_EXCEPT;

/// Both validity endpoints are inclusive. Invalid fields or a reversed
/// interval fail closed, including when the invalid value is the clock.
bool certificate_dates_valid(const CertificateTime& from, const CertificateTime& to,
                                    const CertificateTime& now) FL_NO_EXCEPT;

} } } } // namespace fl::net::http::detail
