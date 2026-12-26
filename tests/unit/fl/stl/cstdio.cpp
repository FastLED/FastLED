// Unit tests for fl::readStringUntil and fl::sstream integration
// Tests the new readline API with sstream buffer

#include "fl/stl/chrono.h"
#include "fl/stl/cstdio.h"
#include "fl/stl/cstring.h"
#include "fl/stl/function.h"
#include "fl/stl/optional.h"
#include "fl/stl/stdint.h"
#include "fl/stl/stdio.h"
#include "fl/stl/string.h"
#include "fl/stl/strstream.h"
#include "fl/stl/vector.h"
#include "fl/system/serial.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("fl::readStringUntil basic") {
    // Inject simple read handler that returns "hello\n"
    const char* testData = "hello\n";
    size_t pos = 0;

    fl::inject_available_handler([&]() {
        return (pos < fl::strlen(testData)) ? 1 : 0;
    });

    fl::inject_read_handler([&]() {
        return (pos < fl::strlen(testData)) ? testData[pos++] : -1;
    });

    // Test readStringUntil directly to sstream
    fl::sstream buffer;
    bool success = fl::readStringUntil(buffer, '\n', '\r', fl::nullopt);

    FL_CHECK(success);
    FL_CHECK_EQ(buffer.str(), "hello");

    fl::clear_io_handlers();
}

FL_TEST_CASE("fl::readStringUntil with skipChar") {
    // Inject handler that returns "hello\r\nworld\n" (Windows line ending)
    const char* testData = "hello\r\nworld\n";
    size_t pos = 0;

    fl::inject_available_handler([&]() {
        return (pos < fl::strlen(testData)) ? 1 : 0;
    });

    fl::inject_read_handler([&]() {
        return (pos < fl::strlen(testData)) ? testData[pos++] : -1;
    });

    // Read first line - should skip '\r' and stop at first '\n'
    fl::sstream buffer;
    bool success = fl::readStringUntil(buffer, '\n', '\r', fl::nullopt);

    FL_CHECK(success);
    FL_CHECK_EQ(buffer.str(), "hello");  // '\r' should be skipped

    // Read second line - pos should auto-advance from first read
    buffer.clear();
    success = fl::readStringUntil(buffer, '\n', '\r', fl::nullopt);

    FL_CHECK(success);
    FL_CHECK_EQ(buffer.str(), "world");

    fl::clear_io_handlers();
}

FL_TEST_CASE("fl::readLine delegation") {
    // Inject handler that returns "test data\n"
    const char* testData = "test data\n";
    size_t pos = 0;

    fl::inject_available_handler([&]() {
        return (pos < fl::strlen(testData)) ? 1 : 0;
    });

    fl::inject_read_handler([&]() {
        return (pos < fl::strlen(testData)) ? testData[pos++] : -1;
    });

    // Test readLine which delegates to readStringUntil
    auto result = fl::readLine('\n', '\r', fl::nullopt);

    FL_CHECK(result.has_value());
    FL_CHECK_EQ(result.value(), "test data");

    fl::clear_io_handlers();
}

FL_TEST_CASE("fl::readLine trims whitespace") {
    // Inject handler that returns "  hello world  \n" (spaces before and after)
    const char* testData = "  hello world  \n";
    size_t pos = 0;

    fl::inject_available_handler([&]() {
        return (pos < fl::strlen(testData)) ? 1 : 0;
    });

    fl::inject_read_handler([&]() {
        return (pos < fl::strlen(testData)) ? testData[pos++] : -1;
    });

    // readLine should trim whitespace
    auto result = fl::readLine('\n', '\r', fl::nullopt);

    FL_CHECK(result.has_value());
    FL_CHECK_EQ(result.value(), "hello world");

    fl::clear_io_handlers();
}

FL_TEST_CASE("fl::readStringUntil empty line") {
    // Inject handler that returns just delimiter
    const char* testData = "\n";
    size_t pos = 0;

    fl::inject_available_handler([&]() {
        return (pos < fl::strlen(testData)) ? 1 : 0;
    });

    fl::inject_read_handler([&]() {
        return (pos < fl::strlen(testData)) ? testData[pos++] : -1;
    });

    // Should return empty string (but success=true)
    fl::sstream buffer;
    bool success = fl::readStringUntil(buffer, '\n', '\r', fl::nullopt);

    FL_CHECK(success);
    FL_CHECK_EQ(buffer.str(), "");

    fl::clear_io_handlers();
}

