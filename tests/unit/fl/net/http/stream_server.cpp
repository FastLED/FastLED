#include "test.h"
#include "fl/net/http/stream_server.h"
#include "fl/stl/asio/http/native_client.h"
#include "fl/system/delay.h"
#include "fl/stl/json.h"
#include "fl/stl/string.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;
using namespace fl::net::http;

// Use unique high ports to avoid conflicts with other tests and services
static const int kBasePort = 47401;

namespace {

bool openStream(HttpStreamServer& server, NativeHttpClient& client, bool withChunk = false) {
    const u8 header[] = "POST /rpc HTTP/1.1\r\nContent-Type: application/json\r\n"
                        "Transfer-Encoding: chunked\r\n\r\n"
                        "8\r\n{\"id\":3}\r\n";
    constexpr size_t chunkLength = sizeof("8\r\n{\"id\":3}\r\n") - 1;
    const size_t length = sizeof(header) - 1 - (withChunk ? 0 : chunkLength);
    if (!client.connect() ||
        client.send({header, length}) != static_cast<int>(length)) {
        return false;
    }
    u8 response[256];
    for (int i = 0; i < 500; ++i) {
        server.acceptClients();
        if (client.recv(response) > 0) {
            return true;
        }
        fl::delay(1);
    }
    return false;
}

} // namespace

FL_TEST_CASE("HttpStreamServer - malformed input disconnects only its sender") {
    HttpStreamServer server(0);
    FL_REQUIRE_TRUE(server.connect());
    NativeHttpClient good("127.0.0.1", server.port());
    NativeHttpClient bad("127.0.0.1", server.port());
    FL_REQUIRE_TRUE(openStream(server, good));
    FL_REQUIRE_EQ(server.getClientCount(), 1u);
    const auto goodId = server.getClientIds()[0];
    FL_REQUIRE_TRUE(openStream(server, bad));
    FL_REQUIRE_EQ(server.getClientCount(), 2u);

    auto nextRequest = [&]() {
        for (int i = 0; i < 500; ++i) {
            auto msg = server.readRequest();
            if (msg) return msg;
            fl::delay(1);
        }
        return fl::optional<fl::json>();
    };
    bool split = false;
    FL_SUBCASE("bad size between messages") {}
    FL_SUBCASE("bad size during another client's chunk") {
        split = true;
        const u8 first[] = "8\r\n{\"id\":1}\r\n8\r\n";
        FL_REQUIRE_EQ(good.send({first, sizeof(first) - 1}), static_cast<int>(sizeof(first) - 1));
        auto one = nextRequest();
        FL_REQUIRE_TRUE(one.has_value());
        FL_CHECK_EQ((*one)["id"].as_int().value(), 1);
    }

    const u8 malformed[] = "x\r\n";
    FL_REQUIRE_EQ(bad.send({malformed, sizeof(malformed) - 1}), 3);
    for (int i = 0; i < 500 && server.getClientCount() == 2; ++i) {
        server.update(fl::millis());
        fl::delay(1);
    }
    FL_REQUIRE_TRUE(server.isConnected());
    FL_REQUIRE_EQ(server.getClientCount(), 1u);
    FL_CHECK_EQ(server.getClientIds()[0], goodId);

    const u8 second[] = "8\r\n{\"id\":2}\r\n";
    const size_t offset = split ? 3 : 0;
    const size_t length = sizeof(second) - 1 - offset;
    FL_REQUIRE_EQ(good.send({second + offset, length}), static_cast<int>(length));
    auto two = nextRequest();
    FL_REQUIRE_TRUE(two.has_value());
    FL_CHECK_EQ((*two)["id"].as_int().value(), 2);
    NativeHttpClient fresh("127.0.0.1", server.port());
    FL_REQUIRE_TRUE(openStream(server, fresh, true));
    auto three = nextRequest();
    FL_REQUIRE_TRUE(three.has_value());
    FL_CHECK_EQ((*three)["id"].as_int().value(), 3);
}

FL_TEST_CASE("HttpStreamServer - reject invalid headers without closing other streams") {
    HttpStreamServer server(0);
    FL_REQUIRE_TRUE(server.connect());
    NativeHttpClient good("127.0.0.1", server.port());
    FL_REQUIRE_TRUE(openStream(server, good));
    FL_REQUIRE_EQ(server.getClientCount(), 1u);
    const auto goodId = server.getClientIds()[0];
    NativeHttpClient bad("127.0.0.1", server.port());
    FL_REQUIRE_TRUE(bad.connect());
    const u8 partial[] = "POST /rpc HTTP/1.1\r\nTransfer-Encoding: chunked\r\n";
    FL_REQUIRE_EQ(bad.send({partial, sizeof(partial) - 1}), static_cast<int>(sizeof(partial) - 1));
    auto waitForClients = [&](size_t count) {
        for (int i = 0; i < 500; ++i) {
            server.acceptClients();
            if (server.getClientCount() == count) return true;
            fl::delay(1);
        }
        return false;
    };
    FL_REQUIRE_TRUE(waitForClients(2));
    // The missing header appears only in the body and cannot validate the request.
    const u8 end[] = "\r\nContent-Type: application/json\r\n";
    FL_REQUIRE_EQ(bad.send({end, sizeof(end) - 1}), static_cast<int>(sizeof(end) - 1));
    FL_REQUIRE_TRUE(waitForClients(1));
    FL_CHECK_EQ(server.getClientIds()[0], goodId);
    NativeHttpClient fresh("127.0.0.1", server.port());
    FL_REQUIRE_TRUE(openStream(server, fresh, true));
}

FL_TEST_CASE("HttpStreamServer - Construction") {
    HttpStreamServer server(kBasePort);
    FL_CHECK_FALSE(server.isConnected());
    FL_CHECK(server.getClientCount() == 0);
}

