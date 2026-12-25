// IWYU pragma: private

/// @file fl/net/ble_wifi/protocol.cpp.hpp
/// @brief Allocation-free BLE Wi-Fi provisioning JSON parser, serializer,
///        scan deduplicator, and anti-brick credential transaction state machine.

#include "fl/net/ble_wifi/protocol.h"
#include "fl/stl/cstring.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace ble_wifi {

namespace {

inline bool isWs(char c) FL_NO_EXCEPT {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

inline int hexVal(char c) FL_NO_EXCEPT {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

inline void copyFixed(char* dst, size_t cap, const char* src) FL_NO_EXCEPT {
    if (!dst || cap == 0) return;
    if (dst == src) return;
    dst[0] = '\0';
    if (!src) return;
    const size_t n = fl::strlen(src);
    const size_t c = n < (cap - 1) ? n : (cap - 1);
    fl::memcpy(dst, src, c);
    dst[c] = '\0';
}

struct JsonCursor {
    const char* data;
    size_t len;
    size_t pos;

    void skipWs() FL_NO_EXCEPT {
        while (pos < len && isWs(data[pos])) {
            ++pos;
        }
    }

    bool eof() const FL_NO_EXCEPT { return pos >= len; }

    char peek() const FL_NO_EXCEPT { return pos < len ? data[pos] : '\0'; }

    /// Parse a JSON string into `out` (max `max_len` bytes, null-terminated).
    /// Fails if string exceeds `max_len` or contains ASCII control chars (< 0x20)
    /// when `reject_ctrl` is true.
    bool readString(char* out, size_t out_cap, size_t max_len,
                    bool reject_ctrl, size_t* out_len) FL_NO_EXCEPT {
        skipWs();
        if (eof() || data[pos] != '"') {
            return false;
        }
        ++pos;  // consume '"'
        size_t w = 0;
        while (pos < len) {
            char c = data[pos++];
            if (c == '"') {
                if (out && out_cap > 0) {
                    out[w] = '\0';
                }
                if (out_len) {
                    *out_len = w;
                }
                return true;
            }
            if (c == '\\') {
                if (pos >= len) return false;
                char esc = data[pos++];
                char decoded = 0;
                switch (esc) {
                    case '"': decoded = '"'; break;
                    case '\\': decoded = '\\'; break;
                    case '/': decoded = '/'; break;
                    case 'b': decoded = '\b'; break;
                    case 'f': decoded = '\f'; break;
                    case 'n': decoded = '\n'; break;
                    case 'r': decoded = '\r'; break;
                    case 't': decoded = '\t'; break;
                    case 'u': {
                        if (pos + 4 > len) return false;
                        int h0 = hexVal(data[pos]);
                        int h1 = hexVal(data[pos + 1]);
                        int h2 = hexVal(data[pos + 2]);
                        int h3 = hexVal(data[pos + 3]);
                        if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0) return false;
                        pos += 4;
                        u32 cp = static_cast<u32>((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                        if (cp > 0x7Fu) {
                            // Only ASCII \u00XX supported cleanly without UTF-8 expansion
                            return false;
                        }
                        decoded = static_cast<char>(cp);
                        break;
                    }
                    default:
                        return false;
                }
                c = decoded;
            }
            if (reject_ctrl && static_cast<u8>(c) < 0x20u) {
                return false;
            }
            if (out) {
                if (w >= max_len || w + 1 >= out_cap) {
                    return false;
                }
                out[w++] = c;
            } else {
                ++w;
            }
        }
        return false;  // unterminated string
    }

    bool skipValue(int depth) FL_NO_EXCEPT {
        if (depth > 8) return false;
        skipWs();
        if (eof()) return false;
        char c = data[pos];
        if (c == '"') {
            return readString(nullptr, 0, 1024, false, nullptr);
        }
        if (c == '{') {
            ++pos;
            skipWs();
            if (!eof() && data[pos] == '}') {
                ++pos;
                return true;
            }
            while (!eof()) {
                if (!readString(nullptr, 0, 128, false, nullptr)) return false;
                skipWs();
                if (eof() || data[pos] != ':') return false;
                ++pos;
                if (!skipValue(depth + 1)) return false;
                skipWs();
                if (eof()) return false;
                if (data[pos] == ',') {
                    ++pos;
                    continue;
                }
                if (data[pos] == '}') {
                    ++pos;
                    return true;
                }
                return false;
            }
            return false;
        }
        if (c == '[') {
            ++pos;
            skipWs();
            if (!eof() && data[pos] == ']') {
                ++pos;
                return true;
            }
            while (!eof()) {
                if (!skipValue(depth + 1)) return false;
                skipWs();
                if (eof()) return false;
                if (data[pos] == ',') {
                    ++pos;
                    continue;
                }
                if (data[pos] == ']') {
                    ++pos;
                    return true;
                }
                return false;
            }
            return false;
        }
        if (c == 't') {
            if (pos + 4 <= len && fl::memcmp(data + pos, "true", 4) == 0) {
                pos += 4;
                return true;
            }
            return false;
        }
        if (c == 'f') {
            if (pos + 5 <= len && fl::memcmp(data + pos, "false", 5) == 0) {
                pos += 5;
                return true;
            }
            return false;
        }
        if (c == 'n') {
            if (pos + 4 <= len && fl::memcmp(data + pos, "null", 4) == 0) {
                pos += 4;
                return true;
            }
            return false;
        }
        if (c == '-' || (c >= '0' && c <= '9')) {
            if (c == '-') ++pos;
            if (eof() || data[pos] < '0' || data[pos] > '9') return false;
            while (!eof() && data[pos] >= '0' && data[pos] <= '9') ++pos;
            if (!eof() && data[pos] == '.') {
                ++pos;
                if (eof() || data[pos] < '0' || data[pos] > '9') return false;
                while (!eof() && data[pos] >= '0' && data[pos] <= '9') ++pos;
            }
            if (!eof() && (data[pos] == 'e' || data[pos] == 'E')) {
                ++pos;
                if (!eof() && (data[pos] == '+' || data[pos] == '-')) ++pos;
                if (eof() || data[pos] < '0' || data[pos] > '9') return false;
                while (!eof() && data[pos] >= '0' && data[pos] <= '9') ++pos;
            }
            return true;
        }
        return false;
    }
};

struct JsonWriter {
    char* buf;
    size_t cap;
    size_t pos;
    bool overflowed;

    JsonWriter(char* b, size_t c) FL_NO_EXCEPT : buf(b), cap(c), pos(0), overflowed(false) {
        if (buf && cap > 0) {
            buf[0] = '\0';
        }
    }

    void putChar(char c) FL_NO_EXCEPT {
        if (!buf || cap == 0 || pos + 1 >= cap) {
            overflowed = true;
            return;
        }
        buf[pos++] = c;
        buf[pos] = '\0';
    }

    void putRaw(const char* s) FL_NO_EXCEPT {
        if (!s) return;
        while (*s) {
            putChar(*s++);
        }
    }

    void putInt(i32 v) FL_NO_EXCEPT {
        char tmp[16];
        size_t n = 0;
        u32 mag = 0;
        if (v < 0) {
            putChar('-');
            mag = static_cast<u32>(-(v + 1)) + 1u;
        } else {
            mag = static_cast<u32>(v);
        }
        if (mag == 0) {
            putChar('0');
            return;
        }
        while (mag > 0 && n < sizeof(tmp)) {
            tmp[n++] = static_cast<char>('0' + (mag % 10u));
            mag /= 10u;
        }
        while (n > 0) {
            putChar(tmp[--n]);
        }
    }

    void putJsonString(const char* s) FL_NO_EXCEPT {
        putChar('"');
        if (s) {
            while (*s) {
                const u8 c = static_cast<u8>(*s++);
                if (c == '"') {
                    putRaw("\\\"");
                } else if (c == '\\') {
                    putRaw("\\\\");
                } else if (c >= 0x20u && c <= 0x7Eu) {
                    putChar(static_cast<char>(c));
                } else if (c >= 0x80u) {
                    // Preserve UTF-8 bytes verbatim (e.g. non-ASCII SSIDs)
                    putChar(static_cast<char>(c));
                }
                // Drop control chars < 0x20 so JSON stays strictly valid
            }
        }
        putChar('"');
    }
};

inline bool isHardAuthDisconnect(u8 reason) FL_NO_EXCEPT {
    // 2=AUTH_EXPIRE, 15=4WAY_HANDSHAKE_TIMEOUT, 201=NO_AP_FOUND,
    // 202=AUTH_FAIL, 204=HANDSHAKE_TIMEOUT, 205=CONNECTION_FAIL
    return reason == 2u || reason == 15u || reason == 201u ||
           reason == 202u || reason == 204u || reason == 205u;
}

}  // namespace

bool parseConfigPayload(const char* body, size_t len, Credentials& out) FL_NO_EXCEPT {
    out = Credentials{};
    if (!body || len == 0 || len > 512u) {
        return false;
    }

    JsonCursor cur{body, len, 0};
    cur.skipWs();
    if (cur.eof() || cur.peek() != '{') {
        return false;
    }
    ++cur.pos;
    cur.skipWs();
    if (!cur.eof() && cur.peek() == '}') {
        return false;  // empty object lacks ssid
    }

    bool got_ssid = false;
    size_t ssid_len = 0;
    size_t pass_len = 0;

    auto fail = [&]() -> bool {
        out = Credentials{};
        return false;
    };

    while (!cur.eof()) {
        char key[32] = {};
        if (!cur.readString(key, sizeof(key), sizeof(key) - 1, true, nullptr)) {
            return fail();
        }
        cur.skipWs();
        if (cur.eof() || cur.peek() != ':') {
            return fail();
        }
        ++cur.pos;
        cur.skipWs();

        if (fl::strcmp(key, "ssid") == 0) {
            if (!cur.readString(out.mSsid, sizeof(out.mSsid), kMaxSsidLen, true, &ssid_len)) {
                return fail();
            }
            got_ssid = true;
        } else if (fl::strcmp(key, "pass") == 0 || fl::strcmp(key, "password") == 0) {
            if (!cur.readString(out.mPassword, sizeof(out.mPassword), kMaxPasswordLen, true,
                                &pass_len)) {
                return fail();
            }
            out.mHasPassword = (pass_len > 0u);
        } else {
            if (!cur.skipValue(0)) {
                return fail();
            }
        }

        cur.skipWs();
        if (cur.eof()) {
            return fail();
        }
        if (cur.peek() == ',') {
            ++cur.pos;
            continue;
        }
        if (cur.peek() == '}') {
            ++cur.pos;
            break;
        }
        return fail();
    }

    cur.skipWs();
    if (!cur.eof()) {
        return fail();  // trailing garbage
    }
    if (!got_ssid || ssid_len == 0u || ssid_len > kMaxSsidLen) {
        return fail();
    }
    return true;
}

ControlCmd parseControlPayload(const char* body, size_t len) FL_NO_EXCEPT {
    if (!body || len == 0 || len > 128u) {
        return ControlCmd::NONE;
    }

    size_t start = 0;
    size_t end = len;
    while (start < end && isWs(body[start])) ++start;
    while (end > start && isWs(body[end - 1])) --end;
    if (start >= end) {
        return ControlCmd::NONE;
    }

    const size_t tlen = end - start;
    auto matchToken = [](const char* s, size_t n) -> ControlCmd {
        if (n == 4 && fl::memcmp(s, "scan", 4) == 0) return ControlCmd::SCAN;
        if (n == 6 && fl::memcmp(s, "status", 6) == 0) return ControlCmd::STATUS;
        if (n == 9 && fl::memcmp(s, "reconnect", 9) == 0) return ControlCmd::RECONNECT;
        return ControlCmd::NONE;
    };

    if (body[start] != '{') {
        return matchToken(body + start, tlen);
    }

    JsonCursor cur{body + start, tlen, 1};
    cur.skipWs();
    if (!cur.eof() && cur.peek() == '}') {
        return ControlCmd::NONE;
    }

    ControlCmd result = ControlCmd::NONE;
    while (!cur.eof()) {
        char key[24] = {};
        if (!cur.readString(key, sizeof(key), sizeof(key) - 1, true, nullptr)) {
            return ControlCmd::NONE;
        }
        cur.skipWs();
        if (cur.eof() || cur.peek() != ':') {
            return ControlCmd::NONE;
        }
        ++cur.pos;
        cur.skipWs();

        if (fl::strcmp(key, "cmd") == 0) {
            char val[24] = {};
            size_t vlen = 0;
            if (!cur.readString(val, sizeof(val), sizeof(val) - 1, true, &vlen)) {
                return ControlCmd::NONE;
            }
            result = matchToken(val, vlen);
        } else {
            if (!cur.skipValue(0)) {
                return ControlCmd::NONE;
            }
        }

        cur.skipWs();
        if (cur.eof()) return ControlCmd::NONE;
        if (cur.peek() == ',') {
            ++cur.pos;
            continue;
        }
        if (cur.peek() == '}') {
            ++cur.pos;
            break;
        }
        return ControlCmd::NONE;
    }
    cur.skipWs();
    if (!cur.eof()) {
        return ControlCmd::NONE;
    }
    return result;
}

const char* statusToWireString(Status s) FL_NO_EXCEPT {
    switch (s) {
        case Status::IDLE: return "idle";
        case Status::ADVERTISING: return "disconnected";
        case Status::CONNECTED_BLE: return "disconnected";
        case Status::SCANNING: return "scanning";
        case Status::TESTING_WIFI: return "testing";
        case Status::WIFI_CONNECTED: return "connected";
        case Status::ROLLED_BACK: return "rolled_back";
        case Status::ERROR: return "failed";
    }
    return "idle";
}

const char* wifiReasonToError(u8 reason) FL_NO_EXCEPT {
    switch (reason) {
        case 201u: return "ap_not_found";
        case 15u: return "wrong_password";
        case 2u:
        case 3u:
        case 202u:
        case 205u: return "auth_fail";
        case 204u: return "handshake_timeout";
        default: return "connect_failed";
    }
}

size_t formatStatusJson(const Snapshot& snap, char* out, size_t cap) FL_NO_EXCEPT {
    if (!out || cap == 0) {
        return 0;
    }
    JsonWriter w(out, cap);
    w.putRaw("{\"state\":");
    w.putJsonString(statusToWireString(snap.mStatus));
    w.putRaw(",\"wifi\":");
    w.putChar(snap.mWifiConnected ? '1' : '0');
    w.putRaw(",\"ble\":");
    w.putChar(snap.mBleConnected ? '1' : '0');
    w.putRaw(",\"scan\":");
    w.putChar(snap.mScanning ? '1' : '0');
    w.putRaw(",\"rollback\":");
    w.putChar(snap.mRolledBack ? '1' : '0');
    w.putRaw(",\"rssi\":");
    w.putInt(static_cast<i32>(snap.mRssi));
    w.putRaw(",\"ssid\":");
    w.putJsonString(snap.mSsid);
    w.putRaw(",\"ip\":");
    w.putJsonString(snap.mIp);
    w.putRaw(",\"err\":");
    w.putJsonString(snap.mLastError);
    w.putChar('}');
    return w.pos;
}

size_t formatScanJson(bool scanning, fl::span<const ScanEntry> entries,
                      char* out, size_t cap) FL_NO_EXCEPT {
    if (!out || cap == 0) {
        return 0;
    }

    // Deduplicate by SSID keeping strongest RSSI, skip empty SSIDs
    ScanEntry unique[kMaxScanResults + 8u] = {};
    size_t ucount = 0;
    for (size_t i = 0; i < entries.size(); ++i) {
        if (entries[i].mSsid[0] == '\0') {
            continue;
        }
        bool found = false;
        for (size_t j = 0; j < ucount; ++j) {
            if (fl::strcmp(unique[j].mSsid, entries[i].mSsid) == 0) {
                if (entries[i].mRssi > unique[j].mRssi) {
                    unique[j].mRssi = entries[i].mRssi;
                    unique[j].mAuthMode = entries[i].mAuthMode;
                }
                found = true;
                break;
            }
        }
        if (!found && ucount < (sizeof(unique) / sizeof(unique[0]))) {
            unique[ucount++] = entries[i];
        }
    }

    // Insertion sort descending by RSSI
    for (size_t i = 1; i < ucount; ++i) {
        ScanEntry key = unique[i];
        size_t j = i;
        while (j > 0 && unique[j - 1].mRssi < key.mRssi) {
            unique[j] = unique[j - 1];
            --j;
        }
        unique[j] = key;
    }

    if (ucount > kMaxScanResults) {
        ucount = kMaxScanResults;
    }

    JsonWriter w(out, cap);
    w.putRaw("{\"scanning\":");
    w.putChar(scanning ? '1' : '0');
    w.putRaw(",\"nets\":[");

    for (size_t i = 0; i < ucount; ++i) {
        // Format candidate entry into small scratch first so we never emit a
        // truncated JSON array entry if the caller buffer is tight.
        char item[96] = {};
        JsonWriter iw(item, sizeof(item));
        if (i > 0) {
            iw.putChar(',');
        }
        iw.putRaw("{\"s\":");
        iw.putJsonString(unique[i].mSsid);
        iw.putRaw(",\"r\":");
        iw.putInt(static_cast<i32>(unique[i].mRssi));
        iw.putRaw(",\"a\":");
        iw.putInt(static_cast<i32>(unique[i].mAuthMode));
        iw.putChar('}');
        if (iw.overflowed || (w.pos + iw.pos + 3u >= cap)) {
            break;
        }
        w.putRaw(item);
    }

    w.putRaw("]}");
    return w.pos;
}

void CredentialTxn::begin(u32 now_ms, u32 timeout_ms, bool had_prev,
                          bool rollback_enabled) FL_NO_EXCEPT {
    mActive = true;
    mHadPrev = had_prev;
    mRollbackEnabled = rollback_enabled;
    mStartMs = now_ms;
    mTimeoutMs = timeout_ms > 0u ? timeout_ms : 15000u;
    mHardFailCount = 0u;
    mLastError[0] = '\0';
}

void CredentialTxn::cancel() FL_NO_EXCEPT {
    mActive = false;
    mHardFailCount = 0u;
}

TxnAction CredentialTxn::failWith(const char* err) FL_NO_EXCEPT {
    mActive = false;
    copyFixed(mLastError, sizeof(mLastError), err);
    return (mRollbackEnabled && mHadPrev) ? TxnAction::ROLLBACK_PREV
                                          : TxnAction::FAIL_NO_ROLLBACK;
}

TxnAction CredentialTxn::onGotIp() FL_NO_EXCEPT {
    if (!mActive) {
        return TxnAction::NONE;
    }
    mActive = false;
    mLastError[0] = '\0';
    return TxnAction::COMMIT_FLASH;
}

TxnAction CredentialTxn::onDisconnect(u8 reason) FL_NO_EXCEPT {
    if (!mActive) {
        return TxnAction::NONE;
    }
    if (isHardAuthDisconnect(reason)) {
        copyFixed(mLastError, sizeof(mLastError), wifiReasonToError(reason));
        ++mHardFailCount;
        // Tolerate 1 disconnect (e.g. from tearing down previous STA link);
        // fail fast on the 2nd hard auth/AP-not-found disconnect.
        if (mHardFailCount >= 2u) {
            return failWith(mLastError);
        }
    }
    return TxnAction::NONE;
}

TxnAction CredentialTxn::poll(u32 now_ms) FL_NO_EXCEPT {
    if (!mActive) {
        return TxnAction::NONE;
    }
    const u32 elapsed = now_ms - mStartMs;
    if (elapsed >= mTimeoutMs) {
        const char* err = (mLastError[0] != '\0') ? mLastError : "timeout";
        return failWith(err);
    }
    return TxnAction::NONE;
}

}  // namespace ble_wifi
}  // namespace net
}  // namespace fl
