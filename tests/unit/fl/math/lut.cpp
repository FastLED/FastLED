
// g++ --std=c++11 test.cpp


#include "FastLED.h"
#include "fl/math/intmap.h"
#include "fl/math/lut.h"
#include "fl/stl/limits.h"
#include "fl/stl/stdint.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {



#ifdef FASTLED_STUB_IMPL
template <fl::u32 Scale>
static void checkLutPositions() {
    const fl::u32 alpha = Scale - 1;
    const fl::u32 boundary = 0xffffffffu / alpha;
    const fl::u32 indices[] = {0, 1, boundary - 1, boundary, boundary + 1, 0xfffffffeu};
    const fl::u32 alphas[] = {0, 1, Scale / 2, alpha, Scale};
    for (auto maxIndex : indices) {
        for (auto a : alphas) {
            const auto pos = fl::lut_detail::position<Scale>(a, maxIndex);
            const fl::u64 product = fl::u64(a) * maxIndex;
            FL_CHECK_EQ(pos.index, product / Scale);
            FL_CHECK_EQ(pos.blend, product % Scale);
        }
    }
}

FL_TEST_CASE("LUT positions match wide products across the overflow boundary") {
    checkLutPositions<255>();
    checkLutPositions<65535>();
}

FL_TEST_CASE("LUT interp16 addresses entries beyond the 32-bit product boundary") {
    static fl::u8 values[65540] = {};
    values[65537] = values[65538] = 42;
    values[65539] = 73;
    fl::LUT<fl::u8> lut(65540, values);
    FL_CHECK_EQ(lut.interp16(65534), 42);
    FL_CHECK_EQ(lut.interp16(0), 0);
    FL_CHECK_EQ(lut.interp16(65535), 73);
    FL_CHECK_EQ(lut.interp8(0), 0);
    FL_CHECK_EQ(lut.interp8(255), 73);
}
#endif

FL_TEST_CASE("LUT interp8") {
    fl::LUT<uint16_t> lut(2);
    uint16_t* data = lut.getDataMutable();
    data[0] = 0;
    data[1] = 255;
    FL_CHECK_EQ(lut.interp8(0), 0);
    FL_CHECK_EQ(lut.interp8(255), 255);
    FL_CHECK_EQ(lut.interp8(128), 128);

    // Check the LUT interpolation for all values.
    for (uint16_t i = 0; i < 256; i++) {
        uint16_t expected = (i * 255) / 255;
        FL_CHECK_EQ(lut.interp8(i), expected);
    }
}

FL_TEST_CASE("LUT interp16") {
    fl::LUT<uint16_t> lut(2);
    uint16_t* data = lut.getDataMutable();
    data[0] = 0;
    data[1] = 255;
    FL_CHECK_EQ(lut.interp16(0), 0);
    FL_CHECK_EQ(lut.interp16(0xffff), 255);
    FL_CHECK_EQ(lut.interp16(0xffff / 2), 127);

    // Check the LUT interpolation for all values.
    for (int i = 0; i < 256; i++) {
        uint16_t alpha16 = fl::map8_to_16(i);
        FL_CHECK_EQ(i, lut.interp16(alpha16));
    }
}

FL_TEST_CASE("LUT16 interpolation uses wide products") {
    uint16_t values[] = {0, 512};
    fl::LUT16 lut(2, values);
    FL_CHECK_EQ(lut.interp8(128), 257);
    values[0] = 512;
    values[1] = 0;
    FL_CHECK_EQ(lut.interp8(128), 255);

    values[0] = 255;
    FL_CHECK_EQ(lut.interp16(32767), 128);

    values[0] = 0;
    values[1] = 65535;
    FL_CHECK_EQ(lut.interp16(65534), 65534);
    values[0] = 65535;
    values[1] = 0;
    FL_CHECK_EQ(lut.interp16(65534), 1);
}

FL_TEST_CASE("LUTXY16 interpolates each coordinate with wide arithmetic") {
    fl::vec2<fl::u16> values[] = {{0, 0}, {512, 512}};
    fl::LUTXY16 lut(2, values);
    const auto midpoint = lut.interp8(128);
    FL_CHECK_EQ(midpoint.x, 257);
    FL_CHECK_EQ(midpoint.y, 257);

    const auto check = [&](fl::vec2<fl::u16> result, fl::i64 alpha, fl::i64 scale) {
        const fl::i64 dx = fl::i64(values[1].x) - values[0].x;
        const fl::i64 dy = fl::i64(values[1].y) - values[0].y;
        FL_CHECK_EQ(result.x, values[0].x + dx * alpha / scale);
        FL_CHECK_EQ(result.y, values[0].y + dy * alpha / scale);
    };
    const fl::u8 alphas8[] = {0, 1, 128, 254, 255};
    const fl::u16 alphas16[] = {0, 1, 32768, 65534, 65535};
    values[0] = {0, 65535};
    values[1] = {65535, 0};
    for (auto alpha : alphas8)
        check(lut.interp8(alpha), alpha, 255);
    for (auto alpha : alphas16)
        check(lut.interp16(alpha), alpha, 65535);

    // Non-integral descending steps truncate toward the starting coordinate.
    values[0] = {512, 10};
    values[1] = {0, 37};
    check(lut.interp8(128), 128, 255);
    check(lut.interp16(32768), 32768, 65535);
}