FL_TEST_CASE("fl::printf %lu format test") {
    // Test that %lu now works correctly (length modifier is skipped)
    char buf[128];
    fl::u32 value = 4294967295U;
    fl::snprintf(buf, sizeof(buf), "Value: %lu", static_cast<unsigned long>(value));

    fl::string result(buf);
    fl::string expected = "Value: 4294967295";

    FL_CHECK_EQ(result, expected);
}

FL_TEST_CASE("fl::printf octal format") {
    char buf[128];

    // Basic octal
    fl::snprintf(buf, sizeof(buf), "%o", 8);
    FL_CHECK_EQ(fl::string(buf), "10");

    fl::snprintf(buf, sizeof(buf), "%o", 64);
    FL_CHECK_EQ(fl::string(buf), "100");

    fl::snprintf(buf, sizeof(buf), "%o", 0);
    FL_CHECK_EQ(fl::string(buf), "0");

    fl::snprintf(buf, sizeof(buf), "%o", 255);
    FL_CHECK_EQ(fl::string(buf), "377");
}

FL_TEST_CASE("fl::printf width specifier") {
    char buf[128];

    // Right-aligned with spaces (default)
    fl::snprintf(buf, sizeof(buf), "%5d", 42);
    FL_CHECK_EQ(fl::string(buf), "   42");

    fl::snprintf(buf, sizeof(buf), "%10s", "test");
    FL_CHECK_EQ(fl::string(buf), "      test");

    // Width smaller than content - no truncation
    fl::snprintf(buf, sizeof(buf), "%2d", 12345);
    FL_CHECK_EQ(fl::string(buf), "12345");
}

FL_TEST_CASE("fl::printf zero-padding flag") {
    char buf[128];

    // Zero-padded integers
    fl::snprintf(buf, sizeof(buf), "%02x", 0x0F);
    FL_CHECK_EQ(fl::string(buf), "0f");

    fl::snprintf(buf, sizeof(buf), "%02X", 0x0F);
    FL_CHECK_EQ(fl::string(buf), "0F");

    fl::snprintf(buf, sizeof(buf), "%04x", 0x12);
    FL_CHECK_EQ(fl::string(buf), "0012");

    fl::snprintf(buf, sizeof(buf), "%08x", 0xDEADBEEF);
    FL_CHECK_EQ(fl::string(buf), "deadbeef");

    // Zero-padded decimals
    fl::snprintf(buf, sizeof(buf), "%05d", 42);
    FL_CHECK_EQ(fl::string(buf), "00042");

    fl::snprintf(buf, sizeof(buf), "%03o", 8);
    FL_CHECK_EQ(fl::string(buf), "010");
}

FL_TEST_CASE("fl::printf left-align flag") {
    char buf[128];

    // Left-aligned
    fl::snprintf(buf, sizeof(buf), "%-5d", 42);
    FL_CHECK_EQ(fl::string(buf), "42   ");

    fl::snprintf(buf, sizeof(buf), "%-10s", "test");
    FL_CHECK_EQ(fl::string(buf), "test      ");
}

FL_TEST_CASE("fl::printf plus flag") {
    char buf[128];

    // Always show sign
    fl::snprintf(buf, sizeof(buf), "%+d", 42);
    FL_CHECK_EQ(fl::string(buf), "+42");

    fl::snprintf(buf, sizeof(buf), "%+d", -42);
    FL_CHECK_EQ(fl::string(buf), "-42");

    fl::snprintf(buf, sizeof(buf), "%+d", 0);
    FL_CHECK_EQ(fl::string(buf), "+0");
}

FL_TEST_CASE("fl::printf space flag") {
    char buf[128];

    // Prefix positive with space
    fl::snprintf(buf, sizeof(buf), "% d", 42);
    FL_CHECK_EQ(fl::string(buf), " 42");

    fl::snprintf(buf, sizeof(buf), "% d", -42);
    FL_CHECK_EQ(fl::string(buf), "-42");
}

FL_TEST_CASE("fl::printf hash flag") {
    char buf[128];

    // Alternate form for hex
    fl::snprintf(buf, sizeof(buf), "%#x", 0x2A);
    FL_CHECK_EQ(fl::string(buf), "0x2a");

    fl::snprintf(buf, sizeof(buf), "%#X", 0x2A);
    FL_CHECK_EQ(fl::string(buf), "0X2A");

    // Alternate form for octal
    fl::snprintf(buf, sizeof(buf), "%#o", 8);
    FL_CHECK_EQ(fl::string(buf), "010");

    // Zero has no prefix
    fl::snprintf(buf, sizeof(buf), "%#x", 0);
    FL_CHECK_EQ(fl::string(buf), "0");
}

