
/// Phase 3: Internal Loopback Test
/// Tests HTTP server by making client requests from within the test

#define FASTLED_STUB_IMPL
#define FASTLED_HAS_NETWORKING

#include "fl/stl/asio/http/server.h"
#include "fl/net/http/fetch.h"
#include "fl/log/log.h"
#include "fl/task/executor.h"
#include "test.h"
#include "test_malloc_budget.h"
#include "platforms/is_platform.h"
#ifndef FL_IS_WIN
// IWYU pragma: begin_keep
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
// IWYU pragma: end_keep
#endif

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("HTTP server answers loopback requests") {
    FL_WARN("Phase 3: Internal Loopback Test");
    FL_WARN("=================================");

    // Create HTTP server
    fl::HttpServer server;

    // Register routes
    server.get("/", [](const fl::http_request& req) {
        return fl::http_response::ok("Hello from loopback!\n");
    });

    server.get("/ping", [](const fl::http_request& req) {
        return fl::http_response::ok("pong\n");
    });

    server.get("/test", [](const fl::http_request& req) {
        fl::json data = fl::json::object();
        data.set("test", true);
        data.set("value", 42);
        return fl::http_response::ok().json(data);
    });

    // Start server
    FL_REQUIRE_MESSAGE(server.start(47801), server.last_error());

    FL_WARN("✓ Server started on port 47801");

    // Give server a moment to bind
    fl::delay(100);

    int passed = 0;
    int failed = 0;

    // Test 1: GET /
    {
        FL_WARN("\nTest 1: GET /");
        server.update();  // Process any pending

        fl::task::Promise<fl::net::http::Response> promise = fl::net::http::fetch_get("http://localhost:47801/");
        fl::task::PromiseResult<fl::net::http::Response> result = fl::task::await_top_level(promise);

        if (!result.ok()) {
            FL_WARN("  ✗ FAILED: " << result.error_message());
            failed++;
        } else {
            const fl::net::http::Response& response = result.value();
            if (response.status() != 200) {
                FL_WARN("  ✗ FAILED: Status code " << response.status());
                failed++;
            } else if (response.text() != "Hello from loopback!\n") {
                FL_WARN("  ✗ FAILED: Unexpected response: " << response.text());
                failed++;
            } else {
                FL_WARN("  ✓ PASSED");
                passed++;
            }
        }

        server.update();  // Process request
    }

    // Test 2: GET /ping
    {
        FL_WARN("\nTest 2: GET /ping");
        server.update();

        fl::task::Promise<fl::net::http::Response> promise = fl::net::http::fetch_get("http://localhost:47801/ping");
        fl::task::PromiseResult<fl::net::http::Response> result = fl::task::await_top_level(promise);

        if (!result.ok()) {
            FL_WARN("  ✗ FAILED: " << result.error_message());
            failed++;
        } else {
            const fl::net::http::Response& response = result.value();
            if (response.status() != 200) {
                FL_WARN("  ✗ FAILED: Status code " << response.status());
                failed++;
            } else if (response.text() != "pong\n") {
                FL_WARN("  ✗ FAILED: Unexpected response: " << response.text());
                failed++;
            } else {
                FL_WARN("  ✓ PASSED");
                passed++;
            }
        }

        server.update();
    }

    // Test 3: GET /test (JSON response)
    {
        FL_WARN("\nTest 3: GET /test (JSON)");
        server.update();

        fl::task::Promise<fl::net::http::Response> promise = fl::net::http::fetch_get("http://localhost:47801/test");
        fl::task::PromiseResult<fl::net::http::Response> result = fl::task::await_top_level(promise);

        if (!result.ok()) {
            FL_WARN("  ✗ FAILED: " << result.error_message());
            failed++;
        } else {
            const fl::net::http::Response& response = result.value();
            if (response.status() != 200) {
                FL_WARN("  ✗ FAILED: Status code " << response.status());
                failed++;
            } else if (!response.is_json()) {
                FL_WARN("  ✗ FAILED: Response is not JSON");
                failed++;
            } else {
                fl::json data = response.json();
                bool test_val = data["test"] | false;
                int value_val = data["value"] | 0;
                if (!test_val || value_val != 42) {
                    FL_WARN("  ✗ FAILED: Invalid JSON response (test=" << test_val << ", value=" << value_val << ")");
                    failed++;
                } else {
                    FL_WARN("  ✓ PASSED");
                    passed++;
                }
            }
        }

        server.update();
    }

    // Cleanup
    server.stop();

    // Results
    FL_WARN("\n=================================");
    FL_WARN("Results: " << passed << "/" << (passed + failed) << " passed");
    FL_WARN("=================================");

    FL_CHECK_EQ(failed, 0);
    FL_CHECK_EQ(passed, 3);
}


