#pragma once

#include "fl/net/http/fetch.h"
#include "fl/stl/url.h"

namespace fl { namespace net { namespace http { namespace detail {

bool header_equals(const fl::string& name, const char* expected) FL_NO_EXCEPT;

bool has_line_break(const fl::string& value) FL_NO_EXCEPT;

bool reserved_header(const fl::string& name) FL_NO_EXCEPT;

bool valid_request(const RequestOptions& opts, const fl::string& url) FL_NO_EXCEPT;

struct FetchUrl {
    fl::url parsed;
    fl::string host, path, address;
    bool https = true;
    int port = 443;
    const char* error = nullptr;

    explicit FetchUrl(const fl::string& input) FL_NO_EXCEPT;
    bool valid() const FL_NO_EXCEPT;
};

const char* fetch_prerequisite(bool https, bool network, bool clock,
                                    bool bundle, bool dates) FL_NO_EXCEPT;

// Numeric values from ESP-IDF esp_tls_errors.h / esp_http_client.h and
// mbedTLS headers. ESP-TLS stores the mbedTLS code with its sign flipped: an
// ESP32-C6 reported +0x7f00 for "allocation failed". Accept either sign.
const char* esp_fetch_error(int transport, int tls, int flags) FL_NO_EXCEPT;

// Shared response framing rules. Observe every header before map insertion so
// duplicate fields cannot hide contradictory lengths or transfer codings.
struct FetchFraming {
    bool has_length = false, chunked = false;
    size_t length = 0;
    bool observe(const fl::string& name, const fl::string& value) FL_NO_EXCEPT;
};

} } } } // namespace fl::net::http::detail
