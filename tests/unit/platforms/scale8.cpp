// Unit tests for scalar and multi-channel video scaling.

#include "test.h"
#include "FastLED.h"

using namespace fl;

namespace {

FL_TEST_CASE("Video scaling - all byte pairs and mixed zero channels") {
    for (unsigned value = 0; value < 256; ++value) {
        for (unsigned scale = 0; scale < 256; ++scale) {
            const unsigned expected = value * scale / 256 + (value != 0 && scale != 0);
            FL_CHECK_EQ(scale8_video(value, scale), expected);

            const u8 scaled = scale8_video_LEAVING_R1_DIRTY(value, scale);
            cleanup_R1();
            FL_CHECK_EQ(scaled, expected);

            u8 in_place = value;
            nscale8_video_LEAVING_R1_DIRTY(in_place, scale);
            cleanup_R1();
            FL_CHECK_EQ(in_place, expected);

            u8 a = value, b = 0, c = value;
            nscale8x3_video(a, b, c, scale);
            FL_CHECK_EQ(a, expected);
            FL_CHECK_EQ(b, 0);
            FL_CHECK_EQ(c, expected);

            a = value;
            b = value;
            c = 0;
            nscale8x3_video(a, b, c, scale);
            FL_CHECK_EQ(a, expected);
            FL_CHECK_EQ(b, expected);
            FL_CHECK_EQ(c, 0);

            a = value;
            b = value;
            nscale8x2_video(a, b, scale);
            FL_CHECK_EQ(a, expected);
            FL_CHECK_EQ(b, expected);

            a = 0;
            b = value;
            nscale8x2_video(a, b, scale);
            FL_CHECK_EQ(a, 0);
            FL_CHECK_EQ(b, expected);

            CRGB color(value, 0, value);
            color.nscale8_video(scale);
            FL_CHECK_EQ(color.r, expected);
            FL_CHECK_EQ(color.g, 0);
            FL_CHECK_EQ(color.b, expected);
        }
    }
}

FL_TEST_CASE("Video scaling - aliased channels are scaled sequentially") {
    u8 value = 255;
    nscale8x2_video(value, value, 128);
    FL_CHECK_EQ(value, 65);

    value = 255;
    nscale8x3_video(value, value, value, 128);
    FL_CHECK_EQ(value, 33);
}

} // anonymous namespace
