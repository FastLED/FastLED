#include "fl/net/world_clock/protocol.h"
#include "fl/stl/cstring.h"
#include "fl/time/calendar.h"

namespace fl {
namespace net {
namespace world_clock {

namespace {

inline bool isSpace(char c) FL_NO_EXCEPT {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline bool isDigit(char c) FL_NO_EXCEPT {
    return c >= '0' && c <= '9';
}

inline bool isJsonValueTerminator(char c) FL_NO_EXCEPT {
    return isSpace(c) || c == ',' || c == '}' || c == ']' || c == '"';
}

inline bool isSafeAsciiText(char c) FL_NO_EXCEPT {
    const u8 uc = static_cast<u8>(c);
    return uc >= 0x20u && uc < 0x7Fu;
}

inline bool isHexDigit(char c) FL_NO_EXCEPT {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
           (c >= 'A' && c <= 'F');
}

constexpr int kMaxJsonDepth = 16;

void skipWs(const char*& p, const char* end) FL_NO_EXCEPT {
    while (p < end && isSpace(*p)) {
        ++p;
    }
}

bool consumeJsonString(const char*& p, const char* end) FL_NO_EXCEPT {
    if (p >= end || *p != '"') {
        return false;
    }
    ++p;
    while (p < end) {
        const u8 uc = static_cast<u8>(*p++);
        if (uc == '"') {
            return true;
        }
        if (uc < 0x20u) {
            return false;  // Unescaped control character invalid in RFC 8259
        }
        if (uc == '\\') {
            if (p >= end) {
                return false;
            }
            const char esc = *p++;
            if (esc == '"' || esc == '\\' || esc == '/' || esc == 'b' ||
                esc == 'f' || esc == 'n' || esc == 'r' || esc == 't') {
                continue;
            }
            if (esc == 'u') {
                if (static_cast<size_t>(end - p) < 4u) {
                    return false;
                }
                for (int i = 0; i < 4; ++i) {
                    if (!isHexDigit(*p++)) {
                        return false;
                    }
                }
                continue;
            }
            return false;
        }
    }
    return false;
}

bool consumeJsonNumber(const char*& p, const char* end) FL_NO_EXCEPT {
    if (p < end && *p == '-') {
        ++p;
    }
    if (p >= end) {
        return false;
    }
    if (*p == '0') {
        ++p;
    } else if (*p >= '1' && *p <= '9') {
        ++p;
        while (p < end && isDigit(*p)) {
            ++p;
        }
    } else {
        return false;
    }
    if (p < end && *p == '.') {
        ++p;
        if (p >= end || !isDigit(*p)) {
            return false;
        }
        while (p < end && isDigit(*p)) {
            ++p;
        }
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        if (p < end && (*p == '+' || *p == '-')) {
            ++p;
        }
        if (p >= end || !isDigit(*p)) {
            return false;
        }
        while (p < end && isDigit(*p)) {
            ++p;
        }
    }
    return true;
}

bool consumeJsonValue(const char*& p, const char* end, int depth) FL_NO_EXCEPT;

bool consumeJsonObject(const char*& p, const char* end,
                       int depth) FL_NO_EXCEPT {
    if (depth > kMaxJsonDepth || p >= end || *p != '{') {
        return false;
    }
    ++p;
    skipWs(p, end);
    if (p < end && *p == '}') {
        ++p;
        return true;
    }
    while (p < end) {
        if (!consumeJsonString(p, end)) {
            return false;
        }
        skipWs(p, end);
        if (p >= end || *p != ':') {
            return false;
        }
        ++p;
        if (!consumeJsonValue(p, end, depth + 1)) {
            return false;
        }
        skipWs(p, end);
        if (p >= end) {
            return false;
        }
        if (*p == '}') {
            ++p;
            return true;
        }
        if (*p != ',') {
            return false;
        }
        ++p;
        skipWs(p, end);
    }
    return false;
}

bool consumeJsonArray(const char*& p, const char* end,
                      int depth) FL_NO_EXCEPT {
    if (depth > kMaxJsonDepth || p >= end || *p != '[') {
        return false;
    }
    ++p;
    skipWs(p, end);
    if (p < end && *p == ']') {
        ++p;
        return true;
    }
    while (p < end) {
        if (!consumeJsonValue(p, end, depth + 1)) {
            return false;
        }
        skipWs(p, end);
        if (p >= end) {
            return false;
        }
        if (*p == ']') {
            ++p;
            return true;
        }
        if (*p != ',') {
            return false;
        }
        ++p;
        skipWs(p, end);
    }
    return false;
}

bool consumeJsonValue(const char*& p, const char* end, int depth) FL_NO_EXCEPT {
    if (depth > kMaxJsonDepth) {
        return false;
    }
    skipWs(p, end);
    if (p >= end) {
        return false;
    }
    const char c = *p;
    if (c == '"') {
        return consumeJsonString(p, end);
    }
    if (c == '{') {
        return consumeJsonObject(p, end, depth);
    }
    if (c == '[') {
        return consumeJsonArray(p, end, depth);
    }
    if (c == '-' || isDigit(c)) {
        return consumeJsonNumber(p, end);
    }
    const size_t rem = static_cast<size_t>(end - p);
    if (rem >= 4u && fl::memcmp(p, "true", 4) == 0) {
        p += 4;
        return true;
    }
    if (rem >= 5u && fl::memcmp(p, "false", 5) == 0) {
        p += 5;
        return true;
    }
    if (rem >= 4u && fl::memcmp(p, "null", 4) == 0) {
        p += 4;
        return true;
    }
    return false;
}

// Strict allocation-free RFC 8259 validator for a complete outer JSON object
// `{...}`: rejects missing/trailing commas, mismatched containers, malformed
// numbers/strings/literals, truncated payloads, and non-JSON HTML error pages.
bool hasCompleteOuterJsonObject(const char* body, size_t len) FL_NO_EXCEPT {
    if (!body || len < 2) {
        return false;
    }
    const char* p = body;
    const char* const end = body + len;
    skipWs(p, end);
    if (!consumeJsonObject(p, end, 0)) {
        return false;
    }
    skipWs(p, end);
    return p == end;
}

// Parse RFC 8259 decimal float (including optional e/E exponent) without libc locale.
// When `require_full_span` is true (quoted string values), only trailing whitespace
// may remain before `end`.
bool parseDecimalDouble(const char* p, const char* end, double& out,
                        bool require_full_span = false) FL_NO_EXCEPT {
    while (p < end && isSpace(*p)) {
        ++p;
    }
    if (p >= end) {
        return false;
    }
    bool neg = false;
    if (*p == '-') {
        neg = true;
        ++p;
    } else if (*p == '+') {
        ++p;
    }
    double int_part = 0.0;
    bool any_digit = false;
    while (p < end && isDigit(*p)) {
        any_digit = true;
        int_part = int_part * 10.0 + static_cast<double>(*p - '0');
        if (int_part > 1e9) {
            return false;
        }
        ++p;
    }
    double frac_part = 0.0;
    double frac_scale = 0.1;
    if (p < end && *p == '.') {
        ++p;
        while (p < end && isDigit(*p)) {
            any_digit = true;
            if (frac_scale >= 1e-12) {
                frac_part += static_cast<double>(*p - '0') * frac_scale;
                frac_scale *= 0.1;
            }
            ++p;
        }
    }
    if (!any_digit) {
        return false;
    }
    double val = int_part + frac_part;
    if (p < end && (*p == 'e' || *p == 'E')) {
        ++p;
        bool exp_neg = false;
        if (p < end && (*p == '-' || *p == '+')) {
            exp_neg = (*p == '-');
            ++p;
        }
        if (p >= end || !isDigit(*p)) {
            return false;
        }
        i32 exp_val = 0;
        while (p < end && isDigit(*p)) {
            if (exp_val < 100) {
                exp_val = exp_val * 10 + static_cast<i32>(*p - '0');
            }
            ++p;
        }
        if (exp_val > 30) {
            return false;
        }
        double mult = 1.0;
        for (i32 i = 0; i < exp_val; ++i) {
            mult *= 10.0;
        }
        val = exp_neg ? (val / mult) : (val * mult);
    }
    if (require_full_span) {
        while (p < end && isSpace(*p)) {
            ++p;
        }
        if (p != end) {
            return false;
        }
    } else if (p < end && !isJsonValueTerminator(*p)) {
        return false;
    }
    out = neg ? -val : val;
    return true;
}

bool parseSignedInt32(const char* p, const char* end, i32& out,
                      bool require_full_span = false) FL_NO_EXCEPT {
    while (p < end && isSpace(*p)) {
        ++p;
    }
    if (p >= end) {
        return false;
    }
    bool neg = false;
    if (*p == '-') {
        neg = true;
        ++p;
    } else if (*p == '+') {
        ++p;
    }
    if (p >= end || !isDigit(*p)) {
        return false;
    }
    i64 acc = 0;
    while (p < end && isDigit(*p)) {
        acc = acc * 10 + static_cast<i64>(*p - '0');
        if (acc > 2147483648LL) {
            return false;
        }
        ++p;
    }
    if (require_full_span) {
        while (p < end && isSpace(*p)) {
            ++p;
        }
        if (p != end) {
            return false;
        }
    } else if (p < end && !isJsonValueTerminator(*p)) {
        return false;
    }
    const i64 signed_val = neg ? -acc : acc;
    if (signed_val < -2147483648LL || signed_val > 2147483647LL) {
        return false;
    }
    out = static_cast<i32>(signed_val);
    return true;
}

// Find a top-level (depth == 1) JSON member value inside an object span [body, body+len).
// Ignores keys nested inside child objects/arrays or inside string literals.
bool findTopLevelJsonValue(const char* body, size_t len, const char* key,
                           const char*& val_start,
                           const char*& val_end) FL_NO_EXCEPT {
    if (!body || !key || len < 2) {
        return false;
    }
    const size_t key_len = fl::strlen(key);
    const char* const end = body + len;
    const char* p = body;
    int depth = 0;

    while (p < end) {
        const char c = *p;
        if (c == '{' || c == '[') {
            ++depth;
            ++p;
            continue;
        }
        if (c == '}' || c == ']') {
            --depth;
            if (depth <= 0) {
                return false;
            }
            ++p;
            continue;
        }
        if (c != '"') {
            ++p;
            continue;
        }
        const char* str_start = p + 1;
        ++p;
        bool escaped = false;
        while (p < end) {
            if (escaped) {
                escaped = false;
            } else if (*p == '\\') {
                escaped = true;
            } else if (*p == '"') {
                break;
            }
            ++p;
        }
        if (p >= end) {
            return false;
        }
        const size_t str_len = static_cast<size_t>(p - str_start);
        ++p;  // past closing quote

        if (depth != 1) {
            continue;
        }
        const char* after_ws = p;
        while (after_ws < end && isSpace(*after_ws)) {
            ++after_ws;
        }
        if (after_ws < end && *after_ws == ':') {
            p = after_ws + 1;
            while (p < end && isSpace(*p)) {
                ++p;
            }
            if (str_len == key_len && fl::memcmp(str_start, key, key_len) == 0) {
                val_start = p;
                val_end = end;
                return true;
            }
        }
    }
    return false;
}

// Find a top-level nested JSON object `{...}` by key and return its exact span.
bool findTopLevelJsonObject(const char* body, size_t len, const char* key,
                            const char*& obj_start,
                            size_t& obj_len) FL_NO_EXCEPT {
    const char* vs = nullptr;
    const char* ve = nullptr;
    if (!findTopLevelJsonValue(body, len, key, vs, ve) || vs >= ve ||
        *vs != '{') {
        return false;
    }
    const char* p = vs;
    int depth = 0;
    bool in_str = false;
    bool escaped = false;
    while (p < ve) {
        const char c = *p++;
        if (in_str) {
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                in_str = false;
            }
            continue;
        }
        if (c == '"') {
            in_str = true;
        } else if (c == '{' || c == '[') {
            ++depth;
        } else if (c == '}' || c == ']') {
            --depth;
            if (depth == 0) {
                if (c != '}') {
                    return false;
                }
                obj_start = vs;
                obj_len = static_cast<size_t>(p - vs);
                return true;
            }
        }
    }
    return false;
}

// Extract a numeric value that may be either raw JSON number or a quoted string
// (e.g. geojs.io sends `"latitude":"37.3388"`).
bool extractNumber(const char* body, size_t len, const char* key,
                   double& out) FL_NO_EXCEPT {
    const char* vs = nullptr;
    const char* ve = nullptr;
    if (!findTopLevelJsonValue(body, len, key, vs, ve) || vs >= ve) {
        return false;
    }
    if (*vs == '"') {
        ++vs;
        const char* q = vs;
        while (q < ve && *q != '"') {
            ++q;
        }
        if (q >= ve) {
            return false;
        }
        return parseDecimalDouble(vs, q, out, true);
    }
    return parseDecimalDouble(vs, ve, out);
}

bool extractInt32(const char* body, size_t len, const char* key,
                  i32& out) FL_NO_EXCEPT {
    const char* vs = nullptr;
    const char* ve = nullptr;
    if (!findTopLevelJsonValue(body, len, key, vs, ve) || vs >= ve) {
        return false;
    }
    if (*vs == '"') {
        ++vs;
        const char* q = vs;
        while (q < ve && *q != '"') {
            ++q;
        }
        if (q >= ve) {
            return false;
        }
        return parseSignedInt32(vs, q, out, true);
    }
    return parseSignedInt32(vs, ve, out);
}

bool extractSafeString(const char* body, size_t len, const char* key, char* out,
                       size_t cap) FL_NO_EXCEPT {
    if (!out || cap == 0) {
        return false;
    }
    out[0] = '\0';
    const char* vs = nullptr;
    const char* ve = nullptr;
    if (!findTopLevelJsonValue(body, len, key, vs, ve) || vs >= ve ||
        *vs != '"') {
        return false;
    }
    ++vs;
    size_t pos = 0;
    while (vs < ve && *vs != '"') {
        char c = *vs++;
        if (c == '\\') {
            if (vs >= ve) {
                out[0] = '\0';
                return false;
            }
            const char esc = *vs++;
            // Allow only literal punctuation escapes (\" \\ \/) for safe ASCII
            // status/TZ tokens; reject control/unicode escapes (\n, \t, \uXXXX).
            if (esc == '"' || esc == '\\' || esc == '/') {
                c = esc;
            } else {
                out[0] = '\0';
                return false;
            }
        }
        if (!isSafeAsciiText(c) || pos + 1 >= cap) {
            out[0] = '\0';
            return false;
        }
        out[pos++] = c;
    }
    if (vs >= ve || *vs != '"') {
        out[0] = '\0';
        return false;
    }
    out[pos] = '\0';
    return pos > 0;
}

bool extractBool(const char* body, size_t len, const char* key,
                 bool& out) FL_NO_EXCEPT {
    const char* vs = nullptr;
    const char* ve = nullptr;
    if (!findTopLevelJsonValue(body, len, key, vs, ve) || vs >= ve) {
        return false;
    }
    const size_t rem = static_cast<size_t>(ve - vs);
    if (rem >= 4 && fl::memcmp(vs, "true", 4) == 0 &&
        (rem == 4 || isJsonValueTerminator(vs[4]))) {
        out = true;
        return true;
    }
    if (rem >= 5 && fl::memcmp(vs, "false", 5) == 0 &&
        (rem == 5 || isJsonValueTerminator(vs[5]))) {
        out = false;
        return true;
    }
    return false;
}

bool appendChar(char* out, size_t cap, size_t& pos, char c) FL_NO_EXCEPT {
    if (pos + 1 >= cap) {
        return false;
    }
    out[pos++] = c;
    return true;
}

bool appendU32(char* out, size_t cap, size_t& pos, u32 val,
               bool pad2) FL_NO_EXCEPT {
    char tmp[12];
    size_t n = 0;
    if (val == 0u) {
        tmp[n++] = '0';
    } else {
        while (val > 0u && n < sizeof(tmp)) {
            tmp[n++] = static_cast<char>('0' + (val % 10u));
            val /= 10u;
        }
    }
    if (pad2 && n == 1) {
        if (!appendChar(out, cap, pos, '0')) {
            return false;
        }
    }
    while (n > 0) {
        if (!appendChar(out, cap, pos, tmp[--n])) {
            return false;
        }
    }
    return true;
}

}  // namespace

bool parseGeoResponse(const char* body, size_t len, GeoPayload& out) FL_NO_EXCEPT {
    out = GeoPayload();
    if (!hasCompleteOuterJsonObject(body, len)) {
        return false;
    }

    // Reject explicit top-level provider error flags ("success":false / "status":"fail").
    bool success_flag = true;
    if (extractBool(body, len, "success", success_flag) && !success_flag) {
        return false;
    }
    char status_str[24] = {};
    if (extractSafeString(body, len, "status", status_str, sizeof(status_str))) {
        if (fl::strcmp(status_str, "fail") == 0 ||
            fl::strcmp(status_str, "error") == 0) {
            return false;
        }
    }

    double lat = 0.0;
    double lon = 0.0;
    const bool got_lat = extractNumber(body, len, "latitude", lat) ||
                         extractNumber(body, len, "lat", lat);
    const bool got_lon = extractNumber(body, len, "longitude", lon) ||
                         extractNumber(body, len, "lon", lon);
    if (!got_lat || !got_lon) {
        return false;
    }
    const fl::GeoLocation loc(static_cast<float>(lat), static_cast<float>(lon));
    if (!loc.isValid()) {
        return false;
    }
    out.mLocation = loc;

    // Optional UTC offset in seconds: check top-level fields first, then
    // ipwho.is's nested `"timezone": { "offset": -28800 }` object.
    i32 offset_sec = 0;
    bool got_offset = extractInt32(body, len, "offset", offset_sec) ||
                      extractInt32(body, len, "utc_offset", offset_sec) ||
                      extractInt32(body, len, "utc_offset_sec", offset_sec);
    if (!got_offset) {
        const char* tz_obj = nullptr;
        size_t tz_obj_len = 0;
        if (findTopLevelJsonObject(body, len, "timezone", tz_obj, tz_obj_len)) {
            got_offset = extractInt32(tz_obj, tz_obj_len, "offset", offset_sec) ||
                         extractInt32(tz_obj, tz_obj_len, "utc_offset",
                                      offset_sec);
        }
    }
    if (got_offset && offset_sec >= kMinUtcOffsetSec &&
        offset_sec <= kMaxUtcOffsetSec) {
        out.mUtcOffsetSec = offset_sec;
        out.mHasUtcOffset = true;
    }

    // Optional explicit top-level POSIX TZ string.
    if (!extractSafeString(body, len, "posix_tz", out.mPosixTz,
                           sizeof(out.mPosixTz))) {
        (void)extractSafeString(body, len, "tz", out.mPosixTz,
                                sizeof(out.mPosixTz));
    }

    return true;
}

i32 encodeMicroDegrees(float deg) FL_NO_EXCEPT {
    // Reject NaN cleanly (NaN != NaN) and reject +-Inf.
    if (deg != deg) {
        return 0;
    }
    if (deg > 180.0f) {
        return (deg - deg == 0.0f) ? 180000000 : 0;
    }
    if (deg < -180.0f) {
        return (deg - deg == 0.0f) ? -180000000 : 0;
    }
    const double scaled = static_cast<double>(deg) * 1000000.0;
    return static_cast<i32>(scaled >= 0.0 ? (scaled + 0.5) : (scaled - 0.5));
}

float decodeMicroDegrees(i32 micro_deg) FL_NO_EXCEPT {
    return static_cast<float>(static_cast<double>(micro_deg) / 1000000.0);
}

u32 hashSsidFnv1a(const char* ssid) FL_NO_EXCEPT {
    if (!ssid || ssid[0] == '\0') {
        return 0u;
    }
    u32 hash = 2166136261u;
    for (const char* p = ssid; *p != '\0'; ++p) {
        hash ^= static_cast<u32>(static_cast<u8>(*p));
        hash *= 16777619u;
    }
    return hash == 0u ? 1u : hash;
}

bool formatFixedOffsetPosixTz(i32 utc_offset_sec, char* out,
                              size_t cap) FL_NO_EXCEPT {
    if (!out || cap == 0) {
        return false;
    }
    out[0] = '\0';
    if (cap < 5 || utc_offset_sec < kMinUtcOffsetSec ||
        utc_offset_sec > kMaxUtcOffsetSec) {
        return false;
    }
    size_t pos = 0;
    if (!appendChar(out, cap, pos, 'U') || !appendChar(out, cap, pos, 'T') ||
        !appendChar(out, cap, pos, 'C')) {
        out[0] = '\0';
        return false;
    }
    const u32 abs_sec = static_cast<u32>(
        utc_offset_sec < 0 ? -static_cast<i64>(utc_offset_sec)
                           : static_cast<i64>(utc_offset_sec));
    const u32 hours = abs_sec / 3600u;
    const u32 mins = (abs_sec % 3600u) / 60u;
    const u32 secs = abs_sec % 60u;
    if (abs_sec == 0u) {
        if (!appendChar(out, cap, pos, '0')) {
            out[0] = '\0';
            return false;
        }
        out[pos] = '\0';
        return true;
    }
    // POSIX TZ sign is inverted: west of UTC (negative ISO offset) uses '+'.
    const bool posix_plus = utc_offset_sec < 0;
    if (!appendChar(out, cap, pos, posix_plus ? '+' : '-') ||
        !appendU32(out, cap, pos, hours, false)) {
        out[0] = '\0';
        return false;
    }
    if (mins > 0u || secs > 0u) {
        if (!appendChar(out, cap, pos, ':') ||
            !appendU32(out, cap, pos, mins, true)) {
            out[0] = '\0';
            return false;
        }
    }
    if (secs > 0u) {
        if (!appendChar(out, cap, pos, ':') ||
            !appendU32(out, cap, pos, secs, true)) {
            out[0] = '\0';
            return false;
        }
    }
    out[pos] = '\0';
    return true;
}

bool isValidNvsRecord(const NvsRecord& rec) FL_NO_EXCEPT {
    if (rec.mVersion != kNvsRecordVersion) {
        return false;
    }
    if (rec.mSource != Source::PROVISIONED && rec.mSource != Source::IP_GEO &&
        rec.mSource != Source::MANUAL) {
        return false;
    }
    if (rec.mLatE6 < -90000000 || rec.mLatE6 > 90000000) {
        return false;
    }
    if (rec.mLonE6 < -180000000 || rec.mLonE6 > 180000000) {
        return false;
    }
    if (rec.mUtcOffsetSec < kMinUtcOffsetSec ||
        rec.mUtcOffsetSec > kMaxUtcOffsetSec) {
        return false;
    }
    return true;
}

bool shouldRefreshGeoCache(const NvsRecord& cached, i64 now_utc,
                           u32 current_ssid_hash,
                           u32 refresh_ttl_sec) FL_NO_EXCEPT {
    if (!isValidNvsRecord(cached)) {
        return true;
    }
    // Precedence: MANUAL and PROVISIONED locations are never overwritten by
    // automatic IP geolocation.
    if (cached.mSource == Source::MANUAL ||
        cached.mSource == Source::PROVISIONED) {
        return false;
    }
    // If the device joined a different Wi-Fi network, re-geolocate immediately.
    if (current_ssid_hash != 0u && cached.mSsidHash != 0u &&
        current_ssid_hash != cached.mSsidHash) {
        return true;
    }
    if (refresh_ttl_sec == 0u) {
        return false;
    }
    if (now_utc < fl::kMinValidUtcEpoch ||
        cached.mTimestampUtc < fl::kMinValidUtcEpoch) {
        return true;
    }
    if (now_utc < cached.mTimestampUtc) {
        return true;
    }
    return (now_utc - cached.mTimestampUtc) >= static_cast<i64>(refresh_ttl_sec);
}

}  // namespace world_clock
}  // namespace net
}  // namespace fl
