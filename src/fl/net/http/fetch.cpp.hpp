// UNITY_BUILD_EXCLUDE(compiled separately by fl/build/fl.net.http.fetch.cpp)
#include "fl/net/http/fetch.h"
#include "fl/stl/move.h"
#include "fl/stl/singleton.h"
#include "fl/system/engine_events.h"
#include "fl/task/executor.h"
#include "fl/stl/unique_ptr.h"  // For make_unique
#include "fl/task/task.h"  // For fl::task::every_ms
#include "fl/net/rpc_scheduler.h"  // For fl::net::RpcScheduler
#include "platforms/esp/32/esp_fetch_backend.h" // ok platform headers  // IWYU pragma: keep
#include "fl/net/http/certificate_dates.h"
#include "fl/net/http/fetch_rules.h"
#include "fl/net/http/fetch_worker.h"
#include "platforms/esp/32/fetch/esp_fetch_rules.h" // ok platform headers  // IWYU pragma: keep
#include "fl/net/http/fetch_request.h"  // For fl::net::http::FetchRequest

// IWYU pragma: begin_keep
#ifdef FL_IS_WASM
#include <emscripten.h>
#include <emscripten/val.h>
#endif
// IWYU pragma: end_keep

// Include WASM-specific implementation
// IWYU pragma: begin_keep
#include "platforms/wasm/js_fetch.h"  // ok platform headers
#include "fl/stl/compiler_control.h"  // IWYU pragma: keep - FL_UNUSED
// IWYU pragma: end_keep

// Native networking includes
#if defined(FASTLED_HAS_NETWORKING) && !defined(FL_IS_WASM)
#include "fl/stl/cstdlib.h"  // for atoi
#include "fl/stl/int.h"  // for u16

#ifdef FL_IS_WIN
    #include "platforms/win/socket_win.h"  // ok platform headers  // IWYU pragma: keep
#else
    #include "platforms/posix/socket_posix.h"  // ok platform headers  // IWYU pragma: keep
    #include <fcntl.h>  // ok platform headers (for O_NONBLOCK flag)  // IWYU pragma: keep
#include "fl/stl/noexcept.h"
#endif
#endif