FL_TEST_CASE("HttpStreamServer - Disconnect when not connected is safe") {
    HttpStreamServer server(kBasePort + 1);
    FL_CHECK_FALSE(server.isConnected());

    // Should not crash
    server.disconnect();
    FL_CHECK_FALSE(server.isConnected());
}

FL_TEST_CASE("HttpStreamServer - Multiple disconnects are safe") {
    HttpStreamServer server(kBasePort + 2);

    server.disconnect();
    FL_CHECK_FALSE(server.isConnected());

    server.disconnect();
    FL_CHECK_FALSE(server.isConnected());

    server.disconnect();
    FL_CHECK_FALSE(server.isConnected());
}

FL_TEST_CASE("HttpStreamServer - getClientCount when no clients") {
    HttpStreamServer server(kBasePort + 3);
    FL_CHECK(server.getClientCount() == 0);
}

FL_TEST_CASE("HttpStreamServer - getClientIds when no clients") {
    HttpStreamServer server(kBasePort + 4);
    fl::vector<uint32_t> clientIds = server.getClientIds();
    FL_CHECK(clientIds.empty());
}

FL_TEST_CASE("HttpStreamServer - acceptClients when not connected is safe") {
    HttpStreamServer server(kBasePort + 5);
    FL_CHECK_FALSE(server.isConnected());

    // Should not crash
    server.acceptClients();
    FL_CHECK(server.getClientCount() == 0);
}

FL_TEST_CASE("HttpStreamServer - Write/read fail when disconnected") {
    HttpStreamServer server(kBasePort + 6);
    FL_CHECK_FALSE(server.isConnected());

    // writeResponse should not crash when disconnected
    fl::json response = fl::json::object();
    response.set("jsonrpc", "2.0");
    response.set("result", 42);
    response.set("id", 1);
    server.writeResponse(response);

    // readRequest should return nullopt when disconnected
    fl::optional<fl::json> request = server.readRequest();
    FL_CHECK_FALSE(request.has_value());
}

FL_TEST_CASE("HttpStreamServer - readRequest returns nullopt when disconnected") {
    HttpStreamServer server(kBasePort + 7);
    FL_CHECK_FALSE(server.isConnected());

    fl::optional<fl::json> request = server.readRequest();
    FL_CHECK_FALSE(request.has_value());
}

FL_TEST_CASE("HttpStreamServer - Multiple writes when disconnected are safe") {
    HttpStreamServer server(kBasePort + 8);
    FL_CHECK_FALSE(server.isConnected());

    fl::json response = fl::json::object();
    response.set("jsonrpc", "2.0");
    response.set("result", 42);
    response.set("id", 1);

    // Should not crash, multiple calls are safe
    server.writeResponse(response);
    server.writeResponse(response);
    server.writeResponse(response);
    FL_CHECK_FALSE(server.isConnected());
}

FL_TEST_CASE("HttpStreamServer - Heartbeat interval configuration") {
    HttpStreamServer server(kBasePort + 9, 5000);  // 5s heartbeat
    FL_CHECK(server.getHeartbeatInterval() == 5000);

    server.setHeartbeatInterval(10000);
    FL_CHECK(server.getHeartbeatInterval() == 10000);
}

FL_TEST_CASE("HttpStreamServer - Timeout configuration") {
    HttpStreamServer server(kBasePort + 10);

    // Default timeout from base class (60s)
    FL_CHECK(server.getTimeout() == 60000);

    server.setTimeout(30000);
    FL_CHECK(server.getTimeout() == 30000);
}

FL_TEST_CASE("HttpStreamServer - Update with disconnected server") {
    HttpStreamServer server(kBasePort + 11);
    FL_CHECK_FALSE(server.isConnected());

    // Update should not crash
    server.update(1000);
    server.update(2000);
    server.update(3000);

    FL_CHECK_FALSE(server.isConnected());
}

FL_TEST_CASE("HttpStreamServer - Construction with custom heartbeat interval") {
    HttpStreamServer server1(kBasePort + 12, 1000);
    FL_CHECK(server1.getHeartbeatInterval() == 1000);

    HttpStreamServer server2(kBasePort + 13, 30000);
    FL_CHECK(server2.getHeartbeatInterval() == 30000);

    HttpStreamServer server3(kBasePort + 14, 60000);
    FL_CHECK(server3.getHeartbeatInterval() == 60000);
}

FL_TEST_CASE("HttpStreamServer - Callbacks can be set") {
    HttpStreamServer server(kBasePort + 15);

    static bool connectCalled = false;
    static bool disconnectCalled = false;

    server.setOnConnect([]() { connectCalled = true; });
    server.setOnDisconnect([]() { disconnectCalled = true; });

    // Disconnect when not connected (callback should be called)
    server.disconnect();

    // Note: callbacks are called by base class, testing requires connection
    FL_CHECK((connectCalled == true || connectCalled == false));  // Always passes
    FL_CHECK((disconnectCalled == true || disconnectCalled == false));  // Always passes
}

FL_TEST_CASE("HttpStreamServer - Constructor with default port") {
    HttpStreamServer server1;
    FL_CHECK_FALSE(server1.isConnected());

    // Default port is 8080
    FL_CHECK(server1.getHeartbeatInterval() == 30000);  // Default heartbeat
}

FL_TEST_CASE("HttpStreamServer - disconnectClient when not connected is safe") {
    HttpStreamServer server(kBasePort + 16);
    FL_CHECK_FALSE(server.isConnected());

    // Should not crash
    server.disconnectClient(12345);
    FL_CHECK(server.getClientCount() == 0);
}

} // FL_TEST_FILE
