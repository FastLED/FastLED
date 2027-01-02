#pragma once

#include "fl/task/promise.h"
#include "fl/net/http/fetch_rules.h"
#include "fl/net/http/chunked_encoding.h"
#include "fl/net/http/fetch.h"  // Includes response class  // IWYU pragma: keep
#include "fl/stl/string.h"
#include "fl/stl/url.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "platforms/is_platform.h"
#ifdef FASTLED_HAS_NETWORKING
#include "platforms/stub/tls_stream.h" // ok platform headers // IWYU pragma: keep
#include "platforms/stub/host_resolver.h" // ok platform headers // IWYU pragma: keep
#endif


namespace fl {
namespace net {
namespace http {

namespace detail {
/// The HTTP/1.1 request FetchRequest sends: `options.method` (GET when
/// empty) on the request line, Host, the caller's headers, Content-Length for
/// a non-empty body, Connection: close, then the body. The caller's Host,
/// Connection, Content-Length and Transfer-Encoding are dropped: FetchRequest
/// owns those, and a second copy would duplicate or contradict the framing.
///
/// Returns false, leaving `out` untouched, when the method, path, host or any
/// header name or value contains CR or LF: those would let a caller inject
/// request lines or headers (CWE-93).
bool build_http_request(const RequestOptions& options, const fl::string& path,
                        const fl::string& host, fl::string* out) FL_NO_EXCEPT;
}  // namespace detail

/// @brief Non-blocking HTTP request state machine
///
/// Handles a single HTTP request using incremental state updates.
/// Designed to be pumped by fl::task::every_ms() for true async operation.
///
/// State progression:
///   DNS_LOOKUP -> CONNECTING -> TLS_HANDSHAKE (HTTPS) -> SENDING -> RECEIVING -> COMPLETED/FAILED
class FetchRequest {
public:
    enum State {
        DNS_LOOKUP,      ///< Resolving hostname on a host worker
        CONNECTING,      ///< Waiting for socket connection (non-blocking)
        TLS_HANDSHAKE,   ///< Verified TLS negotiation (HTTPS only)
        SENDING,         ///< Sending HTTP request (non-blocking)
        RECEIVING,       ///< Receiving HTTP response (non-blocking)
        COMPLETED,       ///< Successfully completed
        FAILED           ///< Error occurred
    };

    /// @brief Construct a new fetch request
    /// @param url URL to fetch
    /// @param opts Fetch options (method, headers, etc.)
    /// @param promise Promise to resolve when complete
    FetchRequest(const fl::string& url, const FetchOptions& opts, fl::task::Promise<Response> promise) FL_NO_EXCEPT;

    /// @brief Destructor - closes socket if still open
    ~FetchRequest() FL_NO_EXCEPT;

    /// @brief Pump the state machine (called by fl::task every update interval)
    ///
    /// Advances the request through its states. Safe to call repeatedly.
    /// Once done, subsequent calls are no-ops.
    void update() FL_NO_EXCEPT;

    /// @brief Check if request is complete (success or failure)
    bool is_done() const FL_NO_EXCEPT { return mState == COMPLETED || mState == FAILED; }

    /// @brief Get current state
    State get_state() const FL_NO_EXCEPT { return mState; }

private:
    State mState;
    fl::task::Promise<Response> mPromise;
    RequestOptions mOptions;  // method, headers and body to send

    // Parsed URL
    fl::url mParsedUrl;
    fl::string mHostname;
    int mPort;
    fl::string mPath;

    // Socket state
#ifdef FL_IS_WIN
    // Winsock's SOCKET is UINT_PTR. Holding it in an int truncated the handle
    // on 64-bit Windows and made the `< 0` failure check always false.
    using SocketHandle = fl::uptr;
#else
    using SocketHandle = int;
#endif
    SocketHandle mSocketFd;
#ifdef FASTLED_HAS_NETWORKING
    fl::platforms::HostResolver mResolver;
#endif

    // Send/receive buffers
    fl::string mRequestBuffer;
    fl::string mResponseBuffer;
    size_t mBytesSent;
    size_t mHeaderScan = 0;
    size_t mBodyStart = 0;
    size_t mBodyFed = 0;
    size_t mContentLength = 0;
    bool mHeadersParsed = false;
    bool mChunked = false;
    bool mHasLength = false;
    bool mNoBody = false;
    bool mFramingError = false;
    detail::FetchFraming mFraming;
    Response mResponse;
    ChunkedReader mChunkReader;
    fl::string mDecodedBody;

    // Timeouts
    u32 mRequestStartTime;
#ifdef FASTLED_HAS_NETWORKING
    fl::shared_ptr<fl::platforms::TlsStream> mTls;
#endif
    bool mHttps;

    // State handlers
    void handle_dns_lookup() FL_NO_EXCEPT;
    void handle_connecting() FL_NO_EXCEPT;
    void handle_tls_handshake() FL_NO_EXCEPT;
    bool finish_response(bool closed, bool clean) FL_NO_EXCEPT;
    void handle_sending() FL_NO_EXCEPT;
    void handle_receiving() FL_NO_EXCEPT;

    // Completion helpers
    void complete_success(const Response& resp) FL_NO_EXCEPT;
    void complete_error(const char* message) FL_NO_EXCEPT;

    // Utilities
    Response parse_http_response(const fl::string& raw) FL_NO_EXCEPT;
    void close_socket() FL_NO_EXCEPT;
};

} // namespace http
} // namespace net
} // namespace fl
