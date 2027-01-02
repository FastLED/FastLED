#pragma once

/// @file fl/net/json_unicode.h
/// @brief Decode the body of a JSON `\uXXXX` escape into UTF-8.

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace detail {

inline bool readJsonHex4(const char* s, u32& out) FL_NO_EXCEPT {
    out = 0u;
    for (int i = 0; i < 4; ++i) {
        const char c = s[i];
        u32 v = 0u;
        if (c >= '0' && c <= '9') {
            v = static_cast<u32>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
            v = static_cast<u32>(c - 'a' + 10);
        } else if (c >= 'A' && c <= 'F') {
            v = static_cast<u32>(c - 'A' + 10);
        } else {
            return false;
        }
        out = (out << 4) | v;
    }
    return true;
}

/// `s` points just past "\u" and `avail` is the input left. On success writes
/// 1..4 UTF-8 bytes and returns how many input characters were used (4, or 10
/// for a surrogate pair). Returns 0 for malformed input, U+0000 (it would cut a
/// C string short) and unpaired surrogates.
inline size_t decodeJsonUnicodeEscape(const char* s, size_t avail,
                                      char (&utf8)[4], size_t& len) FL_NO_EXCEPT {
    u32 cp = 0u;
    size_t used = 4u;
    if (avail < 4u || !readJsonHex4(s, cp)) return 0u;
    if (cp >= 0xD800u && cp <= 0xDBFFu) {
        u32 low = 0u;
        if (avail < 10u || s[4] != '\\' || s[5] != 'u' || !readJsonHex4(s + 6, low) ||
            low < 0xDC00u || low > 0xDFFFu) {
            return 0u;
        }
        cp = 0x10000u + ((cp - 0xD800u) << 10) + (low - 0xDC00u);
        used = 10u;
    } else if (cp == 0u || (cp >= 0xDC00u && cp <= 0xDFFFu)) {
        return 0u;
    }
    if (cp < 0x80u) {
        utf8[0] = static_cast<char>(cp);
        len = 1u;
        return used;
    }
    len = cp < 0x800u ? 2u : (cp < 0x10000u ? 3u : 4u);
    for (size_t i = len - 1u; i > 0u; --i) {
        utf8[i] = static_cast<char>(0x80u | (cp & 0x3Fu));
        cp >>= 6;
    }
    const u32 lead = len == 2u ? 0xC0u : (len == 3u ? 0xE0u : 0xF0u);
    utf8[0] = static_cast<char>(lead | cp);
    return used;
}

}  // namespace detail
}  // namespace net
}  // namespace fl
