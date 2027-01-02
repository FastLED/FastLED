#include "fl/stl/asio/http/http_parser.h"
#include "fl/net/http/chunked_encoding.h"

#include "test.h"
#include "fl/stl/cstring.h"
#include "test_malloc_budget.h"

FL_TEST_FILE(FL_FILEPATH) {

// Helper: wrap a C string as a span for feed()
static fl::span<const uint8_t> asSpan(const char* s) {
    return fl::span<const uint8_t>(
        reinterpret_cast<const uint8_t*>(s), fl::strlen(s)); // ok reinterpret cast
}

using namespace fl;

namespace {
HttpRequestPtrConst take(HttpRequestParser &parser) { return parser.getRequest(); }
HttpResponsePtrConst take(HttpResponseParser &parser) { return parser.getResponse(); }
} // namespace

FL_TEST_CASE("HttpRequestParser - Simple GET request") {
    HttpRequestParser parser;

    const char* request =
        "GET /hello HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "\r\n";

    parser.feed(asSpan(request));

    FL_CHECK(parser.isComplete());

    auto req = parser.getRequest();
    FL_REQUIRE(req);
    FL_CHECK(req->method == "GET");
    FL_CHECK(req->uri == "/hello");
    FL_CHECK(req->version == "HTTP/1.1");
    FL_CHECK(req->headers.size() == 1);
    FL_CHECK(req->headers.at("Host") == "localhost");
    FL_CHECK(req->body.empty());
}

FL_TEST_CASE("HttpRequestParser - POST with Content-Length") {
    HttpRequestParser parser;

    const char* request =
        "POST /rpc HTTP/1.1\r\n"
        "Host: localhost:8080\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: 13\r\n"
        "\r\n"
        "{\"test\": 123}";  // Fixed: Added space to match Content-Length: 13

    parser.feed(asSpan(request));

    FL_CHECK(parser.isComplete());

    auto req = parser.getRequest();
    FL_REQUIRE(req);
    FL_CHECK(req->method == "POST");
    FL_CHECK(req->uri == "/rpc");
    FL_CHECK(req->version == "HTTP/1.1");
    FL_CHECK(req->headers.size() == 3);
    FL_CHECK(req->headers.at("Content-Type") == "application/json");
    FL_CHECK(req->headers.at("Content-Length") == "13");
    FL_CHECK(req->body.size() == 13);

    fl::string body(reinterpret_cast<const char*>(req->body.data()), req->body.size());
    FL_CHECK(body == "{\"test\": 123}");
}

FL_TEST_CASE("HttpRequestParser - POST with chunked encoding") {
    HttpRequestParser parser;

    const char* request =
        "POST /rpc HTTP/1.1\r\n"
        "Host: localhost\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n"
        "7\r\n"
        "{\"test\"\r\n"
        "6\r\n"
        ": 123}\r\n"  // Fixed: Added space to make chunk exactly 6 bytes
        "0\r\n"
        "\r\n";

    parser.feed(asSpan(request));

    FL_CHECK(parser.isComplete());

    auto req = parser.getRequest();
    FL_REQUIRE(req);
    FL_CHECK(req->method == "POST");
    FL_CHECK(req->uri == "/rpc");
    FL_CHECK(req->headers.at("Transfer-Encoding") == "chunked");
    FL_CHECK(req->body.size() == 13);

    fl::string body(reinterpret_cast<const char*>(req->body.data()), req->body.size());
    FL_CHECK(body == "{\"test\": 123}");
}

FL_TEST_CASE("HttpRequestParser - Incremental parsing") {
    HttpRequestParser parser;

    // Feed request in small chunks
    const char* part1 = "POST /rpc";
    const char* part2 = " HTTP/1.1\r\n";
    const char* part3 = "Content-Length: 5\r\n";
    const char* part4 = "\r\n";
    const char* part5 = "hello";

    parser.feed(asSpan(part1));
    FL_CHECK_FALSE(parser.isComplete());

    parser.feed(asSpan(part2));
    FL_CHECK_FALSE(parser.isComplete());

    parser.feed(asSpan(part3));
    FL_CHECK_FALSE(parser.isComplete());

    parser.feed(asSpan(part4));
    FL_CHECK_FALSE(parser.isComplete());

    parser.feed(asSpan(part5));
    FL_CHECK(parser.isComplete());

    auto req = parser.getRequest();
    FL_REQUIRE(req);
    FL_CHECK(req->method == "POST");
    FL_CHECK(req->uri == "/rpc");

    fl::string body(reinterpret_cast<const char*>(req->body.data()), req->body.size());
    FL_CHECK(body == "hello");
}

FL_TEST_CASE("HttpRequestParser - Case-insensitive headers") {
    HttpRequestParser parser;

    const char* request =
        "GET / HTTP/1.1\r\n"
        "content-type: text/html\r\n"
        "Content-Length: 0\r\n"
        "HOST: localhost\r\n"
        "\r\n";

    parser.feed(asSpan(request));

    FL_CHECK(parser.isComplete());

    auto req = parser.getRequest();
    FL_REQUIRE(req);
    FL_CHECK(req->headers.size() == 3);
}

FL_TEST_CASE("HttpRequestParser - Multiple headers with same name") {
    HttpRequestParser parser;

    const char* request =
        "GET / HTTP/1.1\r\n"
        "Accept: text/html\r\n"
        "Accept: application/json\r\n"
        "\r\n";

    parser.feed(asSpan(request));

    FL_CHECK(parser.isComplete());

    auto req = parser.getRequest();
    FL_REQUIRE(req);
    // Note: Current implementation stores last value
    FL_CHECK(req->headers.at("Accept") == "application/json");
}

FL_TEST_CASE("HttpRequestParser - Reset after parsing") {
    HttpRequestParser parser;

    const char* request1 =
        "GET /first HTTP/1.1\r\n"
        "\r\n";

    parser.feed(asSpan(request1));
    FL_CHECK(parser.isComplete());

    auto req1 = parser.getRequest();
    FL_REQUIRE(req1);
    FL_CHECK(req1->uri == "/first");

    // Parser should auto-reset after getRequest()
    FL_CHECK_FALSE(parser.isComplete());

    const char* request2 =
        "GET /second HTTP/1.1\r\n"
        "\r\n";

    parser.feed(asSpan(request2));
    FL_CHECK(parser.isComplete());

    auto req2 = parser.getRequest();
    FL_REQUIRE(req2);
    FL_CHECK(req2->uri == "/second");
}

FL_TEST_CASE("HttpResponseParser - Simple 200 OK response") {
    HttpResponseParser parser;

    const char* response =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: application/json\r\n"
        "\r\n";

    parser.feed(asSpan(response));

    FL_CHECK(parser.isComplete());

    auto res = parser.getResponse();
    FL_REQUIRE(res);
    FL_CHECK(res->version == "HTTP/1.1");
    FL_CHECK(res->statusCode == 200);
    FL_CHECK(res->reasonPhrase == "OK");
    FL_CHECK(res->headers.size() == 1);
    FL_CHECK(res->headers.at("Content-Type") == "application/json");
    FL_CHECK(res->body.empty());
}

FL_TEST_CASE("HttpResponseParser - 404 Not Found") {
    HttpResponseParser parser;

    const char* response =
        "HTTP/1.1 404 Not Found\r\n"
        "Content-Length: 9\r\n"
        "\r\n"
        "Not found";

    parser.feed(asSpan(response));

    FL_CHECK(parser.isComplete());

    auto res = parser.getResponse();
    FL_REQUIRE(res);
    FL_CHECK(res->statusCode == 404);
    FL_CHECK(res->reasonPhrase == "Not Found");
    FL_CHECK(res->body.size() == 9);

    fl::string body(reinterpret_cast<const char*>(res->body.data()), res->body.size());
    FL_CHECK(body == "Not found");
}

FL_TEST_CASE("HttpResponseParser - Response with chunked encoding") {
    HttpResponseParser parser;

    const char* response =
        "HTTP/1.1 200 OK\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n"
        "5\r\n"
        "hello\r\n"
        "6\r\n"
        " world\r\n"
        "0\r\n"
        "\r\n";

    parser.feed(asSpan(response));

    FL_CHECK(parser.isComplete());

    auto res = parser.getResponse();
    FL_REQUIRE(res);
    FL_CHECK(res->statusCode == 200);
    FL_CHECK(res->headers.at("Transfer-Encoding") == "chunked");
    FL_CHECK(res->body.size() == 11);

    fl::string body(reinterpret_cast<const char*>(res->body.data()), res->body.size());
    FL_CHECK(body == "hello world");
}

FL_TEST_CASE("HttpResponseParser - Incremental parsing") {
    HttpResponseParser parser;

    const char* part1 = "HTTP/1.1 ";
    const char* part2 = "200 OK\r\n";
    const char* part3 = "Content-Length: 3\r\n";
    const char* part4 = "\r\n";
    const char* part5 = "abc";

    parser.feed(asSpan(part1));
    FL_CHECK_FALSE(parser.isComplete());

    parser.feed(asSpan(part2));
    FL_CHECK_FALSE(parser.isComplete());

    parser.feed(asSpan(part3));
    FL_CHECK_FALSE(parser.isComplete());

    parser.feed(asSpan(part4));
    FL_CHECK_FALSE(parser.isComplete());

    parser.feed(asSpan(part5));
    FL_CHECK(parser.isComplete());

    auto res = parser.getResponse();
    FL_REQUIRE(res);
    FL_CHECK(res->statusCode == 200);

    fl::string body(reinterpret_cast<const char*>(res->body.data()), res->body.size());
    FL_CHECK(body == "abc");
}

FL_TEST_CASE("HttpResponseParser - Status code without reason phrase") {
    HttpResponseParser parser;

    const char* response =
        "HTTP/1.1 204\r\n"
        "\r\n";

    parser.feed(asSpan(response));

    FL_CHECK(parser.isComplete());

    auto res = parser.getResponse();
    FL_REQUIRE(res);
    FL_CHECK(res->statusCode == 204);
    FL_CHECK(res->reasonPhrase.empty());
}

FL_TEST_CASE("HttpResponseParser - Reset after parsing") {
    HttpResponseParser parser;

    const char* response1 =
        "HTTP/1.1 200 OK\r\n"
        "\r\n";

    parser.feed(asSpan(response1));
    FL_CHECK(parser.isComplete());

    auto res1 = parser.getResponse();
    FL_REQUIRE(res1);
    FL_CHECK(res1->statusCode == 200);

    // Parser should auto-reset after getResponse()
    FL_CHECK_FALSE(parser.isComplete());

    const char* response2 =
        "HTTP/1.1 404 Not Found\r\n"
        "\r\n";

    parser.feed(asSpan(response2));
    FL_CHECK(parser.isComplete());

    auto res2 = parser.getResponse();
    FL_REQUIRE(res2);
    FL_CHECK(res2->statusCode == 404);
}

FL_TEST_CASE("HttpResponseParser - Large chunked response") {
    HttpResponseParser parser;

    const char* response =
        "HTTP/1.1 200 OK\r\n"
        "Transfer-Encoding: chunked\r\n"
        "\r\n"
        "100\r\n";  // 256 bytes

    parser.feed(asSpan(response));

    // Create 256-byte chunk
    fl::vector<uint8_t> largeChunk(256, 'A');
    parser.feed(largeChunk);

    const char* trailer = "\r\n0\r\n\r\n";
    parser.feed(asSpan(trailer));

    FL_CHECK(parser.isComplete());

    auto res = parser.getResponse();
    FL_REQUIRE(res);
    FL_CHECK(res->body.size() == 256);
    FL_CHECK(res->body[0] == 'A');
    FL_CHECK(res->body[255] == 'A');
}

FL_TEST_CASE("HttpRequestParser - Header value trimming") {
    HttpRequestParser parser;

    const char* request =
        "GET / HTTP/1.1\r\n"
        "Host:   localhost   \r\n"
        "Accept:text/html\r\n"
        "\r\n";

    parser.feed(asSpan(request));

    FL_CHECK(parser.isComplete());

    auto req = parser.getRequest();
    FL_REQUIRE(req);
    FL_CHECK(req->headers.at("Host") == "localhost");
    FL_CHECK(req->headers.at("Accept") == "text/html");
}

FL_TEST_CASE("HttpResponseParser - Header value trimming") {
    HttpResponseParser parser;

    const char* response =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type:  application/json  \r\n"
        "Server:nginx\r\n"
        "\r\n";

    parser.feed(asSpan(response));

    FL_CHECK(parser.isComplete());

    auto res = parser.getResponse();
    FL_REQUIRE(res);
    FL_CHECK(res->headers.at("Content-Type") == "application/json");
    FL_CHECK(res->headers.at("Server") == "nginx");
}

FL_TEST_CASE("HttpRequestParser - Rejects invalid, overflowing, and conflicting Content-Length (#5875)") {
    const char* badRequests[] = {
        "POST / HTTP/1.1\r\nContent-Length: 4294967301\r\n\r\nhello",
        "POST / HTTP/1.1\r\nContent-Length: 18446744073709551621\r\n\r\nhello",
        "POST / HTTP/1.1\r\nContent-Length: -5\r\n\r\nhello",
        "POST / HTTP/1.1\r\nContent-Length: +5\r\n\r\nhello",
        "POST / HTTP/1.1\r\nContent-Length: 5x\r\n\r\nhello",
        "POST / HTTP/1.1\r\nContent-Length: \r\n\r\nhello",
        "POST / HTTP/1.1\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\nhello",
        "POST / HTTP/1.1\r\nContent-Length: 5\r\ncontent-length: 6\r\n\r\nhello",
        "POST / HTTP/1.1\r\nContent-Length: 5\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
        "GET / HTTP/1.1\r\nContent-Length: 0\r\nTRANSFER-ENCODING: identity\r\n\r\n",
        "POST / HTTP/1.1\r\nContent-Length: 5\r\nTransfer-Encoding: gzip\r\n\r\nhello",
        "POST / HTTP/1.1\r\nTransfer-Encoding: chunked\r\n\r\n5x\r\nhello\r\n0\r\n\r\n",
    };

    for (const char* req : badRequests) {
        HttpRequestParser parser;
        parser.feed(asSpan(req));
        FL_CHECK_TRUE(parser.isComplete());
        FL_CHECK_TRUE(parser.hasError());
        FL_CHECK_FALSE(parser.getRequest());
        FL_CHECK_FALSE(parser.hasError());
    }

    // Identical duplicate Content-Length values are valid per RFC 9112.
    HttpRequestParser parser;
    const char* dupSame =
        "POST / HTTP/1.1\r\nContent-Length: 5\r\ncontent-length: 5\r\n\r\nhello";
    parser.feed(asSpan(dupSame));
    FL_CHECK_TRUE(parser.isComplete());
    FL_CHECK_FALSE(parser.hasError());
    auto ok = parser.getRequest();
    FL_REQUIRE(ok);
    FL_CHECK_EQ(ok->body.size(), size_t(5));

    // Parser remains reusable after rejecting a bad request.
    parser.feed(asSpan("POST / HTTP/1.1\r\nContent-Length: -1\r\n\r\n"));
    FL_CHECK_TRUE(parser.isComplete());
    FL_CHECK_TRUE(parser.hasError());
    FL_CHECK_FALSE(parser.getRequest());
    parser.feed(asSpan("GET /ok HTTP/1.1\r\n\r\n"));
    FL_CHECK_TRUE(parser.isComplete());
    FL_CHECK_FALSE(parser.hasError());
    auto recovered = parser.getRequest();
    FL_REQUIRE(recovered);
    FL_CHECK_EQ(recovered->uri, fl::string("/ok"));
}

FL_TEST_CASE("HttpResponseParser - Rejects invalid status codes and Content-Length (#5875)") {
    const char* badResponses[] = {
        "HTTP/1.1 4294967496 OK\r\n\r\n",
        "HTTP/1.1 200x OK\r\n\r\n",
        "HTTP/1.1 -200 OK\r\n\r\n",
        "HTTP/1.1 0200 OK\r\n\r\n",
        "HTTP/1.1 99 OK\r\n\r\n",
        "HTTP/1.1 600 OK\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 4294967301\r\n\r\nhello",
        "HTTP/1.1 200 OK\r\nContent-Length: 18446744073709551621\r\n\r\nhello",
        "HTTP/1.1 200 OK\r\nContent-Length: -5\r\n\r\nhello",
        "HTTP/1.1 200 OK\r\nContent-Length: +5\r\n\r\nhello",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nContent-Length: 6\r\n\r\nhello",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nTransfer-Encoding: chunked\r\n\r\n0\r\n\r\n",
        "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nTransfer-Encoding: gzip\r\n\r\nhello",
        "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5x\r\nhello\r\n0\r\n\r\n",
    };

    for (const char* resp : badResponses) {
        HttpResponseParser parser;
        parser.feed(asSpan(resp));
        FL_CHECK_TRUE(parser.isComplete());
        FL_CHECK_TRUE(parser.hasError());
        FL_CHECK_FALSE(parser.getResponse());
        FL_CHECK_FALSE(parser.hasError());
    }
}


namespace {
// Feeds `message` with `allowed` allocations, for every `allowed` until nothing
// is refused. A message accepted without error must have all of its headers.
template <class Parser>
void checkHeaderRefusal(const char *head) {
    fl::string message = head;
    for (int i = 0; i < 20; ++i) {
        message += "X-";
        message += fl::to_string(i);
        message += ": v\r\n";
    }
    message += "\r\n";

    bool sawError = false;
    bool complete = false;
    for (int allowed = 0; allowed < 4096 && !complete; ++allowed) {
        Parser parser;
        bool refused;
        {
            fl_test::MallocBudget budget(allowed);
            parser.feed(asSpan(message.c_str()));
            refused = budget.refused();
        }
        if (parser.isComplete() && parser.hasError()) {
            sawError = true;
            FL_CHECK(!take(parser));  // nothing partial is handed out
            parser.feed(asSpan(message.c_str()));
            FL_CHECK(parser.isComplete());
            FL_CHECK_FALSE(parser.hasError());
        }
        // Anything accepted, refusal or not, is whole.
        bool accepted = false;
        if (parser.isComplete() && !parser.hasError()) {
            auto parsed = take(parser);
            FL_REQUIRE(parsed);
            FL_CHECK_EQ(parsed->headers.size(), 20u);
            accepted = true;
        }
        if (!refused) {
            complete = true;
            FL_CHECK(accepted);
        }
    }
    FL_CHECK(complete);
    FL_CHECK(sawError);
}
} // namespace

FL_TEST_CASE("HttpRequestParser fails a request whose header cannot be stored #5941") {
    checkHeaderRefusal<HttpRequestParser>("GET / HTTP/1.1\r\n");
}

FL_TEST_CASE("HttpResponseParser fails a response whose header cannot be stored #5941") {
    checkHeaderRefusal<HttpResponseParser>("HTTP/1.1 200 OK\r\n");
}

} // FL_TEST_FILE
