#pragma once

#include "fl/net/http/fetch_request.h"
#include "fl/log/log.h"
#include "fl/stl/int.h"
#include "fl/net/http/chunked_encoding.h"

#ifdef FASTLED_HAS_NETWORKING


// Platform-specific socket includes
#ifdef FL_IS_WIN
    // Minimize Windows headers to avoid conflicts with Arduino types
    #ifndef WIN32_LEAN_AND_MEAN
        #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOGDI
        #define NOGDI  // Exclude GDI headers (prevents CRGB conflict)
    #endif
    #ifndef NOMINMAX
        #define NOMINMAX  // Exclude min/max macros
    #endif

    // Undef Arduino macros that conflict with Windows SDK headers
    #ifdef INPUT
        #undef INPUT
    #endif
    #ifdef OUTPUT
        #undef OUTPUT
    #endif

    // Prevent Windows from typedef'ing types that conflict with Arduino
    #define boolean _FL_BOOLEAN_WORKAROUND
    #define CRGB _FL_CRGB_WORKAROUND

    // IWYU pragma: begin_keep
    #include <winsock2.h>
    #include <ws2tcpip.h>
    // IWYU pragma: end_keep

    // Undefine workarounds
    #undef boolean
    #undef CRGB

    #define SOCKET_ERROR_WOULD_BLOCK WSAEWOULDBLOCK
    #define GET_SOCKET_ERROR() WSAGetLastError()
    #define CLOSE_SOCKET(s) closesocket(s)
#else
    // IWYU pragma: begin_keep
    #include <sys/socket.h>
    #include <sys/select.h>
    #include <sys/time.h>
    #include <netinet/in.h>
    #include <unistd.h>
    #include <fcntl.h>
    #include <errno.h>
#include "fl/stl/noexcept.h"
    // IWYU pragma: end_keep
    #define SOCKET_ERROR_WOULD_BLOCK EWOULDBLOCK
    #define GET_SOCKET_ERROR() errno
    #define CLOSE_SOCKET(s) close(s)
#endif

