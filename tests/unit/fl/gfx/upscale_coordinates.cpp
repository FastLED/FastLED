#include "fl/gfx/upscale.h"
#include "fl/gfx/crgb.h"
#include "fl/math/xymap.h"
#include "fl/stl/vector.h"
#include "test.h"

FL_TEST_CASE("upscale writes both layouts across the u8 dimension limit") {
    const CRGB color(17, 42, 91);
    const CRGB input[] = {color, color, color, color};
    for (int serpentine = 0; serpentine < 2; ++serpentine) {
        for (int length = 255; length <= 256; ++length) {
            for (int vertical = 0; vertical < 2; ++vertical) {
                fl::XYMap map(vertical ? 2 : length, vertical ? length : 2,
                              serpentine != 0);
                fl::vector<CRGB> output(map.getTotal(), CRGB::Black);
                fl::upscale(input, output.data(), 2, 2, map);
                for (const auto &pixel : output) {
                    FL_REQUIRE_EQ(pixel, color);
                }
            }
        }
    }
}

FL_TEST_CASE("upscale keeps 256-wide and tall input dimensions intact") {
    fl::vector<CRGB> input(512, CRGB::Black);
    input[511] = CRGB::Red;
    for (int serpentine = 0; serpentine < 2; ++serpentine) {
        for (int vertical = 0; vertical < 2; ++vertical) {
            fl::XYMap map(vertical ? 2 : 3, vertical ? 3 : 2, serpentine != 0);
            CRGB output[6] = {};
            fl::upscale(input.data(), output, vertical ? 2 : 256,
                        vertical ? 256 : 2, map);
            FL_CHECK_EQ(output[map.mapToIndex(1, 1)].r, 0);
            const auto last = map.mapToIndex(map.getWidth() - 1, map.getHeight() - 1);
            FL_CHECK_EQ(output[last].r, 255);
        }
    }
}

FL_TEST_CASE("upscale skips grids beyond the u16 pixel count limit") {
    const CRGB input[] = {CRGB::Red, CRGB::Red, CRGB::Red, CRGB::Red};
    for (int serpentine = 0; serpentine < 2; ++serpentine) {
        fl::XYMap map(257, 256, serpentine != 0);
        fl::vector<CRGB> output(257 * 256, CRGB::Black);
        fl::upscale(input, output.data(), 2, 2, map);
        FL_CHECK_EQ(output[0].r, 0);
        FL_CHECK_EQ(output[map.getTotal()].r, 0);
    }
}

FL_TEST_CASE("upscale singleton axes sample coordinate zero in both layouts") {
    const CRGB grid[] = {CRGB::Red, CRGB::Green, CRGB::Blue, CRGB::White};
    CRGB pixel;
    fl::upscale(grid, &pixel, 2, 2, fl::XYMap(1, 1));
    FL_CHECK_EQ(pixel, grid[0]);

    const CRGB input[] = {CRGB(0, 0, 0), CRGB(180, 0, 0)};
    for (int serpentine = 0; serpentine < 2; ++serpentine) {
        for (int vertical = 0; vertical < 2; ++vertical) {
            fl::XYMap map(vertical ? 1 : 4, vertical ? 4 : 1, serpentine != 0);
            const int w = vertical ? 1 : 2;
            const int h = vertical ? 2 : 1;
            CRGB fast[4] = {}, general[4] = {};
            CRGB smallFloat[4] = {}, largeFloat[4] = {};
            fl::upscale(input, fast, w, h, map);
            if (serpentine) {
                fl::upscaleArbitrary(input, general, w, h, map);
            } else {
                fl::upscaleRectangular(input, general, w, h, map.getWidth(),
                                       map.getHeight());
            }
            fl::upscaleFloat(input, smallFloat, w, h, map);
            fl::upscaleArbitraryFloat(input, largeFloat, w, h, map);
            for (int i = 0; i < 4; ++i) {
                FL_CHECK_EQ(fast[i].r, i * 60);
                FL_CHECK_EQ(general[i].r, i * 60);
                FL_CHECK_EQ(smallFloat[i].r, i * 60);
                FL_CHECK_EQ(largeFloat[i].r, i * 60);
            }
        }
    }
}

FL_TEST_CASE("upscale wide coordinates match a 64-bit reference in both layouts") {
    constexpr int width = 4097;
    fl::vector<CRGB> input(width * 2);
    for (int i = 0; i < width * 2; ++i) {
        input[i] = CRGB(i % 251, 0, 0);
    }
    for (int serpentine = 0; serpentine < 2; ++serpentine) {
        // Include a non-integral scale to distinguish floor from rounding.
        for (int out = 8193; out <= 8194; ++out) {
            fl::XYMap map(out, 2, serpentine != 0);
            fl::vector<CRGB> output(map.getTotal());
            fl::upscale(input.data(), output.data(), width, 2, map);
            for (int y = 0; y < 2; ++y) {
                for (int x = 0; x < out; ++x) {
                    const auto fx = fl::u64(x) * (width - 1) * 256 / (out - 1);
                    const int left = y * width + fx / 256;
                    const int frac = fx % 256;
                    const int right = frac ? left + 1 : left;
                    const int expected = (input[left].r * (256 - frac) +
                                          input[right].r * frac + 128) / 256;
                    FL_REQUIRE_EQ(output[map.mapToIndex(x, y)].r, expected);
                }
            }
        }
    }
}

FL_TEST_CASE("upscale preserves the last row and column in both layouts") {
    // Each axis is a separate ramp. At 31 * 15 * 256 the numerator no
    // longer fits in 16 bits, but the final 8.8 coordinate is exactly 15.
    CRGB input[16 * 16];
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            input[y * 16 + x] = CRGB(x, y, 0);
        }
    }

    for (int serpentine = 0; serpentine < 2; ++serpentine) {
        fl::XYMap map(32, 32, serpentine != 0);
        CRGB output[32 * 32] = {};
        fl::upscale(input, output, 16, 16, map);
        for (int i = 0; i < 32; ++i) {
            FL_CHECK_EQ(output[map.mapToIndex(31, i)].r, 15);
            FL_CHECK_EQ(output[map.mapToIndex(i, 31)].g, 15);
        }
    }
}
