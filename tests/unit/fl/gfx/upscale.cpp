#include "test.h"
#include "crgb.h"
#include "fl/gfx/upscale.h"
#include "fl/math/xymap.h"

FL_TEST_CASE("power-of-two upscale preserves exact pixels in both layouts") {
    const CRGB input[] = {CRGB(255, 0, 0), CRGB(0, 255, 0),
                          CRGB(0, 0, 255), CRGB(0, 0, 0)};
    const fl::XYMap layouts[] = {fl::XYMap::constructRectangularGrid(4, 4),
                                 fl::XYMap::constructSerpentine(4, 4)};
    for (const auto &layout : layouts) {
        CRGB output[16] = {};
        fl::upscale(input, output, 2, 2, layout);
        FL_CHECK_EQ(output[layout.mapToIndex(0, 0)], input[0]);
        FL_CHECK_EQ(output[layout.mapToIndex(3, 0)], input[1]);
        FL_CHECK_EQ(output[layout.mapToIndex(0, 3)], input[2]);
        FL_CHECK_EQ(output[layout.mapToIndex(3, 3)], input[3]);
        // At dx = dy = 85, the truncated weights are 114, 56, 56, 28.
        FL_CHECK_EQ(output[layout.mapToIndex(1, 1)], CRGB(114, 56, 56));
    }
}
