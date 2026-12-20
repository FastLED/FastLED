
// g++ --std=c++11 test.cpp


#include "FastLED.h"
#include "fl/math/intmap.h"
#include "fl/math/lut.h"
#include "fl/stl/stdint.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {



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

FL_TEST_CASE("LUT interpolation preserves fractional values") {
    float values[] = {0.25f, 255.25f};
    fl::LUT<float> lut(2, values);
    FL_CHECK_EQ(lut.interp8(128), 128.25f);
    FL_CHECK_EQ(lut.interp16(257), 1.25f);
}

} // FL_TEST_FILE
