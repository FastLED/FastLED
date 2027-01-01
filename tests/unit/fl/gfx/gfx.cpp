#include "tests/unit/fl/gfx/canvas.hpp"
#include "tests/unit/fl/gfx/draw_line.hpp"
#include "tests/unit/fl/gfx/draw_disc.hpp"
#include "tests/unit/fl/gfx/draw_disc_16.hpp"
#include "tests/unit/fl/gfx/draw_polygon.hpp"
#include "tests/unit/fl/gfx/poly_abuffer.hpp"
#include "tests/unit/fl/gfx/draw_ring.hpp"
#include "tests/unit/fl/gfx/draw_thick_line.hpp"
#include "tests/unit/fl/gfx/perf_primitives.hpp"

#include "ci/sensor_boards/feedback.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {
FL_TEST_CASE("sensor groups and network activity overlay") {
    fl::CRGB pixels[17] = {};
    fl::span<fl::CRGB> strip(pixels, 16);
    sensor_feedback::group(strip, 0, true, fl::CRGB(32, 0, 0));
    sensor_feedback::group(strip, 1, true, fl::CRGB(0, 32, 0));
    sensor_feedback::group(strip, 2, true, fl::CRGB(0, 0, 32));
    sensor_feedback::group(strip, 3, true, fl::CRGB(1, 2, 3));
    sensor_feedback::group(strip, ~0u, true, fl::CRGB(7, 7, 7));
    FL_CHECK_EQ(pixels[4].r, 32);
    FL_CHECK_EQ(pixels[5].g, 32);
    FL_CHECK_EQ(pixels[14].b, 32);
    FL_CHECK_EQ(pixels[15].g, 2);
    FL_CHECK_EQ(pixels[16].g, 0);
    sensor_feedback::Activity pulse;
    pulse.onNetworkActivity(-1);
    pulse.onNetworkActivity(0);
    pulse.overlay(strip, 99);
    FL_CHECK_EQ(pixels[0].g, 0);
    pulse.onNetworkActivity(20);
    pulse.onNetworkActivity(40);
    pulse.overlay(strip, 0xfffffff0u);
    FL_CHECK_EQ(pixels[0].g, 32);
    FL_CHECK_EQ(pixels[1].g, 0);
    sensor_feedback::group(strip, 0, false, fl::CRGB(32, 0, 0));
    pulse.overlay(strip, 63);
    FL_CHECK_EQ(pixels[0].g, 32);
    sensor_feedback::group(strip, 0, true, fl::CRGB(32, 0, 0));
    pulse.overlay(strip, 64);
    FL_CHECK_EQ(pixels[0].g, 0);
    FL_CHECK_EQ(pixels[0].r, 32);
    pulse.overlay(fl::span<fl::CRGB>(), 65);
}
} // FL_TEST_FILE
