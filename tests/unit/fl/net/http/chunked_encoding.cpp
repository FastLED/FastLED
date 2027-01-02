#include "fl/stl/malloc.h"
#include "fl/stl/chrono.h"
#include "test.h"
#include "fl/net/http/chunked_encoding.h"

FL_TEST_FILE(FL_FILEPATH) {

// Helper: wrap a C string as a span for feed()
static fl::span<const uint8_t> asSpan(const char* s, size_t len) {
    return fl::span<const uint8_t>(reinterpret_cast<const uint8_t*>(s), len); // ok reinterpret cast
}
static fl::span<const uint8_t> asSpan(const char* s) {
    return asSpan(s, fl::strlen(s));
}


FL_TEST_CASE("ChunkedReader: Parse single chunk") {
    fl::net::http::ChunkedReader reader;

    // Feed chunk: "5\r\nHello\r\n"
    const char* data = "5\r\nHello\r\n";
    reader.feed(asSpan(data));

    FL_REQUIRE(reader.hasChunk());
    FL_REQUIRE(reader.nextChunkSize() == 5);
    uint8_t buf[64];
    auto result = reader.readChunk(buf);
    FL_REQUIRE(result.hasData());
    FL_REQUIRE(result.mData.size() == 5);
    FL_REQUIRE(fl::memcmp(result.mData.data(), "Hello", 5) == 0);
    FL_REQUIRE(!reader.hasChunk());
}

FL_TEST_CASE("ChunkedReader: Parse multiple chunks") {
    fl::net::http::ChunkedReader reader;

    // Feed chunks: "5\r\nHello\r\n5\r\nWorld\r\n"
    const char* data = "5\r\nHello\r\n5\r\nWorld\r\n";
    reader.feed(asSpan(data));

    uint8_t buf[64];

    FL_REQUIRE(reader.hasChunk());
    auto r1 = reader.readChunk(buf);
    FL_REQUIRE(r1.hasData());
    FL_REQUIRE(r1.mData.size() == 5);
    FL_REQUIRE(fl::memcmp(r1.mData.data(), "Hello", 5) == 0);

    FL_REQUIRE(reader.hasChunk());
    auto r2 = reader.readChunk(buf);
    FL_REQUIRE(r2.hasData());
    FL_REQUIRE(r2.mData.size() == 5);
    FL_REQUIRE(fl::memcmp(r2.mData.data(), "World", 5) == 0);

    FL_REQUIRE(!reader.hasChunk());
}

FL_TEST_CASE("ChunkedReader: Parse final chunk") {
    fl::net::http::ChunkedReader reader;

    // Feed chunks: "5\r\nHello\r\n0\r\n\r\n"
    const char* data = "5\r\nHello\r\n0\r\n\r\n";
    reader.feed(asSpan(data));

    uint8_t buf[64];

    FL_REQUIRE(reader.hasChunk());
    auto r = reader.readChunk(buf);
    FL_REQUIRE(r.hasData());
    FL_REQUIRE(r.mData.size() == 5);
    FL_REQUIRE(fl::memcmp(r.mData.data(), "Hello", 5) == 0);

    FL_REQUIRE(!reader.hasChunk());
    FL_REQUIRE(reader.isFinal());

    // Reading again should return final
    auto r2 = reader.readChunk(buf);
    FL_REQUIRE(r2.isFinal());
    FL_REQUIRE(r2.mData.size() == 0);
}

FL_TEST_CASE("ChunkedReader: Parse incremental chunks") {
    fl::net::http::ChunkedReader reader;

    // Feed data incrementally
    reader.feed(asSpan("5", 1));
    FL_REQUIRE(!reader.hasChunk());

    reader.feed(asSpan("\r\n", 2));
    FL_REQUIRE(!reader.hasChunk());

    reader.feed(asSpan("Hel", 3));
    FL_REQUIRE(!reader.hasChunk());

    reader.feed(asSpan("lo", 2));
    FL_REQUIRE(!reader.hasChunk());

    reader.feed(asSpan("\r\n", 2));
    FL_REQUIRE(reader.hasChunk());

    uint8_t buf[64];
    auto r = reader.readChunk(buf);
    FL_REQUIRE(r.hasData());
    FL_REQUIRE(r.mData.size() == 5);
    FL_REQUIRE(fl::memcmp(r.mData.data(), "Hello", 5) == 0);
}

FL_TEST_CASE("ChunkedReader: Parse chunk with hex size") {
    fl::net::http::ChunkedReader reader;

    // Feed chunk: "a\r\n0123456789\r\n" (10 bytes)
    const char* data = "a\r\n0123456789\r\n";
    reader.feed(asSpan(data));

    uint8_t buf[64];
    FL_REQUIRE(reader.hasChunk());
    auto r = reader.readChunk(buf);
    FL_REQUIRE(r.hasData());
    FL_REQUIRE(r.mData.size() == 10);
    FL_REQUIRE(fl::memcmp(r.mData.data(), "0123456789", 10) == 0);
}

FL_TEST_CASE("ChunkedReader: Parse chunk with uppercase hex") {
    fl::net::http::ChunkedReader reader;

    // Feed chunk: "A\r\n0123456789\r\n" (10 bytes)
    const char* data = "A\r\n0123456789\r\n";
    reader.feed(asSpan(data));

    uint8_t buf[64];
    FL_REQUIRE(reader.hasChunk());
    auto r = reader.readChunk(buf);
    FL_REQUIRE(r.hasData());
    FL_REQUIRE(r.mData.size() == 10);
}

FL_TEST_CASE("ChunkedReader: Parse chunk with extensions (ignore)") {
    fl::net::http::ChunkedReader reader;

    // Feed chunk: "5;name=value\r\nHello\r\n"
    const char* data = "5;name=value\r\nHello\r\n";
    reader.feed(asSpan(data));

    uint8_t buf[64];
    FL_REQUIRE(reader.hasChunk());
    auto r = reader.readChunk(buf);
    FL_REQUIRE(r.hasData());
    FL_REQUIRE(r.mData.size() == 5);
    FL_REQUIRE(fl::memcmp(r.mData.data(), "Hello", 5) == 0);
}

FL_TEST_CASE("ChunkedReader: Buffer too small returns NO_DATA") {
    fl::net::http::ChunkedReader reader;

    const char* data = "5\r\nHello\r\n";
    reader.feed(asSpan(data));

    FL_REQUIRE(reader.hasChunk());

    // Buffer too small
    uint8_t tinyBuf[2];
    auto r = reader.readChunk(tinyBuf);
    FL_REQUIRE(!r.hasData());
    FL_REQUIRE(r.mData.size() == 0);

    // Chunk is still available
    FL_REQUIRE(reader.hasChunk());

    // Now read with adequate buffer
    uint8_t buf[64];
    r = reader.readChunk(buf);
    FL_REQUIRE(r.hasData());
    FL_REQUIRE(r.mData.size() == 5);
}

FL_TEST_CASE("ChunkedReader: Reset state") {
    fl::net::http::ChunkedReader reader;

    // Feed chunk
    const char* data = "5\r\nHello\r\n";
    reader.feed(asSpan(data));
    FL_REQUIRE(reader.hasChunk());

    // Reset
    reader.reset();
    FL_REQUIRE(!reader.hasChunk());
    FL_REQUIRE(!reader.isFinal());
}

FL_TEST_CASE("ChunkedWriter: Write single chunk") {
    fl::net::http::ChunkedWriter writer;

    // Write chunk "Hello"
    const char* data = "Hello";
    uint8_t buf[64];
    size_t written = writer.writeChunk(asSpan(data), fl::span<uint8_t>(buf, sizeof(buf)));

    // Expected: "5\r\nHello\r\n"
    const char* expected = "5\r\nHello\r\n";
    FL_REQUIRE(written == fl::strlen(expected));
    FL_REQUIRE(fl::memcmp(buf, expected, written) == 0);
}

FL_TEST_CASE("ChunkedWriter: Write final chunk") {
    fl::net::http::ChunkedWriter writer;

    uint8_t buf[64];
    size_t written = writer.writeFinal(fl::span<uint8_t>(buf, sizeof(buf)));

    // Expected: "0\r\n\r\n"
    const char* expected = "0\r\n\r\n";
    FL_REQUIRE(written == fl::strlen(expected));
    FL_REQUIRE(fl::memcmp(buf, expected, written) == 0);
}

FL_TEST_CASE("ChunkedWriter: Write large chunk") {
    fl::net::http::ChunkedWriter writer;

    // Write 256 bytes
    fl::vector<uint8_t> data(256, 'A');
    uint8_t buf[512];
    size_t written = writer.writeChunk(data, fl::span<uint8_t>(buf, sizeof(buf)));

    // Expected: "100\r\n<256 bytes>\r\n"
    FL_REQUIRE(written == 5 + 256 + 2);  // "100\r\n" + data + "\r\n"
    FL_REQUIRE(buf[0] == '1');
    FL_REQUIRE(buf[1] == '0');
    FL_REQUIRE(buf[2] == '0');
    FL_REQUIRE(buf[3] == '\r');
    FL_REQUIRE(buf[4] == '\n');
    FL_REQUIRE(buf[written - 2] == '\r');
    FL_REQUIRE(buf[written - 1] == '\n');
}

FL_TEST_CASE("ChunkedWriter: Buffer too small returns 0") {
    fl::net::http::ChunkedWriter writer;

    const char* data = "Hello";
    uint8_t tinyBuf[3];
    size_t written = writer.writeChunk(asSpan(data), fl::span<uint8_t>(tinyBuf, sizeof(tinyBuf)));
    FL_REQUIRE(written == 0);
}

FL_TEST_CASE("ChunkedReader/Writer: Round-trip test") {
    fl::net::http::ChunkedWriter writer;
    fl::net::http::ChunkedReader reader;

    // Write chunks into buffers
    const char* data1 = "Hello";
    const char* data2 = "World";
    uint8_t wbuf1[64], wbuf2[64], wbuf3[64];
    size_t w1 = writer.writeChunk(asSpan(data1), fl::span<uint8_t>(wbuf1, sizeof(wbuf1)));
    size_t w2 = writer.writeChunk(asSpan(data2), fl::span<uint8_t>(wbuf2, sizeof(wbuf2)));
    size_t w3 = writer.writeFinal(fl::span<uint8_t>(wbuf3, sizeof(wbuf3)));

    // Concatenate chunks
    fl::vector<uint8_t> combined;
    combined.insert(combined.end(), wbuf1, wbuf1 + w1);
    combined.insert(combined.end(), wbuf2, wbuf2 + w2);
    combined.insert(combined.end(), wbuf3, wbuf3 + w3);

    // Feed to reader
    reader.feed(combined);

    // Read chunks
    uint8_t rbuf[64];

    FL_REQUIRE(reader.hasChunk());
    auto r1 = reader.readChunk(rbuf);
    FL_REQUIRE(r1.hasData());
    FL_REQUIRE(r1.mData.size() == 5);
    FL_REQUIRE(fl::memcmp(r1.mData.data(), "Hello", 5) == 0);

    FL_REQUIRE(reader.hasChunk());
    auto r2 = reader.readChunk(rbuf);
    FL_REQUIRE(r2.hasData());
    FL_REQUIRE(r2.mData.size() == 5);
    FL_REQUIRE(fl::memcmp(r2.mData.data(), "World", 5) == 0);

    FL_REQUIRE(!reader.hasChunk());
    FL_REQUIRE(reader.isFinal());
}

FL_TEST_CASE("ChunkedReader: Rejects invalid, signed, and overflowing hex sizes (#5875)") {
    const char* badChunks[] = {
        "10000000000000005\r\nHello\r\n",  // 2^64 + 5
        "100000005\r\nHello\r\n",          // 2^32 + 5 (overflows 32-bit size_t)
        "-5\r\nHello\r\n",
        "+5\r\nHello\r\n",
        "5x\r\nHello\r\n",
        "5 \r\nHello\r\n",                 // trailing WS without ';' (RFC 9112 §7.1.1)
        "5\t\r\nHello\r\n",                // trailing HTAB without ';'
        "\r\nHello\r\n",
        " ;ext=1\r\nHello\r\n",
    };

    for (const char* chunk : badChunks) {
        fl::net::http::ChunkedReader reader;
        reader.feed(asSpan(chunk));
        if (sizeof(size_t) == 4 || fl::string(chunk).find("100000005") == fl::string::npos) {
            FL_CHECK_FALSE(reader.hasChunk());
            FL_CHECK_FALSE(reader.isFinal());
            FL_CHECK(reader.hasError());
            // Sticky until reset(); subsequent feeds do not recover.
            reader.feed(asSpan("5\r\nHello\r\n"));
            FL_CHECK_FALSE(reader.hasChunk());
            FL_CHECK(reader.hasError());
            reader.reset();
            FL_CHECK_FALSE(reader.hasError());
            reader.feed(asSpan("5\r\nHello\r\n"));
            FL_CHECK(reader.hasChunk());
        }
    }

    // Incomplete chunk-size line does NOT set hasError().
    {
        fl::net::http::ChunkedReader partial;
        partial.feed(asSpan("5"));
        FL_CHECK_FALSE(partial.hasError());
        FL_CHECK_FALSE(partial.hasChunk());
        partial.feed(asSpan("\r\nHello\r\n"));
        FL_CHECK_FALSE(partial.hasError());
        FL_REQUIRE(partial.hasChunk());
        FL_CHECK_EQ(partial.nextChunkSize(), size_t(5));
    }

    // Trailing OWS before chunk extension is valid per RFC 9112.
    fl::net::http::ChunkedReader reader;
    reader.feed(asSpan("5 \t;ext=1\r\nHello\r\n"));
    FL_CHECK_FALSE(reader.hasError());
    FL_REQUIRE(reader.hasChunk());
    FL_CHECK_EQ(reader.nextChunkSize(), size_t(5));
}

FL_TEST_CASE("chunked many chunks have bounded allocation work") {
    fl::string wire;
    for (int i = 0; i < 2000; ++i) wire += "1\r\nx\r\n";
    wire += "0\r\n\r\n";
    static size_t allocated;
    allocated = 0;
    fl::libc_impl::set_malloc_hook([](size_t n) { allocated += n; return true; });
    fl::net::http::ChunkedReader reader;
    reader.feed(asSpan(wire.c_str(), wire.size()));
    size_t count = 0;
    fl::u8 out[1];
    while (reader.hasChunk()) {
        if (reader.readChunk(out).hasData()) ++count;
    }
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK_EQ(count, 2000);
    FL_CHECK_TRUE(reader.isFinal());
    FL_CHECK_LT(allocated, 4u * 1024 * 1024);
}
FL_TEST_CASE("chunked large chunk delivered in small pieces") {
    fl::net::http::ChunkedReader reader;
    reader.feed(asSpan("200000\r\n"));
    fl::string piece(1024, 'x');
    static size_t allocated;
    allocated = 0;
    fl::libc_impl::set_malloc_hook([](size_t n) { allocated += n; return true; });
    for (int i = 0; i < 2048; ++i) reader.feed(asSpan(piece.c_str(), piece.size()));
    reader.feed(asSpan("\r\n0\r\n\r\n"));
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_REQUIRE(reader.hasChunk());
    FL_CHECK_EQ(reader.nextChunkSize(), 2u * 1024 * 1024);
    FL_CHECK_TRUE(reader.isFinal());
    FL_CHECK_LT(allocated, 32u * 1024 * 1024);
}

FL_TEST_CASE("chunked size extension and trailers across small feeds") {
    fl::net::http::ChunkedReader reader;
    fl::string wire = "1;name=";
    wire += fl::string(131072, 'x');
    wire += "\r\nz\r\n0\r\nTrailer: ";
    wire += fl::string(131072, 'y');
    wire += "\r\n\r\n";
    const auto start = fl::chrono::steady_clock::now();
    for (size_t i = 0; i < wire.size(); ++i) reader.feed(asSpan(wire.c_str() + i, 1));
    FL_CHECK_LT(fl::chrono::duration_cast<fl::chrono::seconds>(fl::chrono::steady_clock::now() - start).count(), 10);
    FL_REQUIRE(reader.hasChunk());
    fl::u8 out[1];
    FL_REQUIRE_TRUE(reader.readChunk(out).hasData());
    FL_CHECK_EQ(out[0], 'z');
    FL_CHECK_TRUE(reader.isFinal());
    reader.reset();
    reader.feed(asSpan("1\r\na\r\n0\r\n\r\n"));
    FL_CHECK_TRUE(reader.isFinal());
}
FL_TEST_CASE("chunked feed and drain keeps queue storage bounded") {
    fl::net::http::ChunkedReader reader;
    static size_t largest;
    largest = 0;
    fl::libc_impl::set_malloc_hook([](size_t n) {
        if (n > largest) largest = n;
        return true;
    });
    fl::u8 out[1];
    bool valid = true;
    for (int i = 0; i < 100000; ++i) {
        reader.feed(asSpan("1\r\nx\r\n"));
        if (!reader.readChunk(out).hasData() || out[0] != 'x') valid = false;
    }
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK_TRUE(valid);
    FL_CHECK_LE(largest, 4096u);
}
} // FL_TEST_FILE
