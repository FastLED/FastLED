#pragma once

#include "fl/net/http/fetch.h"
#include "fl/stl/url.h"

namespace fl { namespace net { namespace http { namespace detail {

inline bool header_equals(const fl::string& name, const char* expected) FL_NO_EXCEPT {
    size_t i = 0;
    for (; i < name.size() && expected[i]; ++i) {
        char a = name[i], b = expected[i];
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return false;
    }
    return i == name.size() && !expected[i];
}

inline bool has_line_break(const fl::string& value) FL_NO_EXCEPT {
    for (char c : value) if (c == '\r' || c == '\n' || c == '\0') return true;
    return false;
}

inline bool reserved_header(const fl::string& name) FL_NO_EXCEPT {
    return header_equals(name, "host") || header_equals(name, "connection") ||
           header_equals(name, "content-length") || header_equals(name, "transfer-encoding");
}

inline bool valid_request(const RequestOptions& opts, const fl::string& url) FL_NO_EXCEPT {
    if (!opts.headers_ok || has_line_break(url) || has_line_break(opts.method)) return false;
    for (const auto& h : opts.headers) {
        if (has_line_break(h.first) || has_line_break(h.second)) return false;
    }
    return true;
}

struct FetchUrl {
    fl::url parsed;
    fl::string host, path, address;
    bool https = true;
    int port = 443;
    const char* error = nullptr;

    explicit FetchUrl(const fl::string& input) FL_NO_EXCEPT : parsed(input) {
        if (has_line_break(input) || !parsed.isValid() || parsed.host().empty()) {
            error = "Invalid URL"; return;
        }
        fl::string scheme(parsed.scheme().data(), parsed.scheme().size());
        if (!header_equals(scheme, "http") && !header_equals(scheme, "https")) {
            error = "Unsupported URL scheme: expected http or https"; return;
        }
        // A colon before the first slash, without ://, denotes another scheme.
        // Retain scheme-less host:port, whose suffix is all decimal digits.
        if (input.find("://") == fl::string::npos) {
            size_t colon = input.find(':');
            if (colon != fl::string::npos && colon < input.find('/')) {
                size_t end = input.find('/', colon);
                if (end == fl::string::npos) end = input.size();
                for (size_t i = colon + 1; i < end; ++i) {
                    if (input[i] < '0' || input[i] > '9') { error = "Unsupported URL scheme"; return; }
                }
            }
        }
        https = header_equals(scheme, "https");
        host = fl::string(parsed.host().data(), parsed.host().size());
        port = parsed.port_str().empty() ? (https ? 443 : 80) : parsed.port();
        if (port <= 0 || port > 65535 || !parsed.userinfo().empty()) { error = "Invalid URL authority"; return; }
        auto p = parsed.path();
        path = p.empty() ? fl::string("/") : fl::string(p.data(), p.size());
        auto q = parsed.query();
        if (!q.empty()) path += "?" + fl::string(q.data(), q.size());
        address = https ? "https://" : "http://";
        address += fl::string(parsed.authority().data(), parsed.authority().size());
        address += path;
    }
    bool valid() const FL_NO_EXCEPT { return error == nullptr; }
};

inline const char* fetch_prerequisite(bool https, bool network, bool clock,
                                    bool bundle, bool dates) FL_NO_EXCEPT {
    if (!network) return "Network is not started or has no IP address";
    if (!https) return nullptr;
    if (!bundle) return "HTTPS requires the ESP certificate bundle";
    if (!dates) return "HTTPS requires mbedTLS certificate date checking";
    if (!clock) return "HTTPS requires a valid clock; synchronize time with WorldClock or Link first";
    return nullptr;
}

// Numeric values from ESP-IDF esp_tls_errors.h / esp_http_client.h and
// mbedTLS headers. ESP-TLS stores the mbedTLS code with its sign flipped: an
// ESP32-C6 reported +0x7f00 for "allocation failed". Accept either sign.
inline const char* esp_fetch_error(int transport, int tls, int flags) FL_NO_EXCEPT {
    // mbedTLS may combine a high-level error with a low-level MPI/ASN1 error.
    unsigned magnitude = tls < 0 ? 0u - static_cast<unsigned>(tls) : static_cast<unsigned>(tls);
    unsigned high = magnitude & ~0x7fu, low = magnitude & 0x7fu;
    if (transport == 0x101 || low == 0x10 || low == 0x6a ||
        high == 0x7f00 || high == 0x2880 || high == 0x3f80 ||
        high == 0x3400 || high == 0x4d80 || high == 0x6180 ||
        high == 0x1180 || high == 0x5180)
        return "HTTPS needs more free memory";
    if (transport == 0x8001 || magnitude == 0x0052) return "Host name not found";
    // 0x3000 is what the certificate bundle returns when no root matches.
    if (flags || magnitude == 0x2700 || magnitude == 0x3000) return "Certificate rejected";
    if (transport == 0x7008 || transport == 0x8008 ||
        magnitude == 0x0050 || magnitude == 0x7280 || magnitude == 0x7880)
        return "Connection lost";
    if (magnitude == 0x0044) return "Cannot connect";
    if (tls) return "TLS failure";
    if (transport == 0x7002 || transport == 0x8002 ||
        transport == 0x8004 || transport == 0x8006) return "Cannot connect";
    return "HTTP transport failed";
}

// Shared response framing rules. Observe every header before map insertion so
// duplicate fields cannot hide contradictory lengths or transfer codings.
struct FetchFraming {
    bool has_length = false, chunked = false;
    size_t length = 0;
    bool observe(const fl::string& name, const fl::string& value) FL_NO_EXCEPT {
        if (header_equals(name, "content-length")) {
            if (chunked || value.empty()) return false;
            size_t n = 0;
            for (char c : value) {
                if (c < '0' || c > '9' || n > (static_cast<size_t>(-1) - (c - '0')) / 10) return false;
                n = n * 10 + (c - '0');
            }
            if (has_length && n != length) return false;
            length = n; has_length = true;
        } else if (header_equals(name, "transfer-encoding")) {
            if (has_length || chunked || !header_equals(value, "chunked")) return false;
            chunked = true;
        }
        return true;
    }
};

} } } } // namespace fl::net::http::detail
