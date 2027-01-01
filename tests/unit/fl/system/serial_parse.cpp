/// @file serial_parse.cpp
/// Unit tests for SerialPort::parseInt() and SerialPort::parseFloat() overflow handling (FastLED#5875)

#include "fl/stl/bit_cast.h"
#include "fl/stl/chrono.h"
#include "fl/stl/cstdio.h"
#include "fl/stl/int.h"
#include "fl/stl/limits.h"
#include "fl/stl/string.h"
#include "fl/system/serial.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {

namespace {

// Time moves only when the parser finds no data, so a CPU stall on a busy
// machine cannot trip the parser's timeout in the middle of the input.
struct SerialMock {
    fl::string data;
    size_t pos = 0;
    fl::u32 nowMs = 0;

    explicit SerialMock(const char* s) : data(s) {
        fl::inject_time_provider([this]() { return nowMs; });
        fl::inject_available_handler([this]() {
            if (pos < data.size()) {
                return 1;
            }
            ++nowMs;
            return 0;
        });
        fl::inject_peek_handler([this]() {
            return pos < data.size() ? static_cast<unsigned char>(data[pos]) : -1;
        });
        fl::inject_read_handler([this]() {
            return pos < data.size() ? static_cast<unsigned char>(data[pos++]) : -1;
        });
    }

    ~SerialMock() {
        fl::clear_io_handlers();
        fl::clear_time_provider();
    }
};

} // namespace