namespace fl { namespace net { namespace http { namespace detail {

bool certificate_time_valid(const CertificateTime& value) FL_NO_EXCEPT {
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
int certificate_time_compare(const CertificateTime& a, const CertificateTime& b) FL_NO_EXCEPT {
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
bool certificate_dates_valid(const CertificateTime& from, const CertificateTime& to,
                                    const CertificateTime& now) FL_NO_EXCEPT {
    return certificate_time_valid(from) && certificate_time_valid(to) && certificate_time_valid(now) &&
        certificate_time_compare(from, to) <= 0 && certificate_time_compare(from, now) <= 0 &&
        certificate_time_compare(now, to) <= 0;
}

} } } } // namespace fl::net::http::detail

namespace fl { namespace net { namespace http { namespace detail {

bool header_equals(const fl::string& name, const char* expected) FL_NO_EXCEPT {
    size_t i = 0;
    for (; i < name.size() && expected[i]; ++i) {
        char a = name[i], b = expected[i];
        if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
        if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
        if (a != b) return false;
    }
    return i == name.size() && !expected[i];
}

bool has_line_break(const fl::string& value) FL_NO_EXCEPT {
    for (char c : value) if (c == '\r' || c == '\n' || c == '\0') return true;
    return false;
}

bool reserved_header(const fl::string& name) FL_NO_EXCEPT {
    return header_equals(name, "host") || header_equals(name, "connection") ||
           header_equals(name, "content-length") || header_equals(name, "transfer-encoding");
}

bool valid_request(const RequestOptions& opts, const fl::string& url) FL_NO_EXCEPT {
    if (!opts.headers_ok || has_line_break(url) || has_line_break(opts.method)) return false;
    for (const auto& h : opts.headers) {
        if (has_line_break(h.first) || has_line_break(h.second)) return false;
    }
    return true;
}

FetchUrl::FetchUrl(const fl::string& input) FL_NO_EXCEPT : parsed(input)  {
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
        size_t end = input.size();
        for (size_t i = 0; i < input.size(); ++i) {
            if (input[i] == '/' || input[i] == '?' || input[i] == '#') { end = i; break; }
        }
        if (colon != fl::string::npos && colon < end) {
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

bool FetchUrl::valid() const FL_NO_EXCEPT { return error == nullptr; }

bool FetchFraming::observe(const fl::string& name, const fl::string& value) FL_NO_EXCEPT {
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


const char* fetch_prerequisite(bool https, bool network, bool clock,
                                    bool bundle, bool dates) FL_NO_EXCEPT {
    if (!network) return "Network is not started or has no IP address";
    if (!https) return nullptr;
    if (!bundle) return "HTTPS requires the ESP certificate bundle";
    if (!dates) return "HTTPS requires mbedTLS certificate date checking";
    if (!clock) return "HTTPS requires a valid clock; synchronize time with WorldClock or Link first";
    return nullptr;
}

const char* esp_fetch_error(int transport, int tls, int flags) FL_NO_EXCEPT {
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

} } } } // namespace fl::net::http::detail

namespace fl { namespace net { namespace http { namespace detail {

int FetchAdmission::acquire() FL_NO_EXCEPT {
    for (int i = 0; i < 2; ++i) {
        if (!occupied[i]) { occupied[i] = true; return i; }
    }
    return -1;
}

void FetchAdmission::release(int index) FL_NO_EXCEPT {
    if (index >= 0 && index < 2) occupied[index] = false;
}

FetchWorker::FetchWorker(u32 now, int ms) FL_NO_EXCEPT
        : start(now), timeout(ms > 0 ? static_cast<u32>(ms) : 5000) {}

bool FetchWorker::expired(u32 now) const FL_NO_EXCEPT { return now - start >= timeout; }

void FetchWorker::cancel() FL_NO_EXCEPT { cancelled.store(true); }

bool FetchWorker::fail(const char* message) FL_NO_EXCEPT { if (!error) error = message; return false; }

bool FetchWorker::header(const fl::string& name, const fl::string& value) FL_NO_EXCEPT {
    if (error) return false;
    if (name.empty() || has_line_break(name) || has_line_break(value)) return fail("Invalid response header");
    // Count every received field, including duplicates, not just map entries.
    const size_t remaining = kHeaderLimit - header_bytes;
    if (name.size() > remaining || value.size() > remaining - name.size() ||
        remaining - name.size() - value.size() < 4) return fail("Response exceeds 16 KiB header limit");
    header_bytes += name.size() + value.size() + 4;
    if (!framing.observe(name, value)) return fail("Conflicting HTTP response framing");
    fl::string lower(name);
    if (lower.size() != name.size()) return fail("Response header allocation failed");
    for (size_t i = 0; i < lower.size(); ++i) {
        if (lower[i] >= 'A' && lower[i] <= 'Z') lower[i] += 'a' - 'A';
    }
    if (!response.try_set_header(lower, value)) return fail("Response header allocation failed");
    auto stored = response.get_header(lower);
    if (!stored.has_value() || stored.value() != value) return fail("Response header allocation failed");
    return true;
}

bool FetchWorker::check_body_length(int status) FL_NO_EXCEPT {
    if (!head && status != 204 && status != 304 && framing.has_length && framing.length > kBodyLimit)
        return fail("Response exceeds 64 KiB body limit");
    return error == nullptr;
}

bool FetchWorker::append(fl::span<const char> data) FL_NO_EXCEPT {
    const size_t count = data.size();
    if (error) return false;
    if (cancelled.load()) return fail("Request cancelled");
    if (count > kBodyLimit - body.size()) return fail("Response exceeds 64 KiB body limit");
    size_t expected = body.size() + count;
    body.append(data.data(), count);
    if (body.size() != expected) return fail("Response body allocation failed");
    return true;
}

void FetchWorker::finish_transport(int status, bool complete, const char* transport_error, u32 now) FL_NO_EXCEPT {
    bool no_body = head || status == 204 || status == 304;
    // Preserve callback errors, then transport diagnostics. Framing is
    // meaningful only after successful transport and a received status line.
    if (transport_error) fail(transport_error);
    else if (status <= 0) fail("Missing HTTP status");
    else if (!no_body && !framing.has_length && !framing.chunked)
        fail("Response requires Content-Length or chunked framing");
    finish(status, complete, now);
}

void FetchWorker::finish(int status, bool complete, u32 now) FL_NO_EXCEPT {
    bool no_body = head || status == 204 || status == 304;
    check_body_length(status);
    if (!error && (!complete || (!no_body && framing.has_length && body.size() != framing.length)))
        fail("Truncated HTTP response");
    if (!error && cancelled.load()) fail("Request cancelled");
    if (expired(now)) error = "Request timeout";
    response.set_status(status);
    response.set_status_text(Response(status).status_text());
    if (!error && !no_body) response.set_body(fl::move(body));
    done.store(true);
}

bool FetchWorker::deliver(fl::task::Promise<Response>& promise, u32 now) FL_NO_EXCEPT {
    const bool completed = done.load();
    if (!completed && expired(now)) {
        cancel();
        promise.complete_with_error(fl::task::Error("Request timeout"));
        return true;
    }
    if (!completed) return false;
    if (error) promise.complete_with_error(fl::task::Error(error));
    else promise.complete_with_value(fl::move(response));
    return true;
}

bool FetchWorker::poll(fl::task::Promise<Response>& promise, u32 now) FL_NO_EXCEPT {
    // Read exited before done. In the other order the worker can set both
    // between the two reads, and the result would never be delivered.
    const bool gone = exited.load();
    if (!promise.is_completed()) deliver(promise, now);
    return gone;
}

} } } } // namespace fl::net::http::detail

namespace fl {
namespace net {
namespace http {

void Response::set_body(fl::string&& body) FL_NO_EXCEPT {
    mBody = fl::move(body);
}

bool Response::try_set_header(const fl::string& name, const fl::string& value) FL_NO_EXCEPT {
    fl::string copy(value);
    if (copy.size() != value.size()) return false;
    return mHeaders.try_set(name, fl::move(copy));
}

static bool store_header(RequestOptions& options, const fl::string& name,
                         const fl::string& value) FL_NO_EXCEPT {
    fl::string key(name);
    fl::string staged(value);
    if (!key.c_str() || !staged.c_str() || key.size() != name.size() ||
        staged.size() != value.size()) return false;
    return options.headers.try_set(key, fl::move(staged));
}

FetchOptions& FetchOptions::header(const fl::string& name, const fl::string& value) FL_NO_EXCEPT {
    if (!store_header(mOptions, name, value)) mOptions.headers_ok = false;
    return *this;
}

RequestOptions::RequestOptions(const RequestOptions& other) FL_NO_EXCEPT
    : method(other.method), body(other.body), timeout_ms(other.timeout_ms),
      headers_ok(other.headers_ok) {
    if (method.size() != other.method.size() || body.size() != other.body.size()) headers_ok = false;
    // Copy actual entries. A refused tree clone may report the source size.
    for (const auto& item : other.headers) {
        if (!store_header(*this, item.first, item.second)) {
            headers_ok = false;
            return;
        }
    }
    if (headers.size() != other.headers.size()) headers_ok = false;
}

RequestOptions& RequestOptions::operator=(const RequestOptions& other) FL_NO_EXCEPT {
    if (this != &other) *this = RequestOptions(other);
    return *this;
}

static fl::task::Promise<Response> rejected_headers() FL_NO_EXCEPT {
    auto promise = fl::task::Promise<Response>::create();
    promise.complete_with_error(fl::task::Error("Request header allocation failed"));
    return promise;
}

#ifdef FL_IS_WASM
// ========== WASM Implementation using JavaScript fetch ==========



// Promise storage moved to FetchManager singleton

// Use existing WASM fetch infrastructure
void fetch(const fl::string& url, const FetchCallback& callback) FL_NO_EXCEPT {
    // Use the existing WASM fetch implementation - no conversion needed since both use fl::response
    ::fl::wasm_fetch.get(url).response(callback);
}

// Internal helper to execute a fetch request and return a promise
fl::task::Promise<Response> execute_fetch_request(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    if (!request.options().headers_ok) return rejected_headers();
    // Create a promise for this request
    auto promise = fl::task::Promise<Response>::create();
    
    // Register with fetch manager to ensure it's tracked
    FetchManager::instance().register_promise(promise);
    
    // Get the actual URL to use (use request URL if provided, otherwise use parameter URL)
    fl::string fetch_url = request.url().empty() ? url : request.url();
    
    // Convert our request to the existing WASM fetch system
    auto wasm_request = ::fl::WasmFetchRequest(fetch_url);
    
    // Use lambda that captures the promise directly (shared_ptr is safe to copy)
    // Make the lambda mutable so we can call non-const methods on the captured promise
    wasm_request.response([promise](const Response& resp) mutable FL_NO_EXCEPT {
        // Complete the promise directly - no need for double storage
        if (promise.valid()) {
            promise.complete_with_value(resp);
        }
    });
    
    return promise;
}



#elif defined(FASTLED_HAS_NETWORKING)
// ========== Native Socket Implementation (POSIX/Windows) ==========

#ifdef FL_IS_WIN
    #define SOCKET_ERROR_WOULD_BLOCK WSAEWOULDBLOCK
    #define SOCKET_ERROR_IN_PROGRESS WSAEINPROGRESS
#else
    #define SOCKET_ERROR_WOULD_BLOCK EWOULDBLOCK
    #define SOCKET_ERROR_IN_PROGRESS EINPROGRESS
#endif

void fetch(const fl::string& url, const FetchCallback& callback) FL_NO_EXCEPT {
    // Use async execute_fetch_request and attach callback to promise
    execute_fetch_request(url, FetchOptions(url))
        .then([callback](const Response& resp) FL_NO_EXCEPT {
            callback(resp);
        })
        .catch_([callback](const fl::task::Error& err) FL_NO_EXCEPT {
            // On error, return 500 response
            Response resp(500, "Internal Server Error");
            resp.set_body(err.message);
            callback(resp);
        });
}

// Internal helper to execute a fetch request and return a promise
fl::task::Promise<Response> execute_fetch_request(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    if (!request.options().headers_ok) return rejected_headers();
    // Create promise for this request
    auto promise = fl::task::Promise<Response>::create();

    // Register promise with FetchManager for tracking
    FetchManager::instance().register_promise(promise);

    // Create shared FetchRequest (managed by task lambda)
    auto fetch_req = fl::make_shared<FetchRequest>(url, request, promise);

    // Create self-canceling task (stored in shared_ptr for lambda capture)
    auto task_ptr = fl::make_shared<fl::task::Handle>();

    *task_ptr = fl::task::every_ms(1)  // Update every 1ms
        .then([fetch_req, task_ptr]() FL_NO_EXCEPT {
            // Pump the fetch state machine
            fetch_req->update();

            // Self-cancel when done
            if (fetch_req->is_done()) {
                task_ptr->cancel();
            }
        })
        .catch_([promise](const fl::task::Error& e) mutable FL_NO_EXCEPT {
            // Task error - reject promise if not already completed
            if (promise.valid() && !promise.is_completed()) {
                promise.complete_with_error(e);
            }
        });

    // Add to scheduler
    fl::task::Scheduler::instance().add_task(*task_ptr);

    return promise;
}

#elif defined(FL_FETCH_HAS_ESP_BACKEND)
using SelectedFetchBackend = fl::platforms::EspFetchBackend;

fl::task::Promise<Response> execute_fetch_request(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    if (!request.options().headers_ok) return rejected_headers();
    auto promise = SelectedFetchBackend::start(request.url().empty() ? url : request.url(), request);
    FetchManager::instance().register_promise(promise);
    return promise;
}

void fetch(const fl::string& url, const FetchCallback& callback) FL_NO_EXCEPT {
    execute_fetch_request(url, FetchOptions(url))
        .then([callback](const Response& response) FL_NO_EXCEPT { callback(response); })
        .catch_([callback](const fl::task::Error& error) FL_NO_EXCEPT {
            Response response(500);
            response.set_body(error.message);
            callback(response);
        });
}

#else
// ========== True Stub Implementation (no networking) ==========

void fetch(const fl::string& url, const FetchCallback& callback) FL_NO_EXCEPT {
    (void)url;
    Response resp(501, "Not Implemented");
    resp.set_text("HTTP fetch not supported on this platform");
    callback(resp);
}

fl::task::Promise<Response> execute_fetch_request(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    if (!request.options().headers_ok) return rejected_headers();
    FL_UNUSED(request);
    FL_UNUSED(url);  // only consumed by FL_WARN, a no-op on small platforms
    FL_WARN("HTTP fetch is not supported on this platform. URL: " << url);
    Response error_response(501, "Not Implemented");
    error_response.set_body("HTTP fetch is not available on this platform.");
    return fl::task::Promise<Response>::resolve(error_response);
}

#endif

// ========== Engine Events Integration ==========



// ========== Promise-Based API Implementation ==========

class FetchEngineListener : public EngineEvents::Listener {
public:
    FetchEngineListener() FL_NO_EXCEPT {
        EngineEvents::addListener(this);
    };
    ~FetchEngineListener() FL_NO_EXCEPT override {
        // Listener base class automatically removes itself
        EngineEvents::removeListener(this);
    }

