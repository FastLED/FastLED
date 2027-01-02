// Native fetch() must send the caller's method, headers and body.
//
// FetchRequest used to ignore its FetchOptions entirely and always send a
// bare "GET <path>", so fetch_post(), custom headers and request bodies were
// silently dropped on native targets. These cases drive the real fetch path
// against a real local fl::HttpServer.

#include "test.h"
#include "fl/stl/thread.h"
#include "fl/stl/malloc.h"

#include "fl/net/http/fetch.h"
#include "fl/net/http/fetch_request.h"
#include "fl/net/http/fetch_worker.h"
#include "fl/net/http/certificate_dates.h"
#include "fl/stl/asio/http/server.h"
#include "fl/task/executor.h"
#include "fl/system/engine_events.h"

FL_TEST_FILE(FL_FILEPATH) {

namespace {

// Distinct from the ports other HTTP tests use (48001+).
const int kPort = 48917;

// Pump the fetch and the server together until the fetch settles. The server
// only makes progress on update(), so a plain await_top_level would stall.
fl::task::PromiseResult<fl::net::http::Response> pump(
    fl::task::Promise<fl::net::http::Response> promise, fl::HttpServer& server) {
    for (int i = 0; i < 5000 && !promise.is_completed(); ++i) {
        promise.update();
        fl::task::run(1000);
        server.update();
    }
    if (!promise.is_completed()) {
        return fl::task::PromiseResult<fl::net::http::Response>(
            fl::task::Error("fetch did not complete"));
    }
    if (promise.is_resolved()) {
        return fl::task::PromiseResult<fl::net::http::Response>(promise.value());
    }
    return fl::task::PromiseResult<fl::net::http::Response>(promise.error());
}

// build_http_request's output, or "<rejected>" when it refuses the request.
fl::string built(const fl::net::http::RequestOptions& options, const char* path,
                 const char* host) {
    fl::string out;
    if (!fl::net::http::detail::build_http_request(options, path, host, &out)) {
        return fl::string("<rejected>");
    }
    return out;
}

}  // namespace

// Drain any free nodes in the shared slab before inducing a header failure.
// The allocator can reuse them even when heap allocation is disabled.
struct HeaderRefusal {
    fl::map<fl::string, fl::string> held;
    HeaderRefusal() {
        fl::libc_impl::set_malloc_hook([](size_t) { return false; });
        for (int i = 0; i < 1024; ++i) {
            if (!held.try_set(fl::to_string(i), fl::string())) return;
        }
    }
    ~HeaderRefusal() { reset(); }
    void reset() { fl::libc_impl::set_malloc_hook(nullptr); }
};

FL_TEST_CASE("a long literal header cannot be copied under heap refusal") {
    static const char literal[] =
        "This non-owning header value is deliberately longer than the inline "
        "storage of a FastLED string to force allocation when copied.";
    fl::net::http::RequestOptions source;
    FL_REQUIRE(source.headers.try_set("X-Test", fl::string::from_literal(literal)));
    // First deny the holder itself, then allow it and deny only the buffer.
    for (bool denyBufferOnly : {false, true}) {
        static bool bufferOnly;
        static bool refused;
        bufferOnly = denyBufferOnly;
        refused = false;
        fl::libc_impl::set_malloc_hook([](size_t n) {
            if (bufferOnly && n != sizeof(literal)) return true;
            refused = true;
            return false;
        });
        fl::net::http::RequestOptions copy(source);
        fl::libc_impl::set_malloc_hook(nullptr);
        FL_CHECK_TRUE(refused);
        FL_CHECK_FALSE(copy.headers_ok);
        FL_CHECK_TRUE(copy.headers.empty());
    }
    FL_CHECK_EQ(source.headers.begin()->second.size(), sizeof(literal) - 1);
}

FL_TEST_CASE("a refused header copy invalidates fetch options") {
    fl::net::http::FetchOptions original("http://localhost/");
    original.header("X-Test", "yes");
    HeaderRefusal refusal;
    fl::net::http::FetchOptions copy("http://localhost/", original.options());
    refusal.reset();
    FL_CHECK_FALSE(copy.options().headers_ok);
    FL_CHECK_TRUE(original.options().headers_ok);
}

FL_TEST_CASE("response header refusal survives a later success status") {
    fl::HttpServer server;
    server.get("/refuse", [](const fl::http_request&) {
        HeaderRefusal refusal;
        fl::http_response response;
        refusal.reset();
        response.status(200).body("payload");
        return response;
    });
    FL_REQUIRE(server.start(kPort));
    auto result = pump(fl::net::http::fetch_get("http://localhost:48917/refuse"), server);
    FL_REQUIRE_MESSAGE(result.ok(), result.error_message());
    FL_CHECK_EQ(result.value().status(), 500);
    server.stop();
}

FL_TEST_CASE("refused JSON header rejects fetch before dispatch") {
    fl::net::http::FetchOptions options("http://localhost/");
    HeaderRefusal refusal;
    options.json("{}");
    refusal.reset();
    FL_CHECK_EQ(options.options().body, fl::string("{}"));
    FL_CHECK_TRUE(fl::net::http::fetch_post("http://localhost/", options).is_rejected());
}

FL_TEST_CASE("fetch_post sends its method, headers and body") {
    fl::HttpServer server;
    fl::string seen;
    server.post("/echo", [&seen](const fl::http_request& req) {
        fl::optional<fl::string> tag = req.header("X-Test-Tag");
        seen = req.method() + "|" + (tag ? *tag : fl::string("<none>")) + "|" +
               req.body();
        return fl::http_response::ok(seen);
    });
    FL_REQUIRE(server.start(kPort));

    fl::net::http::FetchOptions options("");
    options.header("X-Test-Tag", "abc").body("hello body");
    auto result = pump(
        fl::net::http::fetch_post("http://localhost:48917/echo", options), server);

    FL_REQUIRE_MESSAGE(result.ok(), result.error_message());
    FL_CHECK_EQ(result.value().status(), 200);
    FL_CHECK_EQ(seen, fl::string("POST|abc|hello body"));
    FL_CHECK_EQ(result.value().text(), fl::string("POST|abc|hello body"));
    server.stop();
}

FL_TEST_CASE("build_http_request: method, headers, then framing from the body") {
    fl::net::http::RequestOptions options("POST");
    options.headers["X-Tag"] = "abc";
    options.body = "hello";
    FL_CHECK_EQ(built(options, "/p", "h.example"),
                fl::string("POST /p HTTP/1.1\r\n"
                           "Host: h.example\r\n"
                           "X-Tag: abc\r\n"
                           "Content-Length: 5\r\n"
                           "Connection: close\r\n\r\n"
                           "hello"));
}

FL_TEST_CASE("build_http_request: a caller cannot send its own framing headers") {
    // Content-Length / Transfer-Encoding (any case) would duplicate or
    // contradict the framing derived from the body; Host and Connection are
    // written by FetchRequest too.
    fl::net::http::RequestOptions options("POST");
    options.headers["content-length"] = "999";
    options.headers["Transfer-Encoding"] = "chunked";
    options.headers["HOST"] = "evil.example";
    options.headers["Connection"] = "keep-alive";
    options.body = "abc";
    FL_CHECK_EQ(built(options, "/", "h.example"),
                fl::string("POST / HTTP/1.1\r\n"
                           "Host: h.example\r\n"
                           "Content-Length: 3\r\n"
                           "Connection: close\r\n\r\n"
                           "abc"));
}

FL_TEST_CASE("build_http_request: empty method and body give a bare GET") {
    fl::net::http::RequestOptions options("");
    FL_CHECK_EQ(built(options, "/", "h.example"),
                fl::string("GET / HTTP/1.1\r\n"
                           "Host: h.example\r\n"
                           "Connection: close\r\n\r\n"));
}

FL_TEST_CASE("build_http_request: CR or LF in any field refuses the request") {
    // CWE-93: a line break would end the request line or a header and let
    // the rest of the field be read as a new header.
    {
        fl::net::http::RequestOptions options("GET\r\nX-Injected: 1");
        FL_CHECK_EQ(built(options, "/", "h.example"), fl::string("<rejected>"));
    }
    {
        fl::net::http::RequestOptions options("GET");
        options.headers["X-Ok\nX-Injected"] = "1";
        FL_CHECK_EQ(built(options, "/", "h.example"), fl::string("<rejected>"));
    }
    {
        fl::net::http::RequestOptions options("GET");
        options.headers["X-Tag"] = "a\r\nX-Injected: 1";
        FL_CHECK_EQ(built(options, "/", "h.example"), fl::string("<rejected>"));
    }
    {
        fl::net::http::RequestOptions options("GET");
        FL_CHECK_EQ(built(options, "/a\r\nX-Injected: 1", "h.example"),
                    fl::string("<rejected>"));
    }
}

FL_TEST_CASE("fetch_get still sends a plain GET") {
    fl::HttpServer server;
    fl::string method;
    server.get("/ping", [&method](const fl::http_request& req) {
        method = req.method();
        return fl::http_response::ok("pong");
    });
    FL_REQUIRE(server.start(kPort));

    auto result = pump(fl::net::http::fetch_get("http://localhost:48917/ping"), server);

    FL_REQUIRE_MESSAGE(result.ok(), result.error_message());
    FL_CHECK_EQ(method, fl::string("GET"));
    FL_CHECK_EQ(result.value().text(), fl::string("pong"));
    server.stop();
}

FL_TEST_CASE("fetch preserves query and excludes fragment") {
    fl::HttpServer server;
    fl::string seen;
    server.get("/a", [&seen](const fl::http_request& req) {
        seen = req.query("b").value_or("missing");
        return fl::http_response::ok(req.path());
    });
    FL_REQUIRE(server.start(kPort));
    auto result = pump(fl::net::http::fetch_get("http://localhost:48917/a?b=1#ignored"), server);
    FL_REQUIRE_MESSAGE(result.ok(), result.error_message());
    FL_CHECK_EQ(seen, "1");
    FL_CHECK_EQ(result.value().text(), "/a");
    server.stop();
}

FL_TEST_CASE("fetch Host includes nondefault port") {
    fl::HttpServer server;
    server.get("/", [](const fl::http_request& req) {
        return fl::http_response::ok(req.header("Host").value_or("missing"));
    });
    FL_REQUIRE(server.start(kPort));
    auto result = pump(fl::net::http::fetch_get("http://localhost:48917/"), server);
    FL_REQUIRE_MESSAGE(result.ok(), result.error_message());
    FL_CHECK_EQ(result.value().text(), "localhost:48917");
    server.stop();
}

FL_TEST_CASE("fetch large response has bounded allocation work") {
    fl::HttpServer server;
    fl::string body;
    for (int i = 0; i < 2 * 1024; ++i) body.append(fl::string(1024, 'x'));
    server.get("/large", [&body](const fl::http_request&) {
        auto response = fl::http_response::ok(body);
        return response;
    });
    FL_REQUIRE(server.start(kPort));
    static size_t allocated;
    allocated = 0;
    fl::libc_impl::set_malloc_hook([](size_t n) { allocated += n; return true; });
    auto result = pump(fl::net::http::fetch_get("http://localhost:48917/large"), server);
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_REQUIRE_MESSAGE(result.ok(), result.error_message());
    FL_CHECK_EQ(result.value().text(), body);
    FL_CHECK_LT(allocated, 128u * 1024 * 1024);
    server.stop();
}

FL_TEST_CASE("fetch rejects invalid framing and accepts bodyless statuses") {
    for (int scenario = 0; scenario < 4; ++scenario) {
        fl::HttpServer server;
        server.get("/", [scenario](const fl::http_request&) {
            auto response = fl::http_response::ok("hello");
            if (scenario == 0) response.header("Transfer-Encoding", "gzip");
            if (scenario == 1) response.header("Transfer-Encoding", "chunked").body("5\r\nhello\r\n0\r\n");
            if (scenario == 2) response.status(304);
            if (scenario == 3) response.status(204);
            return response;
        });
        FL_REQUIRE(server.start(kPort));
        auto result = pump(fl::net::http::fetch_get("http://localhost:48917/"), server);
        FL_CHECK_EQ(result.ok(), scenario >= 2);
        if (result.ok()) FL_CHECK_TRUE(result.value().text().empty());
        server.stop();
    }
}

FL_TEST_CASE("fetch accepts case insensitive HTTP scheme") {
    fl::HttpServer server;
    server.get("/", [](const fl::http_request&) { return fl::http_response::ok("ok"); });
    FL_REQUIRE(server.start(kPort));
    auto result = pump(fl::net::http::fetch_get("HTTP://localhost:48917/"), server);
    FL_CHECK_TRUE(result.ok());
}

FL_TEST_CASE("fetch rejects conflicting response framing and trims whitespace") {
    for (int mode = 0; mode < 5; ++mode) {
        fl::HttpServer server;
        server.get("/", [mode](const fl::http_request&) {
            auto response = fl::http_response::ok("hello");
            if (mode == 0) response.header("Content-Length", "1");
            if (mode == 1) response.header("Transfer-Encoding", "chunked").body("5\r\nhello\r\n0\r\n\r\n");
            if (mode == 2) response.header("Content-Length", " \t5\t ");
            if (mode == 3) response.header("Content-Length", "0005");
            if (mode == 4) response.header("Content-Length", "5").header("Transfer-Encoding", "chunked").body("5\r\nhello\r\n0\r\n\r\n");
            return response;
        });
        FL_REQUIRE(server.start(kPort));
        auto result = pump(fl::net::http::fetch_get("http://localhost:48917/"), server);
        FL_CHECK_EQ(result.ok(), mode == 2 || mode == 3);
    }
}

FL_TEST_CASE("fetch accepts uppercase schemes without explicit ports") {
    for (const char* address : {"HTTP://localhost/", "HTTPS://localhost/"}) {
        auto promise = fl::task::Promise<fl::net::http::Response>::create();
        fl::net::http::FetchRequest request(address, fl::net::http::FetchOptions(address), promise);
        FL_CHECK_FALSE(promise.is_rejected());
        FL_CHECK_EQ(request.get_state(), fl::net::http::FetchRequest::DNS_LOOKUP);
    }
}

FL_TEST_CASE("fetch portable URL and security prerequisites") {
    using namespace fl::net::http::detail;
    for (const char* address : {"example.com/a?q=1", "HTTPS://example.com/a?q=1"}) {
        FetchUrl url(address);
        FL_CHECK_TRUE(url.valid());
        FL_CHECK_TRUE(url.https);
        FL_CHECK_EQ(url.port, 443);
        FL_CHECK_EQ(url.path, "/a?q=1");
    }
    FetchUrl plain("HTTP://example.com:8080/");
    FL_CHECK_FALSE(plain.https);
    FL_CHECK_EQ(plain.port, 8080);
    for (const char* address : {"ftp://example.com/", "https://example.com/\r\nx", "mailto:user@example.com"}) {
        FL_CHECK_FALSE(FetchUrl(address).valid());
    }
    for (int bits = 0; bits < 16; ++bits) {
        bool network = bits & 1, clock = bits & 2, bundle = bits & 4, dates = bits & 8;
        FL_CHECK_EQ(fetch_prerequisite(true, network, clock, bundle, dates) == nullptr, bits == 15);
        FL_CHECK_EQ(fetch_prerequisite(false, network, clock, bundle, dates) == nullptr, network);
    }
}

FL_TEST_CASE("fetch authority stops before query") {
    fl::net::http::detail::FetchUrl url("example.com:8443?q=1#private");
    FL_CHECK_TRUE(url.valid());
    FL_CHECK_EQ(url.port, 8443);
    FL_CHECK_EQ(url.path, "/?q=1");
    FL_CHECK_EQ(url.address, "https://example.com:8443/?q=1");
}

FL_TEST_CASE("fetch manager tracks requests and engine frames deliver once") {
    using namespace fl::net::http;
    fl::HttpServer server;
    server.get("/", [](const fl::http_request&) { return fl::http_response::ok("ok"); });
    FL_REQUIRE_TRUE(server.start(kPort));
    FetchManager::instance().update();
    const auto before = fetch_active_requests();
    auto promise = fetch_get("http://localhost:48917/");
    FL_CHECK_EQ(fetch_active_requests(), before + 1);
    int deliveries = 0;
    promise.then([&deliveries](const Response&) { ++deliveries; });
    for (int i = 0; i < 5000 && !promise.is_completed(); ++i) {
        server.update();
        fl::EngineEvents::onEndFrame();
    }
    FL_REQUIRE_TRUE(promise.is_resolved());
    fl::EngineEvents::onEndFrame();
    FL_CHECK_EQ(deliveries, 1);
    FL_CHECK_EQ(fetch_active_requests(), before);
}

FL_TEST_CASE("fetch HEAD and 304 permit representation length above body limit") {
    for (bool head : {false, true}) {
        fl::net::http::detail::FetchWorker state(0, 5000);
        state.head = head;
        FL_CHECK_TRUE(state.header("Content-Length", "65537"));
        state.finish(head ? 200 : 304, true, 0);
        FL_CHECK_TRUE(state.error == nullptr);
    }
}

FL_TEST_CASE("fetch worker status text and collected headers survive finish") {
    fl::net::http::detail::FetchWorker state(0, 5000);
    FL_REQUIRE_TRUE(state.header("X-Tag", "kept"));
    state.finish(404, true, 0);
    FL_CHECK_EQ(state.response.status_text(), "Not Found");
    FL_REQUIRE_TRUE(state.response.get_header("x-tag").has_value());
    FL_CHECK_EQ(state.response.get_header("x-tag").value(), "kept");
}

FL_TEST_CASE("fetch completed work is not timed out by delayed delivery") {
    fl::net::http::detail::FetchWorker state(0, 5);
    state.finish(204, true, 0);
    auto promise = fl::task::Promise<fl::net::http::Response>::create();
    FL_REQUIRE_TRUE(state.deliver(promise, 10));
    FL_CHECK_TRUE(promise.is_resolved());
    fl::net::http::detail::FetchWorker late(0, 5);
    late.finish(204, true, 5);
    auto timed_out = fl::task::Promise<fl::net::http::Response>::create();
    FL_REQUIRE_TRUE(late.deliver(timed_out, 10));
    FL_REQUIRE_TRUE(timed_out.is_rejected());
    FL_CHECK_EQ(timed_out.error().message, "Request timeout");
}

FL_TEST_CASE("ESP fetch classifies transport failures without SDK mocks") {
    using namespace fl::net::http::detail;
    for (int tls : {-0x7F00, -0x2880, -0x0010, -0x3F90, -0x006a, -0x3400,
                    -0x4d80, -0x6180, -0x1180, -0x5180})
        FL_CHECK_EQ(esp_fetch_error(0x7002, tls, 0), "HTTPS needs more free memory");
    FL_CHECK_EQ(esp_fetch_error(0x101, 0, 0), "HTTPS needs more free memory");
    // The sign a real ESP32-C6 reports.
    FL_CHECK_EQ(esp_fetch_error(0x7002, 0x7f00, 0), "HTTPS needs more free memory");
    FL_CHECK_EQ(esp_fetch_error(0x7002, 0x2700, 0), "Certificate rejected");
    // The certificate bundle found no trusted root.
    FL_CHECK_EQ(esp_fetch_error(0x7002, 0x3000, 0), "Certificate rejected");
    FL_CHECK_EQ(esp_fetch_error(-1, 0, 0), "HTTP transport failed");
    FL_CHECK_EQ(esp_fetch_error(0x8001, 0, 0), "Host name not found");
    FL_CHECK_EQ(esp_fetch_error(0x7002, 0, 0), "Cannot connect");
    FL_CHECK_EQ(esp_fetch_error(0x7002, -0x2700, 0), "Certificate rejected");
    FL_CHECK_EQ(esp_fetch_error(0x7002, 0, 1), "Certificate rejected");
    FL_CHECK_EQ(esp_fetch_error(0x7008, 0, 0), "Connection lost");
    FL_CHECK_EQ(esp_fetch_error(-1, -0x7100, 0), "TLS failure");
}

FL_TEST_CASE("ESP fetch transport failure precedes missing headers framing") {
    using namespace fl::net::http::detail;
    FetchWorker failed(0, 5000);
    failed.finish_transport(0, false, "Cannot connect", 0);
    FL_CHECK_EQ(failed.error, "Cannot connect");
    FetchWorker callback(0, 5000);
    callback.fail("Invalid response header");
    callback.finish_transport(0, false, "Cannot connect", 0);
    FL_CHECK_EQ(callback.error, "Invalid response header");
    FetchWorker date(0, 5000);
    date.fail("Certificate expired");
    date.finish_transport(0, false, "Certificate rejected", 0);
    FL_CHECK_EQ(date.error, "Certificate expired");
    FetchWorker missing(0, 5000);
    missing.finish_transport(0, true, nullptr, 0);
    FL_CHECK_EQ(missing.error, "Missing HTTP status");
    FetchWorker unframed(0, 5000);
    unframed.finish_transport(200, true, nullptr, 0);
    FL_CHECK_EQ(unframed.error, "Response requires Content-Length or chunked framing");
}

FL_TEST_CASE("fetch worker framing size cancellation and loop handoff") {
    using namespace fl::net::http;
    using namespace fl::net::http::detail;
    FetchWorker state(0, 5000);
    FL_CHECK_TRUE(state.header("Content-Length", "5"));
    FL_CHECK_TRUE(state.append(fl::span<const char>("hello", 5)));
    state.finish(200, true, 0);
    auto promise = fl::task::Promise<Response>::create();
    FL_CHECK_FALSE(promise.is_completed()); // worker never owns a promise
    FL_CHECK_TRUE(state.deliver(promise, 1));
    FL_REQUIRE_TRUE(promise.is_resolved());
    FL_CHECK_EQ(promise.value().text(), "hello");
    FetchWorker truncated(0, 5000);
    FL_CHECK_TRUE(truncated.header("content-length", "6"));
    FL_CHECK_TRUE(truncated.append(fl::span<const char>("hello", 5)));
    truncated.finish(200, false, 0);
    FL_CHECK_TRUE(truncated.error != nullptr);
    FetchWorker conflict(0, 5000);
    FL_CHECK_TRUE(conflict.header("content-length", "5"));
    FL_CHECK_FALSE(conflict.header("transfer-encoding", "chunked"));
    FetchWorker oversized(0, 5000);
    FL_CHECK_TRUE(oversized.header("content-length", "65537"));
    FL_CHECK_FALSE(oversized.check_body_length(200));
    FetchWorker limit(0, 5000);
    fl::string body(65536, 'x');
    FL_CHECK_TRUE(limit.append(fl::span<const char>(body.c_str(), body.size())));
    FL_CHECK_FALSE(limit.append(fl::span<const char>("x", 1)));
    FetchWorker cancelled(0, 5000);
    cancelled.cancel();
    FL_CHECK_FALSE(cancelled.append(fl::span<const char>("x", 1)));
    auto timeout = fl::task::Promise<Response>::create();
    FetchWorker waiting(10, 5);
    FL_CHECK_TRUE(waiting.deliver(timeout, 15));
    FL_CHECK_TRUE(timeout.is_rejected());
}

FL_TEST_CASE("fetch worker refuses body allocation cleanly") {
    fl::net::http::detail::FetchWorker state(0, 5000);
    fl::string body(4096, 'x');
    fl::libc_impl::set_malloc_hook([](size_t) { return false; });
    bool accepted = state.append(fl::span<const char>(body.c_str(), body.size()));
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK_FALSE(accepted);
    FL_CHECK_TRUE(state.error != nullptr);
}

FL_TEST_CASE("certificate dates validate UTC boundaries and calendar fields") {
    using fl::net::http::detail::CertificateTime;
    using fl::net::http::detail::certificate_dates_valid;
    CertificateTime first{2038, 1, 19, 3, 14, 7};
    CertificateTime last{2051, 12, 31, 23, 59, 59};
    FL_CHECK_TRUE(certificate_dates_valid(first, last, first));
    FL_CHECK_TRUE(certificate_dates_valid(first, last, last));
    FL_CHECK_FALSE(certificate_dates_valid(first, last, {2038, 1, 19, 3, 14, 6}));
    FL_CHECK_FALSE(certificate_dates_valid(first, last, {2052, 1, 1, 0, 0, 0}));
    FL_CHECK_TRUE(certificate_dates_valid(first, last, {2040, 2, 29, 0, 0, 0}));
    FL_CHECK_FALSE(certificate_dates_valid(first, last, {2039, 2, 29, 0, 0, 0}));
    FL_CHECK_FALSE(certificate_dates_valid(last, first, first));
    for (CertificateTime invalid : {CertificateTime{0, 1, 1, 0, 0, 0},
         {10000, 1, 1, 0, 0, 0}, {2040, 0, 1, 0, 0, 0}, {2040, 13, 1, 0, 0, 0},
         {2040, 1, 0, 0, 0, 0}, {2040, 4, 31, 0, 0, 0}, {2040, 1, 1, 24, 0, 0},
         {2040, 1, 1, 0, 60, 0}, {2040, 1, 1, 0, 0, 60}, {2040, 1, 1, -1, 0, 0},
         {2100, 2, 29, 0, 0, 0}}) {
        FL_CHECK_FALSE(certificate_dates_valid(first, last, invalid));
        FL_CHECK_FALSE(certificate_dates_valid(invalid, last, first));
        FL_CHECK_FALSE(certificate_dates_valid(first, invalid, first));
    }
    FL_CHECK_TRUE(certificate_dates_valid({2000, 2, 29, 0, 0, 0}, {2400, 2, 29, 0, 0, 0}, {2400, 2, 29, 0, 0, 0}));
}

FL_TEST_CASE("fetch admission retains two workers through cancellation and DNS timeout") {
    using namespace fl::net::http::detail;
    FetchAdmission admission;
    FL_CHECK_EQ(admission.acquire(), 0);
    FL_CHECK_EQ(admission.acquire(), 1);
    FL_CHECK_EQ(admission.acquire(), -1);
    FetchWorker worker(100, 5);
    auto promise = fl::task::Promise<fl::net::http::Response>::create();
    bool called = false;
    promise.catch_([&called](const fl::task::Error&) { called = true; });
    FL_CHECK_FALSE(worker.deliver(promise, 104));
    FL_CHECK_TRUE(worker.deliver(promise, 105));
    FL_CHECK_TRUE(called);
    FL_CHECK_TRUE(worker.cancelled.load());
    FL_CHECK_FALSE(worker.done.load()); // simulated DNS is still stuck
    FL_CHECK_EQ(admission.acquire(), -1); // timeout does not release its stack
    worker.finish(0, false, 105);
    admission.release(0); // release only after the worker has returned
    FL_CHECK_EQ(admission.acquire(), 0);
    admission.release(-1);
    admission.release(2);
    FL_CHECK_EQ(admission.acquire(), -1);
}

FL_TEST_CASE("fake fetch transport publishes only to the loop and survives a dropped promise") {
    using namespace fl::net::http;
    using namespace fl::net::http::detail;
    struct Transport {
        int step = 0;
        void poll(FetchWorker& state) {
            if (step++ == 0) return; // DNS has not returned
            if (!state.header("Content-Length", "2") || !state.append(fl::span<const char>("ok", 2))) {
                state.finish(0, false, 0); return;
            }
            state.finish(200, true, 0);
        }
    } transport;
    auto worker = fl::make_shared<FetchWorker>(0, 5000);
    auto promise = fl::task::Promise<Response>::create();
    auto producer = promise;
    bool called = false;
    promise.then([&called](const Response&) { called = true; });
    promise.clear(); // dropped consumer; producer/worker keep request alive
    transport.poll(*worker);
    FL_CHECK_FALSE(worker->done.load());
    transport.poll(*worker);
    FL_CHECK_TRUE(worker->done.load());
    FL_CHECK_FALSE(called);
    FL_CHECK_FALSE(producer.is_completed());
    FL_CHECK_TRUE(worker->deliver(producer, 1));
    FL_CHECK_TRUE(called);
    FL_REQUIRE_TRUE(producer.is_resolved());
    FL_CHECK_EQ(producer.value().text(), "ok");
}

FL_TEST_CASE("fetch poll never releases a request before delivering its result") {
    using namespace fl::net::http;
    using namespace fl::net::http::detail;
    // The worker may finish between any two reads in poll(). Race it for real.
    int lost = 0;
    for (int i = 0; i < 5000; ++i) {
        FetchWorker state(0, 5000);
        auto promise = fl::task::Promise<Response>::create();
        fl::atomic<bool> go{false};
        fl::thread worker([&state, &go]() {
            while (!go.load()) {}
            state.finish(204, true, 0);
            state.exited.store(true);
        });
        go.store(true);
        while (!state.poll(promise, 1)) {}
        if (!promise.is_resolved()) ++lost;
        worker.join();
    }
    FL_CHECK_EQ(lost, 0);
}

FL_TEST_CASE("fetch response metadata is bounded and allocation refusal is clean") {
    using fl::net::http::detail::FetchWorker;
    FetchWorker bounded(0, 5000);
    fl::string value(8192, 'v');
    FL_CHECK_TRUE(bounded.header("x-one", value));
    FL_CHECK_FALSE(bounded.header("x-two", value));
    FetchWorker empty(0, 5000);
    FL_CHECK_FALSE(empty.header("", "value"));
    FetchWorker injection(0, 5000);
    FL_CHECK_FALSE(injection.header("x-header", "value\r\ninjected"));
    static const char literal[] =
        "This non-owning field forces a real allocation when copied into the "
        "response metadata because it exceeds the string's inline storage.";
    {
        FetchWorker nodes(0, 5000);
        fl::string name("x-node"), field("value");
        HeaderRefusal refusal;
        bool accepted = nodes.header(name, field);
        refusal.reset();
        FL_CHECK_FALSE(accepted);
        FL_CHECK_TRUE(nodes.error != nullptr);
    }
    for (bool long_name : {false, true}) {
        FetchWorker state(0, 5000);
        fl::string name = long_name ? fl::string::from_literal(literal) : fl::string("x-header");
        fl::string field = long_name ? fl::string("value") : fl::string::from_literal(literal);
        fl::libc_impl::set_malloc_hook([](size_t) { return false; });
        bool accepted = state.header(name, field);
        fl::libc_impl::set_malloc_hook(nullptr);
        FL_CHECK_FALSE(accepted);
        FL_CHECK_TRUE(state.error != nullptr);
    }
}

FL_TEST_CASE("fetch request copies and builders detect method body and URL allocation refusal") {
    static const char literal[] =
        "This non-owning input forces a real allocation when copied into request "
        "options because it exceeds the string's inline storage.";
    for (bool method : {false, true}) {
        fl::net::http::RequestOptions source;
        if (method) source.method = fl::string::from_literal(literal);
        else source.body = fl::string::from_literal(literal);
        fl::libc_impl::set_malloc_hook([](size_t) { return false; });
        fl::net::http::RequestOptions copy(source);
        fl::libc_impl::set_malloc_hook(nullptr);
        FL_CHECK_FALSE(copy.headers_ok);
    }
    for (int field = 0; field < 3; ++field) {
        auto value = fl::string::from_literal(literal);
        fl::net::http::FetchOptions options("");
        fl::libc_impl::set_malloc_hook([](size_t) { return false; });
        if (field == 0) options.method(value);
        if (field == 1) options.body(value);
        if (field == 2) options = fl::net::http::FetchOptions(value);
        fl::libc_impl::set_malloc_hook(nullptr);
        FL_CHECK_FALSE(options.options().headers_ok);
    }
}

}  // FL_TEST_FILE