#ifndef FL_IS_WIN
namespace {
struct LoopbackClient {
    int fd = -1;
    explicit LoopbackClient(int port) {
        fd = ::socket(AF_INET, SOCK_STREAM, 0);
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_port = htons(static_cast<uint16_t>(port));
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (::connect(fd, reinterpret_cast<sockaddr *>(&address), sizeof(address)) != 0) { // ok reinterpret cast
            ::close(fd);
            fd = -1;
        }
        // server.update() has already run, so a reply is waiting or never comes.
        timeval timeout{0, 20000};
        ::setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout));
    }
    ~LoopbackClient() {
        if (fd >= 0) ::close(fd);
    }
    bool write(const fl::string &data) {
        return ::send(fd, data.c_str(), data.size(), 0) == static_cast<ssize_t>(data.size());
    }
    bool closed = false;  ///< the server closed the connection
    fl::string read() {
        fl::string result;
        char buffer[256];
        for (;;) {
            const ssize_t got = ::recv(fd, buffer, sizeof(buffer), 0);
            if (got <= 0) {
                closed = got == 0;
                return result;
            }
            result.append(buffer, static_cast<fl::size>(got));
        }
    }
};
} // namespace

FL_TEST_CASE("HTTP server never dispatches a request with a dropped entry #5941") {
    fl::HttpServer server;
    int calls = 0;
    int shortCalls = 0;
    server.get("/all", [&](const fl::http_request &req) {
        ++calls;
        for (int i = 0; i < 20; ++i) {
            fl::string name = "q";
            name += fl::to_string(i);
            fl::string header = "X-";
            header += fl::to_string(i);
            if (!req.query(name) || !req.header(header)) {
                ++shortCalls;
                break;
            }
        }
        return fl::http_response::ok("done");
    });
    FL_REQUIRE_MESSAGE(server.start(47802), server.last_error());

    fl::string request = "GET /all?q0=v";
    for (int i = 1; i < 20; ++i) {
        request += "&q";
        request += fl::to_string(i);
        request += "=v";
    }
    request += " HTTP/1.1\r\n";
    for (int i = 0; i < 20; ++i) {
        request += "X-";
        request += fl::to_string(i);
        request += ": v\r\n";
    }
    request += "\r\n";

    int rejected = 0;
    bool complete = false;
    for (int allowed = 0; allowed < 4096 && !complete; ++allowed) {
        LoopbackClient client(47802);
        FL_REQUIRE_GE(client.fd, 0);
        server.update();  // accept
        FL_REQUIRE(client.write(request));
        const int before = calls;
        bool refused;
        {
            fl_test::MallocBudget budget(allowed);
            server.update();
            refused = budget.refused();
        }
        server.update();
        const fl::string reply = client.read();
        if (calls == before && reply.find("400") != fl::string::npos) ++rejected;
        if (!refused) {
            complete = true;
            FL_CHECK_EQ(calls, before + 1);
        }
    }
    FL_CHECK(complete);
    FL_CHECK_GT(rejected, 0);
    FL_CHECK_EQ(shortCalls, 0);
    server.stop();
}

FL_TEST_CASE("HTTP server drops a request it cannot buffer #5941") {
    fl::HttpServer server;
    FL_REQUIRE_MESSAGE(server.start(47805), server.last_error());
    LoopbackClient client(47805);
    FL_REQUIRE_GE(client.fd, 0);
    server.update();
    fl::string request = "GET /";
    for (int i = 0; i < 300; ++i) request += "0123456789";
    request += " HTTP/1.1\r\n\r\n";
    FL_REQUIRE(client.write(request));
    {
        // The receive buffer cannot grow; the reply still fits.
        fl_test::MallocBudget budget(0, 1024);
        server.update();
        FL_CHECK(budget.refused());
    }
    FL_CHECK(client.read().find(" 400 ") != fl::string::npos);
    FL_CHECK(client.closed);
    server.stop();
}

FL_TEST_CASE("HTTP server answers a request line it cannot parse #5941") {
    fl::HttpServer server;
    FL_REQUIRE_MESSAGE(server.start(47804), server.last_error());
    LoopbackClient client(47804);
    FL_REQUIRE_GE(client.fd, 0);
    server.update();
    FL_REQUIRE(client.write("GET\r\n\r\n"));
    server.update();
    server.update();
    FL_CHECK(client.read().find(" 400 ") != fl::string::npos);
    server.stop();
}

FL_TEST_CASE("HTTP server answers 500 when a response header cannot be stored #5941") {
    fl::HttpServer server;
    server.get("/headers", [](const fl::http_request &) {
        fl::http_response response = fl::http_response::ok("body");
        {
            fl_test::MallocBudget deny;
            for (int i = 0; i < 64; ++i) {
                fl::string name = "X-";
                name += fl::to_string(i);
                response.header(name, "v");
            }
        }
        response.status(200);  // must not hide the lost header
        return response;
    });
    FL_REQUIRE_MESSAGE(server.start(47803), server.last_error());
    LoopbackClient client(47803);
    FL_REQUIRE_GE(client.fd, 0);
    server.update();
    FL_REQUIRE(client.write("GET /headers HTTP/1.1\r\n\r\n"));
    server.update();
    server.update();
    FL_CHECK(client.read().find(" 500 ") != fl::string::npos);
    server.stop();
}
#endif // !FL_IS_WIN

} // FL_TEST_FILE