    void onEndFrame() FL_NO_EXCEPT override {
        // Update all async tasks (fetch, timers, etc.) at the end of each frame
        fl::task::run(0);
    }
};

FetchManager& FetchManager::instance() FL_NO_EXCEPT {
    return fl::Singleton<FetchManager>::instance();
}

void FetchManager::register_promise(const fl::task::Promise<Response>& promise) FL_NO_EXCEPT {
    // Auto-register with async system and engine listener on first promise
    if (mActivePromises.empty()) {
        task::Executor::instance().register_runner(this);
        
        if (!mEngineListener) {
            mEngineListener = fl::make_unique<FetchEngineListener>();
            EngineEvents::addListener(mEngineListener.get());
        }
    }
    
    mActivePromises.push_back(promise);
}

void FetchManager::update() FL_NO_EXCEPT {
    // Update all active promises first
    for (auto& promise : mActivePromises) {
        if (promise.valid()) {
            promise.update();
        }
    }
    
    // Then clean up completed/invalid promises in a separate pass
    cleanup_completed_promises();
    
    // Auto-unregister from async system when no more promises
    if (!has_active_tasks()) {
        task::Executor::instance().unregister_runner(this);
        
        if (mEngineListener) {
            EngineEvents::removeListener(mEngineListener.get());
            mEngineListener.reset();
        }
    }
}

bool FetchManager::has_active_tasks() const FL_NO_EXCEPT {
    return !mActivePromises.empty();
}

size_t FetchManager::active_task_count() const FL_NO_EXCEPT {
    return mActivePromises.size();
}

fl::size FetchManager::active_requests() const FL_NO_EXCEPT {
    return mActivePromises.size();
}

void FetchManager::cleanup_completed_promises() FL_NO_EXCEPT {
    // Rebuild vector without completed promises
    fl::vector<fl::task::Promise<Response>> active_promises;
    for (const auto& promise : mActivePromises) {
        if (promise.valid() && !promise.is_completed()) {
            active_promises.push_back(promise);
        }
    }
    mActivePromises = fl::move(active_promises);
}

// WASM promise management methods removed - no longer needed
// Promises are now handled directly via shared_ptr capture in callbacks

// ========== Public API Functions ==========

fl::task::Promise<Response> fetch_get(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    // Create a new request with GET method
    FetchOptions get_request(url, RequestOptions("GET"));
    
    // Apply any additional options from the provided request
    const auto& opts = request.options();
    if (!opts.headers_ok) return rejected_headers();
    get_request.timeout(opts.timeout_ms);
    for (const auto& header : opts.headers) {
        get_request.header(header.first, header.second);
    }
    if (!opts.body.empty()) {
        get_request.body(opts.body);
    }
    
    return execute_fetch_request(url, get_request);
}

fl::task::Promise<Response> fetch_post(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    // Create a new request with POST method
    FetchOptions post_request(url, RequestOptions("POST"));
    
    // Apply any additional options from the provided request
    const auto& opts = request.options();
    if (!opts.headers_ok) return rejected_headers();
    post_request.timeout(opts.timeout_ms);
    for (const auto& header : opts.headers) {
        post_request.header(header.first, header.second);
    }
    if (!opts.body.empty()) {
        post_request.body(opts.body);
    }
    
    return execute_fetch_request(url, post_request);
}

fl::task::Promise<Response> fetch_put(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    // Create a new request with PUT method
    FetchOptions put_request(url, RequestOptions("PUT"));
    
    // Apply any additional options from the provided request
    const auto& opts = request.options();
    if (!opts.headers_ok) return rejected_headers();
    put_request.timeout(opts.timeout_ms);
    for (const auto& header : opts.headers) {
        put_request.header(header.first, header.second);
    }
    if (!opts.body.empty()) {
        put_request.body(opts.body);
    }
    
    return execute_fetch_request(url, put_request);
}

fl::task::Promise<Response> fetch_delete(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    // Create a new request with DELETE method
    FetchOptions delete_request(url, RequestOptions("DELETE"));
    
    // Apply any additional options from the provided request
    const auto& opts = request.options();
    if (!opts.headers_ok) return rejected_headers();
    delete_request.timeout(opts.timeout_ms);
    for (const auto& header : opts.headers) {
        delete_request.header(header.first, header.second);
    }
    if (!opts.body.empty()) {
        delete_request.body(opts.body);
    }
    
    return execute_fetch_request(url, delete_request);
}

fl::task::Promise<Response> fetch_head(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    // Create a new request with HEAD method
    FetchOptions head_request(url, RequestOptions("HEAD"));
    
    // Apply any additional options from the provided request
    const auto& opts = request.options();
    if (!opts.headers_ok) return rejected_headers();
    head_request.timeout(opts.timeout_ms);
    for (const auto& header : opts.headers) {
        head_request.header(header.first, header.second);
    }
    if (!opts.body.empty()) {
        head_request.body(opts.body);
    }
    
    return execute_fetch_request(url, head_request);
}

fl::task::Promise<Response> fetch_http_options(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    // Create a new request with OPTIONS method
    FetchOptions options_request(url, RequestOptions("OPTIONS"));
    
    // Apply any additional options from the provided request
    const auto& opts = request.options();
    if (!opts.headers_ok) return rejected_headers();
    options_request.timeout(opts.timeout_ms);
    for (const auto& header : opts.headers) {
        options_request.header(header.first, header.second);
    }
    if (!opts.body.empty()) {
        options_request.body(opts.body);
    }
    
    return execute_fetch_request(url, options_request);
}

fl::task::Promise<Response> fetch_patch(const fl::string& url, const FetchOptions& request) FL_NO_EXCEPT {
    // Create a new request with PATCH method
    FetchOptions patch_request(url, RequestOptions("PATCH"));
    
    // Apply any additional options from the provided request
    const auto& opts = request.options();
    if (!opts.headers_ok) return rejected_headers();
    patch_request.timeout(opts.timeout_ms);
    for (const auto& header : opts.headers) {
        patch_request.header(header.first, header.second);
    }
    if (!opts.body.empty()) {
        patch_request.body(opts.body);
    }
    
    return execute_fetch_request(url, patch_request);
}

fl::task::Promise<Response> fetch_request(const fl::string& url, const RequestOptions& options) FL_NO_EXCEPT {
    // Create a FetchOptions with the provided options
    FetchOptions request(url, options);
    
    // Use the helper function to execute the request
    return execute_fetch_request(url, request);
}

void fetch_update() FL_NO_EXCEPT {
    // Legacy function - use fl::task::run() for new code
    // This provides backwards compatibility for existing code
    fl::task::run(0);
}

fl::size fetch_active_requests() FL_NO_EXCEPT {
    return FetchManager::instance().active_requests();
}

// ========== Response Class Method Implementations ==========

fl::json Response::json() const FL_NO_EXCEPT {
    if (!mJsonParsed) {
        if (is_json() || mBody.find("{") != fl::string::npos || mBody.find("[") != fl::string::npos) {
            mCachedJson = parse_json_body();
        } else {
            FL_WARN("Response is not JSON: " << mBody);
            mCachedJson = fl::json(nullptr);  // Not JSON content
        }
        mJsonParsed = true;
    }
    
    return mCachedJson.has_value() ? *mCachedJson : fl::json(nullptr);
}

} // namespace http
} // namespace net
} // namespace fl

namespace fl { namespace platforms { namespace detail {

bool esp_fetch_read_retry(int received, int error, int again,
                                 int would_block, int timed_out) FL_NO_EXCEPT {
    return received == -again || error == would_block || error == timed_out ||
        (received == 0 && error == 0);
}

size_t esp_fetch_tx_size(const fl::net::http::RequestOptions& options,
                               const fl::net::http::detail::FetchUrl& url) FL_NO_EXCEPT {
    constexpr size_t limit = 16 * 1024;
    if (options.method.size() > limit || url.path.size() > limit || url.host.size() > limit) return 0;
    size_t line = (options.method.empty() ? 3 : options.method.size()) + url.path.size() + 12;
    // Host includes a possible :65535 suffix. Include the SDK defaults for
    // User-Agent, Content-Length and POST Content-Type even if not overridden.
    size_t longest = url.host.size() + 14;
    if (longest < 64) longest = 64;
    for (const auto& header : options.headers) {
        if (fl::net::http::detail::reserved_header(header.first)) continue;
        if (header.first.size() > limit || header.second.size() > limit) return 0;
        size_t length = header.first.size() + header.second.size() + 4;
        if (length > longest) longest = length;
    }
    size_t size = line + longest + 64;
    if (size > limit) return 0;
    return size < 512 ? 512 : size;
}

} } } // namespace fl::platforms::detail
