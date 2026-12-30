/// @file fl/net/link/protocol.cpp.hpp
/// @brief Implementation of allocation-free FastLED Link wire protocol helpers.

#include "fl/net/link/protocol.h"
#include "fl/stl/cstring.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/type_traits.h"

namespace fl {
namespace net {
namespace link {

namespace {

inline bool isLowerHexChar(char c) FL_NO_EXCEPT {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f');
}

inline bool isAnyHexChar(char c) FL_NO_EXCEPT {
    return isLowerHexChar(c) || (c >= 'A' && c <= 'F');
}

inline u32 hexValue(char c) FL_NO_EXCEPT {
    if (c >= '0' && c <= '9') {
        return static_cast<u32>(c - '0');
    }
    if (c >= 'a' && c <= 'f') {
        return static_cast<u32>(c - 'a' + 10);
    }
    return static_cast<u32>(c - 'A' + 10);
}

inline bool isTokenChar(char c) FL_NO_EXCEPT {
    return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') ||
           (c >= 'A' && c <= 'Z') || c == '-' || c == '_';
}

inline bool isJsonSpace(char c) FL_NO_EXCEPT {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline bool isSafeJsonTokenOrEmpty(const char* s, size_t max_len) FL_NO_EXCEPT {
    if (!s) {
        return false;
    }
    size_t n = 0;
    while (s[n] != '\0') {
        if (n >= max_len || !isTokenChar(s[n])) {
            return false;
        }
        ++n;
    }
    return true;
}

/// Append a string literal or C string into a bounded buffer.
bool appendStr(char* out, size_t cap, size_t& pos, const char* s) FL_NO_EXCEPT {
    if (!s) {
        return false;
    }
    while (*s != '\0') {
        if (pos + 1 >= cap) {
            return false;
        }
        out[pos++] = *s++;
    }
    out[pos] = '\0';
    return true;
}

/// Parse one decimal octet (0..255) with no leading zeros (except "0").
bool parseOctet(const char*& p, u8& out) FL_NO_EXCEPT {
    if (*p < '0' || *p > '9') {
        return false;
    }
    if (*p == '0' && p[1] >= '0' && p[1] <= '9') {
        return false;  // Reject leading zero like "01"
    }
    u32 val = 0;
    int digits = 0;
    while (*p >= '0' && *p <= '9') {
        if (digits >= 3) {
            return false;
        }
        val = val * 10u + static_cast<u32>(*p - '0');
        ++p;
        ++digits;
    }
    if (val > 255u) {
        return false;
    }
    out = static_cast<u8>(val);
    return true;
}

bool isPrivateIpv4(u8 a, u8 b) FL_NO_EXCEPT {
    // RFC 1918 private ranges: 10.0.0.0/8, 172.16.0.0/12, 192.168.0.0/16
    if (a == 10u) {
        return true;
    }
    if (a == 172u && b >= 16u && b <= 31u) {
        return true;
    }
    if (a == 192u && b == 168u) {
        return true;
    }
    return false;
}

constexpr char kJsonObjOpen = 0x7B;   // '{'
constexpr char kJsonObjClose = 0x7D;  // '}'

/// Minimal JSON cursor over [cur, end).
struct JsonCursor {
    const char* cur;
    const char* end;

    void skipWs() FL_NO_EXCEPT {
        while (cur < end && isJsonSpace(*cur)) {
            ++cur;
        }
    }

    bool consume(char expected) FL_NO_EXCEPT {
        skipWs();
        if (cur < end && *cur == expected) {
            ++cur;
            return true;
        }
        return false;
    }

    /// Parse a JSON string into out (cap includes NUL).
    /// When out == nullptr, validates and skips arbitrarily long strings
    /// including RFC 8259 \uXXXX escapes. When allow_truncate == true, stores
    /// the prefix up to cap - 1 bytes and reports whether truncation occurred.
    bool parseString(char* out, size_t cap, size_t& out_len,
                     bool allow_truncate = false,
                     bool* was_truncated = nullptr) FL_NO_EXCEPT {
        skipWs();
        if (was_truncated) {
            *was_truncated = false;
        }
        if (cur >= end || *cur != '"') {
            return false;
        }
        ++cur;
        size_t pos = 0;
        while (cur < end) {
            char c = *cur++;
            if (c == '"') {
                if (out && cap > 0) {
                    out[pos] = '\0';
                }
                out_len = pos;
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20u) {
                return false;  // Unescaped control char
            }
            if (c == '\\') {
                if (cur >= end) {
                    return false;
                }
                char esc = *cur++;
                switch (esc) {
                    case '"': c = '"'; break;
                    case '\\': c = '\\'; break;
                    case '/': c = '/'; break;
                    case 'b': c = '\b'; break;
                    case 'f': c = '\f'; break;
                    case 'n': c = '\n'; break;
                    case 'r': c = '\r'; break;
                    case 't': c = '\t'; break;
                    case 'u': {
                        if (end - cur < 4) {
                            return false;
                        }
                        u32 codepoint = 0;
                        for (int i = 0; i < 4; ++i) {
                            if (!isAnyHexChar(cur[i])) {
                                return false;
                            }
                            codepoint = (codepoint << 4) | hexValue(cur[i]);
                        }
                        cur += 4;
                        if (out) {
                            // Known protocol fields are strictly ASCII hex/URLs;
                            // reject \uXXXX when capturing into a known value.
                            if (!allow_truncate) {
                                return false;
                            }
                            // Normalize printable ASCII escapes (e.g. "\u0069d" -> "id")
                            // so object-key dispatch and duplicate-key checks see the
                            // canonical key spelling.
                            if (codepoint >= 0x20u && codepoint <= 0x7Eu) {
                                c = static_cast<char>(codepoint);
                                break;
                            }
                            if (was_truncated) {
                                *was_truncated = true;
                            }
                        }
                        continue;
                    }
                    default: return false;
                }
            }
            if (out) {
                if (pos + 1 >= cap) {
                    if (!allow_truncate) {
                        return false;
                    }
                    if (was_truncated) {
                        *was_truncated = true;
                    }
                    continue;
                }
                out[pos] = c;
            }
            ++pos;
        }
        return false;
    }

    bool parseUint32(u32& out) FL_NO_EXCEPT {
        skipWs();
        if (cur >= end || *cur < '0' || *cur > '9') {
            return false;
        }
        if (*cur == '0' && (cur + 1 < end) && cur[1] >= '0' && cur[1] <= '9') {
            return false;  // Leading zero invalid in JSON
        }
        u64 val = 0;
        while (cur < end && *cur >= '0' && *cur <= '9') {
            val = val * 10u + static_cast<u64>(*cur - '0');
            if (val > 0xFFFFFFFFull) {
                return false;
            }
            ++cur;
        }
        // Reject fractional/exponent suffixes for integer size fields.
        if (cur < end && (*cur == '.' || *cur == 'e' || *cur == 'E')) {
            return false;
        }
        out = static_cast<u32>(val);
        return true;
    }

    bool consumeLiteral(const char* lit) FL_NO_EXCEPT {
        skipWs();
        const char* p = cur;
        while (*lit != '\0') {
            if (p >= end || *p != *lit) {
                return false;
            }
            ++p;
            ++lit;
        }
        cur = p;
        return true;
    }

    /// Skip an arbitrary unknown JSON value (for forward compatibility with new
    /// broker fields). Bounded nesting depth prevents stack overflow.
    bool skipValue(int depth = 0) FL_NO_EXCEPT {
        if (depth > 8) {
            return false;
        }
        skipWs();
        if (cur >= end) {
            return false;
        }
        char c = *cur;
        if (c == '"') {
            size_t dummy = 0;
            return parseString(nullptr, 0, dummy);
        }
        if (c == kJsonObjOpen) {
            ++cur;
            if (consume(kJsonObjClose)) {
                return true;
            }
            while (true) {
                size_t klen = 0;
                if (!parseString(nullptr, 0, klen) || !consume(':') ||
                    !skipValue(depth + 1)) {
                    return false;
                }
                if (consume(kJsonObjClose)) {
                    return true;
                }
                if (!consume(',')) {
                    return false;
                }
            }
        }
        if (c == '[') {
            ++cur;
            if (consume(']')) {
                return true;
            }
            while (true) {
                if (!skipValue(depth + 1)) {
                    return false;
                }
                if (consume(']')) {
                    return true;
                }
                if (!consume(',')) {
                    return false;
                }
            }
        }
        if (c == 't') {
            return consumeLiteral("true");
        }
        if (c == 'f') {
            return consumeLiteral("false");
        }
        if (c == 'n') {
            return consumeLiteral("null");
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            if (*cur == '-') {
                ++cur;
            }
            if (cur >= end || *cur < '0' || *cur > '9') {
                return false;
            }
            if (*cur == '0' && (cur + 1 < end) && cur[1] >= '0' && cur[1] <= '9') {
                return false;
            }
            while (cur < end && *cur >= '0' && *cur <= '9') {
                ++cur;
            }
            if (cur < end && *cur == '.') {
                ++cur;
                if (cur >= end || *cur < '0' || *cur > '9') {
                    return false;
                }
                while (cur < end && *cur >= '0' && *cur <= '9') {
                    ++cur;
                }
            }
            if (cur < end && (*cur == 'e' || *cur == 'E')) {
                ++cur;
                if (cur < end && (*cur == '+' || *cur == '-')) {
                    ++cur;
                }
                if (cur >= end || *cur < '0' || *cur > '9') {
                    return false;
                }
                while (cur < end && *cur >= '0' && *cur <= '9') {
                    ++cur;
                }
            }
            return true;
        }
        return false;
    }
};

void copyBounded(char* dst, size_t cap, const char* src) FL_NO_EXCEPT {
    if (!dst || cap == 0) {
        return;
    }
    if (!src) {
        dst[0] = '\0';
        return;
    }
    size_t i = 0;
    while (i + 1 < cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

void clearPollJob(PollJob& out) FL_NO_EXCEPT {
    FL_STATIC_ASSERT(fl::is_trivially_copyable<PollJob>::value,
                     "PollJob must remain trivially copyable for memset");
    fl::memset(&out, 0, sizeof(out));
}

}  // namespace

size_t bytesToHex(fl::span<const u8> bytes, char* out, size_t out_cap) FL_NO_EXCEPT {
    static constexpr char kHex[] = "0123456789abcdef";
    // Overflow-safe check on 16-bit and 32-bit size_t targets.
    if (!out || out_cap == 0 || bytes.size() > (out_cap - 1u) / 2u) {
        return 0;
    }
    const size_t needed = bytes.size() * 2u;
    for (size_t i = 0; i < bytes.size(); ++i) {
        const u8 b = bytes[i];
        out[2u * i] = kHex[(b >> 4u) & 0x0Fu];
        out[2u * i + 1u] = kHex[b & 0x0Fu];
    }
    out[needed] = '\0';
    return needed;
}

bool isLowerHex(const char* s, size_t exact_len) FL_NO_EXCEPT {
    if (!s) {
        return false;
    }
    for (size_t i = 0; i < exact_len; ++i) {
        if (!isLowerHexChar(s[i])) {
            return false;
        }
    }
    return s[exact_len] == '\0';
}

bool isValidToken(const char* s, size_t max_len) FL_NO_EXCEPT {
    if (!s || s[0] == '\0') {
        return false;
    }
    size_t n = 0;
    while (s[n] != '\0') {
        if (n >= max_len || !isTokenChar(s[n])) {
            return false;
        }
        ++n;
    }
    return true;
}

bool isValidLanUrl(const char* url) FL_NO_EXCEPT {
    if (!url) {
        return false;
    }
    static constexpr char kPrefix[] = "http://";
    constexpr size_t kPrefixLen = sizeof(kPrefix) - 1u;
    if (fl::strncmp(url, kPrefix, kPrefixLen) != 0) {
        return false;
    }
    const char* p = url + kPrefixLen;

    // Parse dotted-quad IPv4: a.b.c.d
    u8 a = 0, b = 0, c = 0, d = 0;
    if (!parseOctet(p, a) || *p++ != '.' ||
        !parseOctet(p, b) || *p++ != '.' ||
        !parseOctet(p, c) || *p++ != '.' ||
        !parseOctet(p, d)) {
        return false;
    }
    if (!isPrivateIpv4(a, b)) {
        return false;
    }

    // Must match exact port ":8131/"
    static constexpr char kPortPath[] = ":8131/";
    constexpr size_t kPortPathLen = sizeof(kPortPath) - 1u;
    if (fl::strncmp(p, kPortPath, kPortPathLen) != 0) {
        return false;
    }
    p += kPortPathLen;

    // Path must be exactly 32 valid token chars and terminate immediately.
    for (size_t i = 0; i < kJobIdHexLen; ++i) {
        if (!isTokenChar(p[i])) {
            return false;
        }
    }
    return p[kJobIdHexLen] == '\0';
}

bool isValidBaseUrl(const char* base_url, bool allow_insecure_http) FL_NO_EXCEPT {
    if (!base_url || base_url[0] == '\0') {
        return false;
    }
    const char* rest = nullptr;
    if (fl::strncmp(base_url, "https://", 8u) == 0) {
        rest = base_url + 8u;
    } else if (allow_insecure_http && fl::strncmp(base_url, "http://", 7u) == 0) {
        rest = base_url + 7u;
    } else {
        return false;
    }
    if (*rest == '\0' || *rest == '/') {
        return false;
    }
    size_t len = 0;
    char last = '\0';
    for (const char* p = rest; *p != '\0'; ++p) {
        const unsigned char uc = static_cast<unsigned char>(*p);
        if (uc <= 0x20u || uc >= 0x7Fu || *p == '@' || *p == '?' || *p == '#') {
            return false;
        }
        last = *p;
        ++len;
        if (len > 192u) {
            return false;
        }
    }
    return last == '/';
}

size_t buildPollRequest(char* out, size_t out_cap, const PollReport& report) FL_NO_EXCEPT {
    if (!out || out_cap == 0) {
        return 0;
    }
    if (!isValidToken(report.boot, kBootNonceHexLen) ||
        !isSafeJsonTokenOrEmpty(report.job_id, kJobIdHexLen) ||
        !isSafeJsonTokenOrEmpty(report.running_sha, kSha256HexLen)) {
        out[0] = '\0';
        return 0;
    }

    size_t pos = 0;
    out[0] = '\0';
    if (!appendStr(out, out_cap, pos, "{\"boot\":\"") ||
        !appendStr(out, out_cap, pos, report.boot) ||
        !appendStr(out, out_cap, pos, "\",\"id\":\"") ||
        !appendStr(out, out_cap, pos, report.job_id) ||
        !appendStr(out, out_cap, pos, "\",\"sha\":\"") ||
        !appendStr(out, out_cap, pos, report.running_sha) ||
        !appendStr(out, out_cap, pos, "\",\"relay\":") ||
        !appendStr(out, out_cap, pos, report.relay_fallback ? "true" : "false") ||
        !appendStr(out, out_cap, pos, "}")) {
        out[0] = '\0';
        return 0;
    }
    return pos;
}

size_t buildClaimRequest(char* out, size_t out_cap, const char* invite_code) FL_NO_EXCEPT {
    if (!out || out_cap == 0) {
        return 0;
    }
    if (!isLowerHex(invite_code, kKeyHexLen)) {
        out[0] = '\0';
        return 0;
    }
    size_t pos = 0;
    out[0] = '\0';
    if (!appendStr(out, out_cap, pos, "{\"code\":\"") ||
        !appendStr(out, out_cap, pos, invite_code) ||
        !appendStr(out, out_cap, pos, "\"}")) {
        out[0] = '\0';
        return 0;
    }
    return pos;
}

bool parsePollResponse(const char* json, size_t len, PollJob& out) FL_NO_EXCEPT {
    clearPollJob(out);
    if (!json || len == 0) {
        return false;
    }
    JsonCursor cur{json, json + len};
    if (!cur.consume(kJsonObjOpen)) {
        return false;
    }
    if (cur.consume(kJsonObjClose)) {
        cur.skipWs();
        return cur.cur == cur.end;  // Valid idle "{}"
    }

    bool saw_id = false;
    bool saw_sha = false;
    bool saw_size = false;
    bool saw_lan_field = false;
    bool saw_lan_value = false;
    bool saw_fleet_key = false;
    bool saw_fleet_token = false;

    while (true) {
        char key[24];
        size_t key_len = 0;
        bool key_truncated = false;
        if (!cur.parseString(key, sizeof(key), key_len, true, &key_truncated)) {
            return false;
        }
        if (!cur.consume(':')) {
            return false;
        }

        if (!key_truncated && fl::strcmp(key, "id") == 0) {
            if (saw_id) {
                return false;  // Reject duplicate key
            }
            size_t vlen = 0;
            if (!cur.parseString(out.id, sizeof(out.id), vlen)) {
                return false;
            }
            saw_id = true;
        } else if (!key_truncated && fl::strcmp(key, "sha") == 0) {
            if (saw_sha) {
                return false;
            }
            size_t vlen = 0;
            if (!cur.parseString(out.sha, sizeof(out.sha), vlen)) {
                return false;
            }
            saw_sha = true;
        } else if (!key_truncated && fl::strcmp(key, "size") == 0) {
            if (saw_size) {
                return false;
            }
            if (!cur.parseUint32(out.size)) {
                return false;
            }
            saw_size = true;
        } else if (!key_truncated && fl::strcmp(key, "lan") == 0) {
            if (saw_lan_field) {
                return false;
            }
            saw_lan_field = true;
            cur.skipWs();
            if (cur.consumeLiteral("null")) {
                out.lan[0] = '\0';
                saw_lan_value = false;
            } else {
                size_t vlen = 0;
                if (!cur.parseString(out.lan, sizeof(out.lan), vlen)) {
                    return false;
                }
                saw_lan_value = (vlen > 0);
            }
        } else if (!key_truncated && fl::strcmp(key, "fleet_key") == 0) {
            if (saw_fleet_key) {
                return false;
            }
            saw_fleet_key = true;
            cur.skipWs();
            if (cur.consumeLiteral("null")) {
                out.fleet_key[0] = '\0';
            } else {
                size_t vlen = 0;
                if (!cur.parseString(out.fleet_key, sizeof(out.fleet_key), vlen)) {
                    return false;
                }
                if (vlen > 0) {
                    if (!isLowerHex(out.fleet_key, kSha256HexLen)) {
                        clearPollJob(out);
                        return false;
                    }
                    out.has_fleet_key = true;
                }
            }
        } else if (!key_truncated && fl::strcmp(key, "fleet_token") == 0) {
            if (saw_fleet_token) {
                return false;
            }
            saw_fleet_token = true;
            cur.skipWs();
            if (cur.consumeLiteral("null")) {
                out.fleet_token[0] = '\0';
            } else {
                size_t vlen = 0;
                if (!cur.parseString(out.fleet_token, sizeof(out.fleet_token), vlen)) {
                    return false;
                }
                out.has_fleet_token = (vlen > 0);
            }
        } else {
            if (!cur.skipValue()) {
                return false;
            }
        }

        if (cur.consume(kJsonObjClose)) {
            break;
        }
        if (!cur.consume(',')) {
            return false;
        }
    }

    cur.skipWs();
    if (cur.cur != cur.end) {
        return false;
    }

    // If none of the job fields were present (e.g. "{}" or metadata-only such
    // as {"fleet_key":"..."}), treat as idle while preserving fleet key fields.
    if (!saw_id && !saw_sha && !saw_size && !saw_lan_field) {
        out.has_job = false;
        out.has_lan = false;
        out.size = 0;
        out.id[0] = '\0';
        out.sha[0] = '\0';
        out.lan[0] = '\0';
        return true;
    }

    // Active job must have valid id, sha, and bounded non-zero size.
    if (!saw_id || !saw_sha || !saw_size) {
        clearPollJob(out);
        return false;
    }
    if (!isLowerHex(out.id, kJobIdHexLen) ||
        !isLowerHex(out.sha, kSha256HexLen) ||
        out.size == 0 || out.size > kMaxFirmwareSize) {
        clearPollJob(out);
        return false;
    }

    if (saw_lan_value) {
        if (!isValidLanUrl(out.lan)) {
            clearPollJob(out);
            return false;
        }
        out.has_lan = true;
    }
    out.has_job = true;
    return true;
}

bool parseClaimResponse(const char* json, size_t len, PollJob& out) FL_NO_EXCEPT {
    if (!parsePollResponse(json, len, out)) {
        return false;
    }
    // Claim replies carry optional fleet_key / fleet_token metadata only.
    out.has_job = false;
    out.has_lan = false;
    out.size = 0;
    out.id[0] = '\0';
    out.sha[0] = '\0';
    out.lan[0] = '\0';
    return true;
}

LinkState::LinkState() FL_NO_EXCEPT : mRelayFallback(false), mRelayIdleCount(0) {
    mBoot[0] = '\0';
    mLastJob[0] = '\0';
    mRunningSha[0] = '\0';
}

void LinkState::setBootNonce(const char* boot_hex) FL_NO_EXCEPT {
    copyBounded(mBoot, sizeof(mBoot), boot_hex);
}

void LinkState::setAppliedJob(const char* job_id, const char* running_sha) FL_NO_EXCEPT {
    copyBounded(mLastJob, sizeof(mLastJob), job_id);
    copyBounded(mRunningSha, sizeof(mRunningSha), running_sha);
    mRelayFallback = false;
    mRelayIdleCount = 0;
}

const char* LinkState::bootNonce() const FL_NO_EXCEPT {
    return mBoot;
}

const char* LinkState::lastJobId() const FL_NO_EXCEPT {
    return mLastJob;
}

const char* LinkState::runningSha() const FL_NO_EXCEPT {
    return mRunningSha;
}

bool LinkState::relayFallback() const FL_NO_EXCEPT {
    return mRelayFallback;
}

PollReport LinkState::makePollReport() const FL_NO_EXCEPT {
    PollReport r;
    r.boot = mBoot;
    r.job_id = mLastJob;
    r.running_sha = mRunningSha;
    r.relay_fallback = mRelayFallback;
    return r;
}

JobAction LinkState::evaluateJob(const PollJob& job, bool allow_lan) FL_NO_EXCEPT {
    if (!job.has_job) {
        return JobAction::IGNORE;
    }
    const bool same_job = (fl::strcmp(job.id, mLastJob) == 0);
    const bool same_sha = (fl::strcmp(job.sha, mRunningSha) == 0);

    // Clear stale relay fallback state if a brand-new job arrived.
    if (!same_job && mRelayFallback) {
        mRelayFallback = false;
        mRelayIdleCount = 0;
    }

    // Already running the exact firmware for this job (e.g. awaiting confirmation).
    if (same_job && same_sha) {
        return JobAction::IGNORE;
    }

    // If we already asked for relay fallback on this job and the broker still
    // returned a LAN URL, wait instead of retrying LAN.
    if (mRelayFallback && job.has_lan && same_job) {
        return JobAction::IGNORE;
    }

    if (job.has_lan) {
        if (!allow_lan) {
            // Policy forbids plaintext LAN: trigger relay fallback immediately.
            markLanFailed(job.id);
            return JobAction::IGNORE;
        }
        return JobAction::APPLY_LAN;
    }

    return JobAction::APPLY_RELAY;
}

void LinkState::markLanFailed(const char* job_id) FL_NO_EXCEPT {
    copyBounded(mLastJob, sizeof(mLastJob), job_id);
    mRelayFallback = true;
    mRelayIdleCount = 0;
    mRunningSha[0] = '\0';
}

void LinkState::markIdle() FL_NO_EXCEPT {
    // When relay fallback was requested, the broker returns "{}" (idle) until
    // fbuild finishes uploading the binary to /upload. Keep fast-polling active
    // for up to kMaxRelayIdlePolls idle responses before giving up.
    if (mRelayFallback) {
        ++mRelayIdleCount;
        if (mRelayIdleCount >= kMaxRelayIdlePolls) {
            mRelayFallback = false;
            mRelayIdleCount = 0;
        }
    }
}

size_t selectOtaChunkBytes(size_t largest_free_block, bool use_lan) FL_NO_EXCEPT {
    const size_t cap = use_lan ? kMaxOtaChunkBytes : kMaxRelayOtaChunkBytes;
    if (largest_free_block <= kOtaHeapHeadroomBytes) {
        return kMinOtaChunkBytes;
    }
    const size_t avail = largest_free_block - kOtaHeapHeadroomBytes;
    size_t chunk = cap;
    while (chunk > kMinOtaChunkBytes && chunk > avail) {
        chunk >>= 1u;
    }
    return chunk < kMinOtaChunkBytes ? kMinOtaChunkBytes : chunk;
}

bool isValidLanWakePacket(const char* data, size_t len,
                          const char* expected_hostname) FL_NO_EXCEPT {
    if (!data || len == 0 || len > 96u) {
        return false;
    }
    // Trim trailing ASCII whitespace/newlines.
    while (len > 0 && (data[len - 1] == '\n' || data[len - 1] == '\r' ||
                       data[len - 1] == ' ' || data[len - 1] == '\t')) {
        --len;
    }
    constexpr const char kPrefix[] = "FLINK_WAKE";
    constexpr size_t kPrefixLen = sizeof(kPrefix) - 1u;
    if (len < kPrefixLen) {
        return false;
    }
    for (size_t i = 0; i < kPrefixLen; ++i) {
        if (data[i] != kPrefix[i]) {
            return false;
        }
    }
    if (len == kPrefixLen) {
        return true;  // Broadcast wake for all LAN Link nodes.
    }
    if (data[kPrefixLen] != ' ') {
        return false;
    }
    const char* target = data + kPrefixLen + 1u;
    const size_t target_len = len - (kPrefixLen + 1u);
    if (target_len == 0 || target_len > 48u) {
        return false;
    }
    for (size_t i = 0; i < target_len; ++i) {
        if (!isTokenChar(target[i])) {
            return false;
        }
    }
    if (!expected_hostname || expected_hostname[0] == '\0') {
        return true;
    }
    const size_t host_len = fl::strlen(expected_hostname);
    if (host_len != target_len) {
        return false;
    }
    for (size_t i = 0; i < host_len; ++i) {
        char a = target[i];
        char b = expected_hostname[i];
        if (a >= 'A' && a <= 'Z') {
            a = static_cast<char>(a - 'A' + 'a');
        }
        if (b >= 'A' && b <= 'Z') {
            b = static_cast<char>(b - 'A' + 'a');
        }
        if (a != b) {
            return false;
        }
    }
    return true;
}

namespace {

u32 computeCrc32(const u8* data, size_t len) FL_NO_EXCEPT {
    u32 crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<u32>(data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            const u32 mask = static_cast<u32>(0u - (crc & 1u));
            crc = (crc >> 1u) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

u32 computeCarryoverCrc32(u32 magic, i64 epoch_sec) FL_NO_EXCEPT {
    u8 buf[12];
    buf[0] = static_cast<u8>(magic & 0xFFu);
    buf[1] = static_cast<u8>((magic >> 8u) & 0xFFu);
    buf[2] = static_cast<u8>((magic >> 16u) & 0xFFu);
    buf[3] = static_cast<u8>((magic >> 24u) & 0xFFu);
    const u64 e = static_cast<u64>(epoch_sec);
    for (size_t i = 0; i < 8u; ++i) {
        buf[4u + i] = static_cast<u8>((e >> (8u * i)) & 0xFFu);
    }
    return computeCrc32(buf, sizeof(buf));
}

bool equalsIgnoreCase(const char* a, size_t a_len, const char* b) FL_NO_EXCEPT {
    if (!a || !b) {
        return false;
    }
    const size_t b_len = fl::strlen(b);
    if (a_len != b_len) {
        return false;
    }
    for (size_t i = 0; i < a_len; ++i) {
        char ca = a[i];
        char cb = b[i];
        if (ca >= 'A' && ca <= 'Z') {
            ca = static_cast<char>(ca - 'A' + 'a');
        }
        if (cb >= 'A' && cb <= 'Z') {
            cb = static_cast<char>(cb - 'A' + 'a');
        }
        if (ca != cb) {
            return false;
        }
    }
    return true;
}

bool parseDecimalU64(const char* s, size_t len, u64& out) FL_NO_EXCEPT {
    if (!s || len == 0 || len > 20u) {
        return false;
    }
    if (len > 1u && s[0] == '0') {
        return false;
    }
    u64 val = 0;
    for (size_t i = 0; i < len; ++i) {
        if (s[i] < '0' || s[i] > '9') {
            return false;
        }
        const u64 digit = static_cast<u64>(s[i] - '0');
        if (val > (0xFFFFFFFFFFFFFFFFull - digit) / 10u) {
            return false;
        }
        val = val * 10u + digit;
    }
    out = val;
    return true;
}

bool appendU64(char* out, size_t cap, size_t& pos, u64 val) FL_NO_EXCEPT {
    char tmp[24];
    size_t n = 0;
    do {
        tmp[n++] = static_cast<char>('0' + (val % 10u));
        val /= 10u;
    } while (val > 0u);
    if (pos + n >= cap) {
        return false;
    }
    while (n > 0u) {
        out[pos++] = tmp[--n];
    }
    out[pos] = '\0';
    return true;
}

}  // namespace

bool encodeRtcClockCarryover(i64 epoch_sec, RtcClockCarryover& out) FL_NO_EXCEPT {
    out.magic = 0;
    out.epoch_sec = 0;
    out.crc32 = 0;
    if (epoch_sec < kRtcClockMinEpoch || epoch_sec > kRtcClockMaxEpoch) {
        return false;
    }
    out.magic = kRtcClockCarryoverMagic;
    out.epoch_sec = epoch_sec;
    out.crc32 = computeCarryoverCrc32(out.magic, out.epoch_sec);
    return true;
}

bool decodeRtcClockCarryover(const RtcClockCarryover& in,
                             i64& out_epoch_sec) FL_NO_EXCEPT {
    out_epoch_sec = 0;
    if (in.magic != kRtcClockCarryoverMagic ||
        in.epoch_sec < kRtcClockMinEpoch ||
        in.epoch_sec > kRtcClockMaxEpoch) {
        return false;
    }
    if (in.crc32 != computeCarryoverCrc32(in.magic, in.epoch_sec)) {
        return false;
    }
    out_epoch_sec = in.epoch_sec + kRtcClockRebootOffsetSec;
    return true;
}

bool parseLanPreparePacket(const char* data, size_t len,
                           const char* expected_hostname,
                           LanPrepareRequest& out) FL_NO_EXCEPT {
    FL_STATIC_ASSERT(fl::is_trivially_copyable<LanPrepareRequest>::value,
                     "LanPrepareRequest must remain trivially copyable for memset");
    fl::memset(&out, 0, sizeof(out));
    if (!data || len == 0 || len > 192u ||
        !expected_hostname || expected_hostname[0] == '\0') {
        return false;
    }
    while (len > 0 && (data[len - 1] == '\n' || data[len - 1] == '\r' ||
                       data[len - 1] == ' ' || data[len - 1] == '\t')) {
        --len;
    }
    constexpr const char kPrefix[] = "FLINK_PREPARE ";
    constexpr size_t kPrefixLen = sizeof(kPrefix) - 1u;
    if (len <= kPrefixLen) {
        return false;
    }
    for (size_t i = 0; i < kPrefixLen; ++i) {
        if (data[i] != kPrefix[i]) {
            return false;
        }
    }

    // Split remaining space-delimited tokens (1..4 tokens).
    const char* tok_ptr[4] = {};
    size_t tok_len[4] = {};
    size_t tok_count = 0;
    size_t idx = kPrefixLen;
    while (idx < len) {
        if (tok_count >= 4u) {
            return false;
        }
        const size_t start = idx;
        while (idx < len && data[idx] != ' ') {
            ++idx;
        }
        if (idx == start) {
            return false;  // Reject consecutive spaces
        }
        tok_ptr[tok_count] = data + start;
        tok_len[tok_count] = idx - start;
        ++tok_count;
        if (idx < len) {
            ++idx;  // Skip single space separator
            if (idx == len) {
                return false;
            }
        }
    }
    if (tok_count == 0) {
        return false;
    }

    // Token 0: target hostname (exact case-insensitive match required).
    if (tok_len[0] == 0 || tok_len[0] > kMaxLanTargetLen) {
        return false;
    }
    for (size_t i = 0; i < tok_len[0]; ++i) {
        if (!isTokenChar(tok_ptr[0][i])) {
            return false;
        }
    }
    if (!equalsIgnoreCase(tok_ptr[0], tok_len[0], expected_hostname)) {
        return false;
    }
    fl::memcpy(out.target, tok_ptr[0], tok_len[0]);
    out.target[tok_len[0]] = '\0';

    if (tok_count == 1u) {
        return true;
    }

    if (tok_count == 2u) {
        u64 sz = 0;
        if (!parseDecimalU64(tok_ptr[1], tok_len[1], sz) ||
            sz == 0 || sz > kMaxFirmwareSize) {
            fl::memset(&out, 0, sizeof(out));
            return false;
        }
        out.size_hint = static_cast<u32>(sz);
        out.has_size_hint = true;
        return true;
    }

    if (tok_count == 3u) {
        // FLINK_PREPARE <target> <ts> <hmac_hex>
        u64 ts = 0;
        if (!parseDecimalU64(tok_ptr[1], tok_len[1], ts) ||
            ts < static_cast<u64>(kRtcClockMinEpoch) ||
            ts > static_cast<u64>(kRtcClockMaxEpoch) ||
            tok_len[2] != kSha256HexLen) {
            fl::memset(&out, 0, sizeof(out));
            return false;
        }
        fl::memcpy(out.hmac_hex, tok_ptr[2], kSha256HexLen);
        out.hmac_hex[kSha256HexLen] = '\0';
        if (!isLowerHex(out.hmac_hex, kSha256HexLen)) {
            fl::memset(&out, 0, sizeof(out));
            return false;
        }
        out.timestamp = static_cast<i64>(ts);
        out.has_auth = true;
        return true;
    }

    // tok_count == 4u: FLINK_PREPARE <target> <size_bytes> <ts> <hmac_hex>
    u64 sz = 0;
    u64 ts = 0;
    if (!parseDecimalU64(tok_ptr[1], tok_len[1], sz) ||
        sz == 0 || sz > kMaxFirmwareSize ||
        !parseDecimalU64(tok_ptr[2], tok_len[2], ts) ||
        ts < static_cast<u64>(kRtcClockMinEpoch) ||
        ts > static_cast<u64>(kRtcClockMaxEpoch) ||
        tok_len[3] != kSha256HexLen) {
        fl::memset(&out, 0, sizeof(out));
        return false;
    }
    fl::memcpy(out.hmac_hex, tok_ptr[3], kSha256HexLen);
    out.hmac_hex[kSha256HexLen] = '\0';
    if (!isLowerHex(out.hmac_hex, kSha256HexLen)) {
        fl::memset(&out, 0, sizeof(out));
        return false;
    }
    out.size_hint = static_cast<u32>(sz);
    out.has_size_hint = true;
    out.timestamp = static_cast<i64>(ts);
    out.has_auth = true;
    return true;
}

size_t buildLanPrepareSigningInput(char* out, size_t out_cap,
                                   const LanPrepareRequest& req) FL_NO_EXCEPT {
    if (!out || out_cap == 0 || !req.has_auth ||
        !isValidToken(req.target, kMaxLanTargetLen) ||
        req.timestamp < kRtcClockMinEpoch ||
        req.timestamp > kRtcClockMaxEpoch) {
        if (out && out_cap > 0) {
            out[0] = '\0';
        }
        return 0;
    }
    size_t pos = 0;
    out[0] = '\0';
    if (!appendStr(out, out_cap, pos, "FLINK_PREPARE ") ||
        !appendStr(out, out_cap, pos, req.target) ||
        !appendStr(out, out_cap, pos, " ")) {
        out[0] = '\0';
        return 0;
    }
    if (req.has_size_hint) {
        if (!appendU64(out, out_cap, pos, static_cast<u64>(req.size_hint)) ||
            !appendStr(out, out_cap, pos, " ")) {
            out[0] = '\0';
            return 0;
        }
    }
    if (!appendU64(out, out_cap, pos, static_cast<u64>(req.timestamp))) {
        out[0] = '\0';
        return 0;
    }
    return pos;
}

bool constantTimeEqual(const char* a, const char* b, size_t len) FL_NO_EXCEPT {
    if (!a || !b) {
        return false;
    }
    u8 diff = 0;
    for (size_t i = 0; i < len; ++i) {
        diff |= static_cast<u8>(static_cast<u8>(a[i]) ^ static_cast<u8>(b[i]));
    }
    return diff == 0;
}

}  // namespace link
}  // namespace net
}  // namespace fl