FL_TEST_CASE("fl::printf combined flags and width") {
    char buf[128];

    // Zero-pad with width
    fl::snprintf(buf, sizeof(buf), "%08lx", 0xDEADBEEF);
    FL_CHECK_EQ(fl::string(buf), "deadbeef");

    // Left-align with width
    fl::snprintf(buf, sizeof(buf), "%-8d", 42);
    FL_CHECK_EQ(fl::string(buf), "42      ");

    // Plus sign with width
    fl::snprintf(buf, sizeof(buf), "%+5d", 42);
    FL_CHECK_EQ(fl::string(buf), "  +42");

    // Hash with zero-pad
    fl::snprintf(buf, sizeof(buf), "%#06x", 0x2A);
    FL_CHECK_EQ(fl::string(buf), "0x002a");
}

FL_TEST_CASE("fl::printf pointer format") {
    char buf[128];

    // Basic pointer formatting
    int value = 42;
    int* ptr = &value;
    fl::snprintf(buf, sizeof(buf), "%p", ptr);

    // Should start with "0x" prefix
    fl::string result(buf);
    FL_CHECK(result.length() >= 3);  // At least "0x" + 1 hex digit
    FL_CHECK_EQ(result[0], '0');
    FL_CHECK_EQ(result[1], 'x');

    // Test null pointer
    void* null_ptr = nullptr;
    fl::snprintf(buf, sizeof(buf), "%p", null_ptr);
    FL_CHECK_EQ(fl::string(buf), "0x0");

    // Test const pointer
    const char* str = "test";
    fl::snprintf(buf, sizeof(buf), "%p", str);
    result = fl::string(buf);
    FL_CHECK(result.length() >= 3);
    FL_CHECK_EQ(result[0], '0');
    FL_CHECK_EQ(result[1], 'x');
}

// NOTE: Dynamic width/precision features (%*d, %.*f, %*.*f) are NOT yet implemented
// These tests are commented out until the variadic template unpacking complexity is resolved
//
// FL_TEST_CASE("fl::printf dynamic width") {
//     char buf[128];
//
//     // Dynamic width from argument
//     fl::snprintf(buf, sizeof(buf), "%*d", 5, 42);
//     FL_CHECK_EQ(fl::string(buf), "   42");
//
//     fl::snprintf(buf, sizeof(buf), "%*s", 10, "test");
//     FL_CHECK_EQ(fl::string(buf), "      test");
//
//     // Dynamic width with other flags
//     fl::snprintf(buf, sizeof(buf), "%0*d", 5, 42);
//     FL_CHECK_EQ(fl::string(buf), "00042");
//
//     fl::snprintf(buf, sizeof(buf), "%-*d", 5, 42);
//     FL_CHECK_EQ(fl::string(buf), "42   ");
// }
//
// FL_TEST_CASE("fl::printf dynamic precision") {
//     char buf[128];
//
//     // Dynamic precision for floats
//     fl::snprintf(buf, sizeof(buf), "%.*f", 2, 3.14159f);
//     FL_CHECK_EQ(fl::string(buf), "3.14");
//
//     fl::snprintf(buf, sizeof(buf), "%.*f", 0, 3.14159f);
//     FL_CHECK_EQ(fl::string(buf), "3");
//
//     fl::snprintf(buf, sizeof(buf), "%.*f", 4, 3.14159f);
//     FL_CHECK_EQ(fl::string(buf), "3.1416");
// }
//
// FL_TEST_CASE("fl::printf dynamic width and precision") {
//     char buf[128];
//
//     // Both width and precision dynamic
//     fl::snprintf(buf, sizeof(buf), "%*.*f", 10, 2, 3.14159f);
//     FL_CHECK_EQ(fl::string(buf), "      3.14");
//
//     fl::snprintf(buf, sizeof(buf), "%*.*f", 8, 3, 3.14159f);
//     FL_CHECK_EQ(fl::string(buf), "   3.142");
// }