FL_TEST_CASE("SerialPort::parseInt clamps to long limits without overflow") {
    fl::SerialPort port;
    port.setTimeout(5);
    const long kMax = (fl::numeric_limits<long>::max)();
    const long kMin = (fl::numeric_limits<long>::min)();

    FL_SUBCASE("basic values and prefix skipping") {
        {
            SerialMock m("  +42abc");
            FL_CHECK_EQ(port.parseInt(), 42L);
            FL_CHECK_EQ(m.pos, size_t(5));
        }
        {
            SerialMock m("xyz-123\n");
            FL_CHECK_EQ(port.parseInt(), -123L);
        }
        {
            SerialMock m("-0");
            FL_CHECK_EQ(port.parseInt(), 0L);
        }
        {
            SerialMock m("no digits");
            FL_CHECK_EQ(port.parseInt(), 0L);
        }
    }

    FL_SUBCASE("exact limits") {
        fl::string maxStr = fl::to_string(kMax);
        fl::string minStr = fl::to_string(kMin);
        {
            SerialMock m(maxStr.c_str());
            FL_CHECK_EQ(port.parseInt(), kMax);
        }
        {
            SerialMock m(minStr.c_str());
            FL_CHECK_EQ(port.parseInt(), kMin);
        }
    }

    FL_SUBCASE("values beyond limits clamp and consume remaining digits") {
        {
            SerialMock m("99999999999999999999999999!");
            FL_CHECK_EQ(port.parseInt(), kMax);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-99999999999999999999999999!");
            FL_CHECK_EQ(port.parseInt(), kMin);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
    }
}

FL_TEST_CASE("SerialPort::parseFloat handles long integer and fractional parts") {
    fl::SerialPort port;
    port.setTimeout(5);

    FL_SUBCASE("basic values") {
        {
            SerialMock m("3.25x");
            FL_CHECK_CLOSE(port.parseFloat(), 3.25f, 1e-6f);
            FL_CHECK_EQ(m.data[m.pos], 'x');
        }
        {
            SerialMock m("3.14159");
            FL_CHECK_EQ(port.parseFloat(), 3.14159f);
        }
        {
            SerialMock m("-.5");
            FL_CHECK_CLOSE(port.parseFloat(), -0.5f, 1e-6f);
        }
        {
            SerialMock m("abc");
            FL_CHECK_CLOSE(port.parseFloat(), 0.0f, 1e-6f);
        }
    }

    FL_SUBCASE("22-digit fraction does not overflow long or collapse to zero") {
        SerialMock m("0.1234567890123456789012!");
        const float v = port.parseFloat();
        FL_CHECK_CLOSE(v, 0.12345679f, 1e-6f);
        FL_CHECK_EQ(m.data[m.pos], '!');
    }

    FL_SUBCASE("tiny fraction with leading zeros is preserved") {
        SerialMock m("0.0000000000000000000123");
        const float v = port.parseFloat();
        FL_CHECK(v > 1.0e-20f && v < 1.5e-20f);
    }

    FL_SUBCASE("large integer part does not overflow signed long") {
        SerialMock m("99999999999999999999999.5");
        const float v = port.parseFloat();
        FL_CHECK(v > 9.9e22f && v < 1.01e23f);
    }

    FL_SUBCASE("fractional scale can exceed the range of a float") {
        const float denormMin = (fl::numeric_limits<float>::denorm_min)();
        // Two-step scaling (/ 1e30, then / 1e13) on 32-bit double introduces
        // 1 ULP (== denorm_min at [FLT_MIN, 2 * FLT_MIN)) on 1.23456e-38.
        {
            SerialMock m("0.0000000000000000000000000000000000000123456!");
            FL_CHECK_CLOSE(port.parseFloat(), 1.23456e-38f, denormMin);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-0.0000000000000000000000000000000000000123456!");
            FL_CHECK_CLOSE(port.parseFloat(), -1.23456e-38f, denormMin);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("0.000000000000000000000000000000000000001!");
            FL_CHECK_EQ(port.parseFloat(), 1e-39f);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-0.000000000000000000000000000000000000001!");
            FL_CHECK_EQ(port.parseFloat(), -1e-39f);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("0.000000000000000000000000000000000000000000001!");
            FL_CHECK_EQ(port.parseFloat(), denormMin);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-0.000000000000000000000000000000000000000000001!");
            FL_CHECK_EQ(port.parseFloat(), -denormMin);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("0.0000000000000000000000000000000000000000000001!");
            FL_CHECK_EQ(fl::bit_cast<fl::u32>(port.parseFloat()), fl::u32(0x00000000u));
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-0.0000000000000000000000000000000000000000000001!");
            FL_CHECK_EQ(fl::bit_cast<fl::u32>(port.parseFloat()), fl::u32(0x80000000u));
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
    }

    FL_SUBCASE("values above FLT_MAX saturate to signed infinity") {
        const float maxFloat = (fl::numeric_limits<float>::max)();
        const float inf = (fl::numeric_limits<float>::infinity)();
        {
            SerialMock m("000340282346638528859811704183484516925440.000!");
            FL_CHECK_EQ(port.parseFloat(), maxFloat);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-000340282346638528859811704183484516925440.000!");
            FL_CHECK_EQ(port.parseFloat(), -maxFloat);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("340282346638528859811704183484516925439.999!");
            FL_CHECK_EQ(port.parseFloat(), maxFloat);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-340282346638528859811704183484516925439.999!");
            FL_CHECK_EQ(port.parseFloat(), -maxFloat);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("340282346638528859811704183484516925441!");
            FL_CHECK_EQ(port.parseFloat(), inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-340282346638528859811704183484516925441!");
            FL_CHECK_EQ(port.parseFloat(), -inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("340282346638528859811704183484516925440.0001!");
            FL_CHECK_EQ(port.parseFloat(), inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-340282346638528859811704183484516925440.0001!");
            FL_CHECK_EQ(port.parseFloat(), -inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("340282350000000000000000000000000000000!");
            FL_CHECK_EQ(port.parseFloat(), inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("-340282350000000000000000000000000000000!");
            FL_CHECK_EQ(port.parseFloat(), -inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            fl::string s = "340282346638528859811704183484516925440.";
            s += fl::string(70, '0');
            s += "1!";
            SerialMock m(s.c_str());
            FL_CHECK_EQ(port.parseFloat(), inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            fl::string s = "-340282346638528859811704183484516925440.";
            s += fl::string(70, '0');
            s += "1!";
            SerialMock m(s.c_str());
            FL_CHECK_EQ(port.parseFloat(), -inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            fl::string digits(300, '1');
            digits += '!';
            SerialMock m(digits.c_str());
            FL_CHECK_EQ(port.parseFloat(), inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            fl::string digits = "-";
            digits += fl::string(300, '1');
            digits += '!';
            SerialMock m(digits.c_str());
            FL_CHECK_EQ(port.parseFloat(), -inf);
            FL_CHECK_EQ(m.data[m.pos], '!');
        }
        {
            SerialMock m("3.5");
            FL_CHECK_CLOSE(port.parseFloat(), 3.5f, 1e-6f);
        }
    }
}

} // FL_TEST_FILE
