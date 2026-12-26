// Basic compilation test for HTTP server

#define FASTLED_STUB_IMPL

#include "fl/stl/asio/http/server.h"
#include "fl/stl/asio/http/native_client.h"
#include "fl/system/delay.h"
#include "fl/log/log.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("HTTP server registers routes") {
#ifdef FASTLED_HAS_NETWORKING
    fl::HttpServer server;

    // Test route registration
    server.get("/test", [](const fl::http_request& req) {
        return fl::http_response::ok("test response");
    });

    server.post("/data", [](const fl::http_request& req) {
        fl::json response = fl::json::object();
        response.set("status", "ok");
        return fl::http_response::ok().json(response);
    });

#else
    FL_WARN("Networking not available - test skipped");
#endif
}

// Sends `request` to the server as it is and returns the start of the answer.
static fl::string exchange(fl::HttpServer& server, int port, const fl::string& request) {
    fl::NativeHttpClient client("localhost", port);
    if (!client.connect()) {
        return "no connection";
    }
    client.send(fl::span<const fl::u8>(
        reinterpret_cast<const fl::u8*>(request.c_str()), request.size())); // ok reinterpret cast
    fl::u8 buffer[256];
    for (int i = 0; i < 40; ++i) {
        server.update();
        const int got = client.recv(fl::span<fl::u8>(buffer, sizeof(buffer)));
        if (got > 0) {
            return fl::string(reinterpret_cast<const char*>(buffer), static_cast<fl::size>(got)); // ok reinterpret cast
        }
        fl::delay(5);
    }
    return "no answer";
}

FL_TEST_CASE("HTTP server refuses a wrong Content-Length") {
    const int port = 47811;
    fl::HttpServer server;
    int calls = 0;
    server.post("/data", [&calls](const fl::http_request& req) {
        ++calls;
        return fl::http_response::ok(req.body());
    });
    FL_REQUIRE_MESSAGE(server.start(port), server.last_error());

    const char* const bad[] = {
        "Content-Length: 18446744073709551621\r\n",  // 2^64 + 5
        "Content-Length: -5\r\n",
        "Content-Length: 5x\r\n",
        "Content-Length:\r\n",
        "Content-Length: 5\r\nContent-Length: 3\r\n",
        "Content-Length: 5\r\ncontent-length: 3\r\n",
    };
    for (const char* lines : bad) {
        FL_CAPTURE(lines);
        fl::string request("POST /data HTTP/1.1\r\n");
        request += lines;
        request += "\r\nhello";
        const fl::string answer = exchange(server, port, request);
        FL_CAPTURE(answer);
        FL_CHECK_NE(answer.find(" 400 "), fl::string::npos);
    }
    // 2^32 + 5 is a valid number, so the server waits for the rest.
    FL_CHECK_EQ(exchange(server, port,
                         "POST /data HTTP/1.1\r\nContent-Length: 4294967301\r\n\r\nhello"),
                fl::string("no answer"));
    FL_CHECK_EQ(calls, 0);

    const fl::string good = exchange(
        server, port, "POST /data HTTP/1.1\r\nContent-Length: 5\r\ncontent-length: 5\r\n\r\nhello");
    FL_CHECK_NE(good.find(" 200 "), fl::string::npos);
    FL_CHECK_NE(good.find("hello"), fl::string::npos);
    FL_CHECK_EQ(calls, 1);
    server.stop();
}

} // FL_TEST_FILE