namespace fl {
namespace net {
namespace http {

namespace {

// The value socket() returns on failure: INVALID_SOCKET on Winsock, -1 on POSIX.
#ifdef FL_IS_WIN
constexpr fl::uptr kInvalidSocketHandle = static_cast<fl::uptr>(INVALID_SOCKET);
#else
constexpr int kInvalidSocketHandle = -1;
#endif

// ASCII case-insensitive equality; HTTP header names are case-insensitive.
bool header_name_equals(const fl::string& name, const char* reserved) FL_NO_EXCEPT {
    fl::size i = 0;
    for (; i < name.size() && reserved[i] != '\0'; ++i) {
        char a = name[i];
        char b = reserved[i];
        if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
        if (a != b) {
            return false;
        }
    }
    return i == name.size() && reserved[i] == '\0';
}

// Leading zeroes do not change a decimal Content-Length value.
bool same_content_length(const fl::string& a, const fl::string& b) FL_NO_EXCEPT {
    size_t first_a = 0;
    size_t first_b = 0;
    while (first_a + 1 < a.size() && a[first_a] == '0') ++first_a;
    while (first_b + 1 < b.size() && b[first_b] == '0') ++first_b;
    return fl::string_view(a.c_str() + first_a, a.size() - first_a) ==
           fl::string_view(b.c_str() + first_b, b.size() - first_b);
}

// CR or LF would end the current request line or header and let the rest of
// the field be read as a new one.
bool has_line_break(const fl::string& field) FL_NO_EXCEPT {
    for (fl::size i = 0; i < field.size(); ++i) {
        if (field[i] == '\r' || field[i] == '\n') {
            return true;
        }
    }
    return false;
}

// Headers FetchRequest writes itself: Host, Connection, and the body framing.
bool is_reserved_request_header(const fl::string& name) FL_NO_EXCEPT {
    return header_name_equals(name, "host") ||
           header_name_equals(name, "connection") ||
           header_name_equals(name, "content-length") ||
           header_name_equals(name, "transfer-encoding");
}

}  // namespace

namespace detail {

bool build_http_request(const RequestOptions& options, const fl::string& path,
                        const fl::string& host, fl::string* out) FL_NO_EXCEPT {
    if (!options.headers_ok) return false;
    if (has_line_break(options.method) || has_line_break(path) || has_line_break(host)) {
        return false;
    }
    for (const auto& header : options.headers) {
        if (has_line_break(header.first) || has_line_break(header.second)) {
            return false;
        }
    }
    fl::string request = options.method.empty() ? fl::string("GET") : options.method;
    request += " " + path + " HTTP/1.1\r\n";
    request += "Host: " + host + "\r\n";
    for (const auto& header : options.headers) {
        if (is_reserved_request_header(header.first)) {
            continue;
        }
        request += header.first + ": " + header.second + "\r\n";
    }
    if (!options.body.empty()) {
        request += "Content-Length: ";
        request.append(static_cast<u32>(options.body.size()));
        request += "\r\n";
    }
    request += "Connection: close\r\n\r\n";
    request += options.body;
    *out = request;
    return true;
}

}  // namespace detail


FetchRequest::FetchRequest(const fl::string& url, const FetchOptions& opts, fl::task::Promise<Response> prom) FL_NO_EXCEPT
    : mState(DNS_LOOKUP)
    , mPromise(prom)
    , mOptions(opts.options())
    , mParsedUrl(url)
    , mHostname()
    , mPort(80)
    , mPath("/")
    , mSocketFd(kInvalidSocketHandle)
    , mRequestBuffer()
    , mResponseBuffer()
    , mBytesSent(0)
    , mRequestStartTime(fl::millis())
    , mHttps(false)
{
    if (!mParsedUrl.isValid() || mParsedUrl.host().empty()) {
        complete_error("Invalid URL");
        return;
    }
    fl::string scheme(mParsedUrl.scheme().data(), mParsedUrl.scheme().size());
    if (!header_name_equals(scheme, "http") && !header_name_equals(scheme, "https")) {
        complete_error("Unsupported URL scheme: expected http or https");
        return;
    }
    mHttps = header_name_equals(scheme, "https");
    mHostname = fl::string(mParsedUrl.host().data(), mParsedUrl.host().size());
    mPort = mParsedUrl.port_str().empty() ? (mHttps ? 443 : 80) : mParsedUrl.port();
    fl::string_view p = mParsedUrl.path();
    mPath = p.empty() ? fl::string("/") : fl::string(p.data(), p.size());
    auto query = mParsedUrl.query();
    if (!query.empty()) mPath += "?" + fl::string(query.data(), query.size());
}

FetchRequest::~FetchRequest() FL_NO_EXCEPT {
    close_socket();
}

void FetchRequest::update() FL_NO_EXCEPT {
    if (!is_done() && fl::millis() - mRequestStartTime >= static_cast<u32>(mOptions.timeout_ms > 0 ? mOptions.timeout_ms : 5000)) {
        complete_error("Request timeout");
        return;
    }
    switch (mState) {
        case DNS_LOOKUP:
            handle_dns_lookup();
            break;
        case CONNECTING:
            handle_connecting();
            break;
        case TLS_HANDSHAKE:
            handle_tls_handshake();
            break;
        case SENDING:
            handle_sending();
            break;
        case RECEIVING:
            handle_receiving();
            break;
        case COMPLETED:
        case FAILED:
            // Done - no-op
            break;
    }
}

void FetchRequest::handle_dns_lookup() FL_NO_EXCEPT {
    if (!mResolver.started()) {
        mResolver.start(mHostname);
        return;
    }
    if (!mResolver.ready()) return;
    if (!mResolver.ok()) {
        complete_error("DNS lookup failed");
        return;
    }

    // Create socket
    mSocketFd = socket(AF_INET, SOCK_STREAM, 0);
    if (mSocketFd == kInvalidSocketHandle) {
        complete_error("Failed to create socket");
        return;
    }

#ifdef SO_NOSIGPIPE
    int no_sigpipe = 1;
    setsockopt(mSocketFd, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
    // Set non-blocking mode
#ifdef FL_IS_WIN
    u_long mode = 1;  // 1 = non-blocking
    if (ioctlsocket(mSocketFd, FIONBIO, &mode) != 0) {
        complete_error("Failed to make socket non-blocking"); return;
    }
#else
    int flags = fcntl(mSocketFd, F_GETFL, 0);
    if (flags < 0 || fcntl(mSocketFd, F_SETFL, flags | O_NONBLOCK) < 0) {
        complete_error("Failed to make socket non-blocking"); return;
    }
#endif

    // Initiate non-blocking connect
    sockaddr_in server_addr{};
    server_addr.sin_family = AF_INET;
    server_addr.sin_port = htons(static_cast<u16>(mPort));
    server_addr.sin_addr.s_addr = mResolver.address();

    FL_WARN("[FETCH] Waiting for connection to " << mHostname << ":" << mPort);

    connect(mSocketFd, (sockaddr*)&server_addr, sizeof(server_addr));
    // connect() returns immediately with EINPROGRESS/WSAEWOULDBLOCK (expected)

    mState = CONNECTING;
}

void FetchRequest::handle_connecting() FL_NO_EXCEPT {
    fd_set write_fds;
    FD_ZERO(&write_fds);
    FD_SET(mSocketFd, &write_fds);

    struct timeval timeout;
    timeout.tv_sec = 0;
    timeout.tv_usec = 0;  // Non-blocking check

    // nfds is ignored by Winsock and is the highest fd + 1 on POSIX.
    int result = select(static_cast<fl::i32>(mSocketFd + 1), nullptr, &write_fds, nullptr, &timeout);

    if (result > 0) {
        // Check for connection errors
        int sock_err = 0;
        socklen_t len = sizeof(sock_err);
        getsockopt(mSocketFd, SOL_SOCKET, SO_ERROR, (char*)&sock_err, &len);

        if (sock_err != 0) {
            complete_error("Connection failed");
            return;
        }

        // Connected! Build the HTTP request from the caller's options. This
        // used to hardcode a bare GET, so fetch_post() and custom headers and
        // bodies were silently dropped on native targets.
        fl::string host = mHostname;
        if (mPort != (mHttps ? 443 : 80)) host += ":" + fl::to_string(mPort);
        if (!detail::build_http_request(mOptions, mPath, host, &mRequestBuffer)) {
            complete_error("Invalid request: CR or LF in the method, path, host or a header");
            return;
        }

        mBytesSent = 0;
        if (mHttps) {
            mTls = fl::make_shared<fl::platforms::TlsStream>();
            if (!mTls) { complete_error("TLS allocation failed"); return; }
            mTls->begin(static_cast<fl::i32>(mSocketFd), mHostname);
            mState = TLS_HANDSHAKE;
        } else {
            mState = SENDING;
        }
    } else if (result < 0) {
        complete_error("select() failed during connection");
    }
}

void FetchRequest::handle_tls_handshake() FL_NO_EXCEPT {
    if (!mTls->ready()) return;
    if (!mTls->started()) { complete_error(mTls->error()); return; }
    int result = mTls->handshake();
    if (result == 1) mState = SENDING;
    else if (result != fl::platforms::TlsStream::Again) complete_error(mTls->error());
}

void FetchRequest::handle_sending() FL_NO_EXCEPT {
    ssize_t sent = mHttps ? mTls->write(fl::span<const char>(mRequestBuffer.c_str() + mBytesSent, mRequestBuffer.size() - mBytesSent)) : send(mSocketFd,
                        mRequestBuffer.c_str() + mBytesSent,
                        mRequestBuffer.size() - mBytesSent,
#ifdef MSG_NOSIGNAL
                        MSG_NOSIGNAL);
#else
                        0);
#endif

    if (sent > 0) {
        mBytesSent += sent;
        if (mBytesSent >= mRequestBuffer.size()) {
            FL_WARN("[FETCH] Waiting for HTTP response...");
            mState = RECEIVING;
        }
    } else if (sent < 0) {
        if (mHttps) {
            if (sent != fl::platforms::TlsStream::Again) complete_error(mTls->error());
            return;
        }
        int err = GET_SOCKET_ERROR();
        if (err != SOCKET_ERROR_WOULD_BLOCK) {
            complete_error("Send failed");
        }
        // EWOULDBLOCK: Try again on next update()
    }
}

void FetchRequest::handle_receiving() FL_NO_EXCEPT {
    char buffer[4096];
    ssize_t bytes = mHttps ? mTls->read(buffer) : recv(mSocketFd, buffer, sizeof(buffer), 0);
    if (bytes > 0) {
        mResponseBuffer.append(buffer, static_cast<size_t>(bytes));
        finish_response(false, false);
    } else if (mHttps) {
        if (bytes != fl::platforms::TlsStream::Again) finish_response(true, bytes == 0);
    } else if (bytes == 0) {
        finish_response(true, true);
    } else if (GET_SOCKET_ERROR() != SOCKET_ERROR_WOULD_BLOCK) {
        complete_error("Receive failed");
    }
}

bool FetchRequest::finish_response(bool closed, bool clean) FL_NO_EXCEPT {
    if (!mHeadersParsed) {
        size_t end = mResponseBuffer.find("\r\n\r\n", mHeaderScan);
        if (end == fl::string::npos) {
            mHeaderScan = mResponseBuffer.size() > 3 ? mResponseBuffer.size() - 3 : 0;
            if (closed) complete_error("Truncated HTTP headers");
            return false;
        }
        mBodyStart = end + 4;
        mResponse = parse_http_response(mResponseBuffer.substr(0, mBodyStart));
        if (mFramingError) { complete_error("Conflicting HTTP response framing"); return false; }
        mHeadersParsed = true;
        mNoBody = mOptions.method == "HEAD" || mResponse.status() == 204 || mResponse.status() == 304;
        auto transfer = mResponse.get_header("transfer-encoding");
        auto length = mResponse.get_header("content-length");
        if (!mNoBody && transfer.has_value()) {
            if (!header_name_equals(transfer.value(), "chunked")) {
                complete_error("Unsupported HTTP transfer encoding"); return false;
            }
            mChunked = true;
        } else if (!mNoBody && length.has_value()) {
            mHasLength = true;
            if (length.value().empty()) { complete_error("Invalid Content-Length"); return false; }
            for (char c : length.value()) {
                if (c < '0' || c > '9' || mContentLength > (static_cast<size_t>(-1) - 9) / 10) {
                    complete_error("Invalid Content-Length"); return false;
                }
                mContentLength = mContentLength * 10 + (c - '0');
            }
        }
    }
    size_t received = mResponseBuffer.size() - mBodyStart;
    bool complete = mNoBody;
    if (!mNoBody && mChunked) {
        const char* fresh = mResponseBuffer.c_str() + mBodyStart + mBodyFed;
        mChunkReader.feed(fl::span<const u8>(reinterpret_cast<const u8*>(fresh), received - mBodyFed)); // ok reinterpret cast: HTTP octets
        mBodyFed = received;
        if (mChunkReader.hasError()) { complete_error("Malformed chunked body"); return false; }
        while (mChunkReader.hasChunk()) {
            fl::vector<u8> chunk(mChunkReader.nextChunkSize());
            auto result = mChunkReader.readChunk(chunk);
            if (!result.hasData()) break;
            mDecodedBody.append(reinterpret_cast<const char*>(result.mData.data()), result.mData.size()); // ok reinterpret cast: decoded HTTP octets
        }
        complete = mChunkReader.isFinal();
    } else if (!mNoBody && mHasLength) {
        if (received > mContentLength) { complete_error("Invalid response body length"); return false; }
        complete = received == mContentLength;
    } else if (!mNoBody) {
        complete = closed && clean;
    }
    if (complete) {
        if (mChunked) mResponse.set_body(mDecodedBody);
        else if (!mNoBody) mResponse.set_body(mResponseBuffer.substr(mBodyStart));
        complete_success(mResponse);
        return true;
    }
    if (closed) complete_error("Truncated HTTPS/HTTP body or missing close_notify");
    return false;
}

Response FetchRequest::parse_http_response(const fl::string& raw) FL_NO_EXCEPT {
    const char* data = raw.c_str();
    const size_t len = raw.size();

    // Find end of headers (double CRLF)
    size_t header_end = raw.find("\r\n\r\n");
    if (header_end == fl::string::npos) {
        return Response(500, "Internal Server Error");
    }

    // Parse status line: "HTTP/1.1 200 OK\r\n"
    size_t first_space = raw.find(' ');
    size_t second_space = raw.find(' ', first_space + 1);
    if (first_space == fl::string::npos || second_space == fl::string::npos ||
        first_space >= header_end || second_space >= header_end) {
        return Response(500, "Internal Server Error");
    }

    // Strictly parse 3-digit HTTP status code (100..599) without overflow
    const size_t code_len = second_space - (first_space + 1);
    if (code_len != 3) {
        return Response(500, "Internal Server Error");
    }
    int status_code = 0;
    for (size_t i = first_space + 1; i < second_space; ++i) {
        if (data[i] < '0' || data[i] > '9') {
            return Response(500, "Internal Server Error");
        }
        status_code = status_code * 10 + (data[i] - '0');
    }
    if (status_code < 100 || status_code > 599) {
        return Response(500, "Internal Server Error");
    }

    // Status text ends at first \r\n
    size_t status_line_end = raw.find("\r\n");
    size_t st_len = (status_line_end != fl::string::npos ? status_line_end : header_end) - (second_space + 1);

    Response resp(status_code, fl::string(data + second_space + 1, st_len));
    resp.set_body(fl::string(data + header_end + 4, len - header_end - 4));

    // Parse response headers using indices into raw
    size_t pos = status_line_end + 2;  // Skip past status line CRLF
    while (pos < header_end) {
        size_t line_end = raw.find("\r\n", pos);
        if (line_end == fl::string::npos || line_end > header_end) {
            line_end = header_end;
        }

        // Find colon separator
        size_t colon = fl::string::npos;
        for (size_t i = pos; i < line_end; ++i) {
            if (data[i] == ':') {
                colon = i;
                break;
            }
        }

        if (colon != fl::string::npos) {
            // Build lowercase header name
            fl::string name(data + pos, colon - pos);
            for (size_t i = 0; i < name.size(); ++i) {
                if (name[i] >= 'A' && name[i] <= 'Z') {
                    name[i] += ('a' - 'A');
                }
            }

            // Remove optional whitespace before validating framing fields.
            size_t val_start = colon + 1;
            size_t val_end = line_end;
            while (val_start < val_end && (data[val_start] == ' ' || data[val_start] == '\t')) ++val_start;
            while (val_end > val_start && (data[val_end - 1] == ' ' || data[val_end - 1] == '\t')) --val_end;
            fl::string value(data + val_start, val_end - val_start);
            if (name == "content-length") {
                auto previous = resp.get_header(name);
                if ((previous.has_value() && !same_content_length(previous.value(), value)) || resp.get_header("transfer-encoding").has_value()) mFramingError = true;
            } else if (name == "transfer-encoding" && resp.get_header("content-length").has_value()) {
                mFramingError = true;
            }
            resp.set_header(name, value);
        }

        pos = line_end + 2;
    }

    return resp;
}

void FetchRequest::complete_success(const Response& resp) FL_NO_EXCEPT {
    close_socket();
    mState = COMPLETED;

    if (mPromise.valid() && !mPromise.is_completed()) {
        mPromise.complete_with_value(resp);
    }
}

void FetchRequest::complete_error(const char* message) FL_NO_EXCEPT {
    close_socket();
    mState = FAILED;

    if (mPromise.valid() && !mPromise.is_completed()) {
        mPromise.complete_with_error(fl::task::Error(message));
    }
}

void FetchRequest::close_socket() FL_NO_EXCEPT {
    mTls.reset();
    if (mSocketFd != kInvalidSocketHandle) {
        CLOSE_SOCKET(mSocketFd);
        mSocketFd = kInvalidSocketHandle;
    }
}

} // namespace http
} // namespace net
} // namespace fl

#endif // FASTLED_HAS_NETWORKING
