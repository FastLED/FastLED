// Native fetch() must send the caller's method, headers and body.
//
// FetchRequest used to ignore its FetchOptions entirely and always send a
// bare "GET <path>", so fetch_post(), custom headers and request bodies were
// silently dropped on native targets. These cases drive the real fetch path
// against a real local fl::HttpServer.

#include "test.h"
#include "fl/stl/malloc.h"

#include "fl/net/http/fetch.h"
#include "fl/net/http/fetch_request.h"
#include "fl/stl/asio/http/server.h"
#include "fl/task/executor.h"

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

}  // FL_TEST_FILE