FL_TEST_CASE("LUT byte interpolation avoids 16-bit int overflow") {
    uint8_t values[] = {0, 255};
    fl::LUT<uint8_t> lut(2, values);
    FL_CHECK_EQ(lut.interp8(254), 254);
    FL_CHECK_EQ(lut.interp16(32767), 127);
    values[0] = 255;
    values[1] = 0;
    FL_CHECK_EQ(lut.interp8(254), 1);
    FL_CHECK_EQ(lut.interp16(32767), 128);
}

FL_TEST_CASE("LUT signed and unsigned scalar interpolation preserves direction") {
    fl::i16 signedValues[] = {-32768, 32767};
    fl::LUT<fl::i16> signedLut(2, signedValues);
    FL_CHECK_EQ(signedLut.interp16(65534), 32766);

    fl::u32 unsignedValues[] = {255, 0};
    fl::LUT<fl::u32> unsignedLut(2, unsignedValues);
    FL_CHECK_EQ(unsignedLut.interp8(128), 127u);

    const fl::u32 alphas8[] = {0, 1, 128, 254, 255};
    const fl::u32 alphas16[] = {0, 1, 32768, 65534, 65535};
    for (int direction = 0; direction < 2; ++direction) {
        signedValues[0] = direction ? 32767 : -32768;
        signedValues[1] = direction ? -32768 : 32767;
        unsignedValues[0] = direction ? 0xffffffffu : 0u;
        unsignedValues[1] = direction ? 0u : 0xffffffffu;
        for (auto alpha : alphas8) {
            const fl::i64 signedExpected = fl::i64(signedValues[0]) +
                (fl::i64(signedValues[1]) - signedValues[0]) * alpha / 255;
            const fl::i64 unsignedExpected = fl::i64(unsignedValues[0]) +
                (fl::i64(unsignedValues[1]) - unsignedValues[0]) * alpha / 255;
            FL_CHECK_EQ(signedLut.interp8(alpha), signedExpected);
            FL_CHECK_EQ(unsignedLut.interp8(alpha), unsignedExpected);
        }
        for (auto alpha : alphas16) {
            const fl::i64 signedExpected = fl::i64(signedValues[0]) +
                (fl::i64(signedValues[1]) - signedValues[0]) * alpha / 65535;
            const fl::i64 unsignedExpected = fl::i64(unsignedValues[0]) +
                (fl::i64(unsignedValues[1]) - unsignedValues[0]) * alpha / 65535;
            FL_CHECK_EQ(signedLut.interp16(alpha), signedExpected);
            FL_CHECK_EQ(unsignedLut.interp16(alpha), unsignedExpected);
        }
    }
}

FL_TEST_CASE("LUT interpolation preserves fractional values") {
    float values[] = {0.25f, 255.25f};
    fl::LUT<float> lut(2, values);
    FL_CHECK_EQ(lut.interp8(128), 128.25f);
    FL_CHECK_EQ(lut.interp16(257), 1.25f);

    values[0] = -128.0f;
    values[1] = 127.0f;
    FL_CHECK_EQ(lut.interp8(128), 0.0f);
    FL_CHECK_EQ(lut.interp16(128 * 257u), 0.0f);
}

FL_TEST_CASE("LUT float interpolation stays finite at extreme values") {
    const float maxFloat = fl::numeric_limits<float>::max();
    float pairs[][2] = {{0.0f, maxFloat}, {maxFloat, 0.0f},
                        {-maxFloat, maxFloat}, {maxFloat, -maxFloat},
                        {maxFloat, maxFloat * 0.5f}};
    for (auto &values : pairs) {
        fl::LUT<float> lut(2, values);
        FL_CHECK_EQ(lut.interp8(0), values[0]);
        FL_CHECK_EQ(lut.interp8(255), values[1]);
        FL_CHECK_EQ(lut.interp16(0), values[0]);
        FL_CHECK_EQ(lut.interp16(65535), values[1]);

        const auto check = [&](double result, double weight) {
            const double a = values[0];
            const double b = values[1];
            const double expected = a * (1.0 - weight) + b * weight;
            const double tolerance = double(maxFloat) * 1e-6;
            FL_CHECK_GE(result, a < b ? a : b);
            FL_CHECK_LE(result, a < b ? b : a);
            FL_CHECK_GE(result, expected - tolerance);
            FL_CHECK_LE(result, expected + tolerance);
        };
        check(lut.interp8(128), 128.0 / 255.0);
        check(lut.interp16(32768), 32768.0 / 65535.0);
    }
}

} // FL_TEST_FILE
