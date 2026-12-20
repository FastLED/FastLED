#include "fl/gfx/upscale.h"
#include "fl/gfx/crgb.h"
#include "fl/math/xymap.h"
#include "test.h"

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