// Advanced features not yet implemented:
// - %p (pointer format) - requires specialized template handling for void*
// - %e/%E (scientific notation) - requires exponential formatting
// - %g/%G (general float) - requires choosing between %f and %e
// - %*d (dynamic width) - requires runtime argument consumption in variadic templates
// - %.*f (dynamic precision) - requires runtime argument consumption in variadic templates

// =============================================================================
// Behavioral-contract tests for fl::print / fl::println / fl::write_bytes /
// fl::flush per FastLED/FastLED#2668.
//
// Host-side platform impls (POSIX/Windows/WASM) all flow through the
// FASTLED_TESTING injection layer in src/fl/stl/cstdio.cpp.hpp, so these
// cases pin the cross-platform semantics independent of any specific backend.
// =============================================================================

namespace {

// Upper bound on a "non-blocking" host call. Generous enough to absorb host
// jitter (cold cache, scheduler) but tight enough that a regression to a
// busy-loop on backpressure would blow it.
constexpr fl::u32 kNonBlockingBudgetMs = 50;

}  // namespace

// Case 1 — print() must return within the non-blocking budget even when the
// sink reports backpressure on every call. With the injection layer,
// "sink reports backpressure" is modelled as a handler that simply does
// nothing (the platform-side equivalent of `write_bytes` returning 0).
// Regression guard: a future busy-loop retry around the sink.
FL_TEST_CASE("fl::print bounded under backpressure") {
    fl::inject_print_handler([](const char* /*str*/) {
        // accept-zero-bytes sink: drop without retrying
    });

    const fl::u32 start = fl::millis();
    fl::print("payload");
    const fl::u32 elapsed = fl::millis() - start;

    FL_CHECK_LT(elapsed, kNonBlockingBudgetMs);

    fl::clear_io_handlers();
}

// Case 2 — flush(timeoutMs) must surface a timeout instead of spinning past
// the deadline. The injected handler simulates a sink that never drains by
// returning false; the assertion pins "no hidden busy-loop padding".
FL_TEST_CASE("fl::flush honors timeoutMs") {
    fl::inject_flush_handler([](fl::u32 /*timeoutMs*/) -> bool {
        return false;  // sink never drains -> flush reports failure
    });

    const fl::u32 budgetMs = 25;
    const fl::u32 start = fl::millis();
    const bool ok = fl::flush(budgetMs);
    const fl::u32 elapsed = fl::millis() - start;

    FL_CHECK_EQ(ok, false);
    FL_CHECK_LT(elapsed, budgetMs + kNonBlockingBudgetMs);

    fl::clear_io_handlers();
}

// Case 3 — flush(0) is a contract-mandated "no-block" probe. Even a handler
// that would otherwise block on a positive timeout must short-circuit when
// timeoutMs == 0.
FL_TEST_CASE("fl::flush(0) returns immediately") {
    bool handler_invoked_with_nonzero = false;
    fl::inject_flush_handler([&](fl::u32 timeoutMs) -> bool {
        if (timeoutMs != 0) {
            handler_invoked_with_nonzero = true;
        }
        return true;
    });

    const fl::u32 start = fl::millis();
    const bool ok = fl::flush(0);
    const fl::u32 elapsed = fl::millis() - start;

    FL_CHECK(ok);
    FL_CHECK_LT(elapsed, kNonBlockingBudgetMs);
    FL_CHECK_EQ(handler_invoked_with_nonzero, false);

    fl::clear_io_handlers();
}

// Case 4 — back-to-back prints against a 1-byte sink must not deadlock.
// Regression guard: a future loop-until-fully-written wrapper around
// platform print.
FL_TEST_CASE("fl::print is deadlock-free against 1-byte sink") {
    int invocations = 0;
    fl::inject_print_handler([&](const char* /*str*/) {
        ++invocations;
    });

    const fl::u32 start = fl::millis();
    fl::print("A");
    fl::print("B");
    const fl::u32 elapsed = fl::millis() - start;

    FL_CHECK_EQ(invocations, 2);
    FL_CHECK_LT(elapsed, kNonBlockingBudgetMs);

    fl::clear_io_handlers();
}

// Case 5 — write_bytes must round-trip raw bytes including embedded NULs and
// 0xFF. Regression guard against the prior WASM `printf("%02X ", b)`
// hex-text bug fixed alongside these tests.
FL_TEST_CASE("fl::write_bytes round-trips raw bytes including 0x00 and 0xFF") {
    fl::vector<fl::u8> captured;
    fl::inject_write_bytes_handler([&](const fl::u8* buf, size_t n) -> size_t {
        for (size_t i = 0; i < n; ++i) {
            captured.push_back(buf[i]);
        }
        return n;
    });

    const fl::u8 kPayload[] = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF};
    const size_t kPayloadSize = sizeof(kPayload);
    const size_t written = fl::write_bytes(kPayload, kPayloadSize);

    FL_CHECK_EQ(written, kPayloadSize);
    FL_CHECK_EQ(captured.size(), kPayloadSize);
    for (size_t i = 0; i < kPayloadSize; ++i) {
        FL_CHECK_EQ(captured[i], kPayload[i]);
    }

    fl::clear_io_handlers();
}

// FastLED #4893: the timeout is per-character inactivity, like Arduino's
// readStringUntil. A long request that arrives steadily over a slow link must
// not be discarded just because the whole line takes longer than the timeout.
FL_TEST_CASE("fl::readStringUntil timeout resets on each received byte") {
    fl::MockTimeProvider mock(1000);
    fl::inject_time_provider([&mock]() { return mock(); });
    fl::string line(2000, 'x');
    line += '\n';
    size_t pos = 0;
    fl::inject_available_handler([&]() { return pos < line.size() ? 1 : 0; });
    fl::inject_read_handler([&]() {
        mock.advance(1);  // one byte per millisecond: 2 s for the whole line
        return pos < line.size() ? line[pos++] : -1;
    });

    fl::sstream buffer;
    bool success = fl::readStringUntil(buffer, '\n', '\r', fl::optional<fl::u32>(1000));
    FL_CHECK(success);
    FL_CHECK_EQ(buffer.str().size(), 2000u);

    fl::clear_io_handlers();
    fl::clear_time_provider();
}

FL_TEST_CASE("fl::readStringUntil times out after inactivity") {
    fl::MockTimeProvider mock(1000);
    fl::inject_time_provider([&mock]() { return mock(); });
    const char* partial = "abc";
    size_t pos = 0;
    fl::inject_available_handler([&]() { return 1; });
    fl::inject_read_handler([&]() {
        mock.advance(10);
        return pos < 3 ? partial[pos++] : -1;  // then the link goes quiet
    });

    fl::sstream buffer;
    bool success = fl::readStringUntil(buffer, '\n', '\r', fl::optional<fl::u32>(100));
    FL_CHECK_FALSE(success);

    fl::clear_io_handlers();
    fl::clear_time_provider();
}

// FastLED #5680: bounded fl::serial_wait() and fl::fl_serial.wait()
FL_TEST_CASE("fl::serial_wait returns true immediately when already ready") {
    fl::MockTimeProvider mock(1000);
    fl::inject_time_provider([&mock]() { return mock(); });
    int polls = 0;
    fl::inject_serial_ready_handler([&]() {
        ++polls;
        return true;
    });

    FL_CHECK(fl::serial_wait(2000));
    FL_CHECK_EQ(polls, 1);
    FL_CHECK_EQ(fl::millis(), 1000u);

    fl::clear_io_handlers();
    fl::clear_time_provider();
}

FL_TEST_CASE("fl::serial_wait returns false immediately for timeout 0 when not ready") {
    fl::MockTimeProvider mock(1000);
    fl::inject_time_provider([&mock]() { return mock(); });
    int polls = 0;
    fl::inject_serial_ready_handler([&]() {
        ++polls;
        return false;
    });

    FL_CHECK_FALSE(fl::serial_wait(0));
    FL_CHECK_EQ(polls, 1);

    fl::clear_io_handlers();
    fl::clear_time_provider();
}

FL_TEST_CASE("fl::serial_wait returns true once host attaches before timeout") {
    fl::MockTimeProvider mock(1000);
    fl::inject_time_provider([&mock]() { return mock(); });
    int polls = 0;
    fl::inject_serial_ready_handler([&]() {
        ++polls;
        if (polls >= 3) {
            return true;
        }
        mock.advance(10);
        return false;
    });

    FL_CHECK(fl::serial_wait(100));
    FL_CHECK_EQ(polls, 3);

    fl::clear_io_handlers();
    fl::clear_time_provider();
}

FL_TEST_CASE("fl::serial_wait returns false when timeout elapses without host") {
    fl::MockTimeProvider mock(1000);
    fl::inject_time_provider([&mock]() { return mock(); });
    fl::inject_serial_ready_handler([&]() {
        mock.advance(10);
        return false;
    });

    FL_CHECK_FALSE(fl::serial_wait(50));
    FL_CHECK_GE(fl::millis() - 1000u, 50u);

    fl::clear_io_handlers();
    fl::clear_time_provider();
}

FL_TEST_CASE("fl::serial_wait handles u32 millis() wrap-around") {
    fl::MockTimeProvider mock(0xFFFFFFF0u);
    fl::inject_time_provider([&mock]() { return mock(); });
    int polls = 0;
    fl::inject_serial_ready_handler([&]() {
        ++polls;
        mock.advance(10);
        return false;
    });

    FL_CHECK_FALSE(fl::serial_wait(50));
    FL_CHECK_GE(static_cast<fl::u32>(fl::millis() - 0xFFFFFFF0u), 50u);

    fl::clear_serial_ready_handler();
    // Default host serial_ready() is true, so default-timeout serial_wait() returns true.
    FL_CHECK(fl::serial_wait());

    fl::clear_io_handlers();
    fl::clear_time_provider();
}

FL_TEST_CASE("fl::fl_serial.wait delegates to fl::serial_wait") {
    fl::MockTimeProvider mock(1000);
    fl::inject_time_provider([&mock]() { return mock(); });
    fl::inject_serial_ready_handler([&]() { return true; });
    FL_CHECK(fl::fl_serial.wait(100));

    fl::inject_serial_ready_handler([&]() {
        mock.advance(25);
        return false;
    });
    FL_CHECK_FALSE(fl::fl_serial.wait(50));

    fl::clear_io_handlers();
    fl::clear_time_provider();
}

// Runs one SerialPort parse function over the given input.
template <typename Fn>
static auto parseSerial(const char* text, Fn fn) -> decltype(fn(fl::declval<fl::SerialPort&>())) {
    const fl::size length = fl::strlen(text);
    fl::size pos = 0;
    fl::inject_available_handler([&]() { return static_cast<int>(length - pos); });
    fl::inject_peek_handler([&]() { return pos < length ? static_cast<int>(text[pos]) : -1; });
    fl::inject_read_handler([&]() { return pos < length ? static_cast<int>(text[pos++]) : -1; });
    fl::SerialPort port;
    port.setTimeout(5);
    auto value = fn(port);
    fl::clear_io_handlers();
    return value;
}

FL_TEST_CASE("SerialPort::parseInt clamps a number that does not fit") {
    auto parse = [](const char* text) {
        return parseSerial(text, [](fl::SerialPort& port) { return port.parseInt(); });
    };
    const long most = fl::numeric_limits<long>::max();
    const long least = fl::numeric_limits<long>::min();
    FL_CHECK_EQ(parse("x 1234;"), 1234L);
    FL_CHECK_EQ(parse("-1234;"), -1234L);
    FL_CHECK_EQ(parse("+7;"), 7L);
    FL_CHECK_EQ(parse("none;"), 0L);
    FL_CHECK_EQ(parse((fl::to_string(static_cast<fl::i64>(most)) + ";").c_str()), most);
    FL_CHECK_EQ(parse((fl::to_string(static_cast<fl::i64>(least)) + ";").c_str()), least);
    FL_CHECK_EQ(parse("9223372036854775808;"), most);    // 2^63
    FL_CHECK_EQ(parse("18446744073709551632;"), most);   // 2^64 + 16
    FL_CHECK_EQ(parse("-9223372036854775809;"), least);
    FL_CHECK_EQ(parse("-99999999999999999999999;"), least);
}

FL_TEST_CASE("SerialPort::parseFloat keeps numbers with many digits") {
    auto parse = [](const char* text) {
        return parseSerial(text, [](fl::SerialPort& port) { return port.parseFloat(); });
    };
    FL_CHECK_CLOSE(parse("1.5;"), 1.5f, 1e-6f);
    FL_CHECK_CLOSE(parse("-12.25;"), -12.25f, 1e-6f);
    FL_CHECK_CLOSE(parse("0.1234567890123456789012;"), 0.12345679f, 1e-6f);
    FL_CHECK_CLOSE(parse("0.1234567890123456789012345678901234567890123456;"), 0.12345679f, 1e-6f);
    FL_CHECK_CLOSE(parse("100000000000000000000;") / 1e20f, 1.0f, 1e-5f);
}

} // FL_TEST_FILE

