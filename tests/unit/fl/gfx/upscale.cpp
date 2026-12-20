#include "test.h"
#include "crgb.h"
#include "fl/gfx/upscale.h"
#include "fl/math/xymap.h"

using namespace fl;

namespace {

FL_TEST_CASE("upscale handles 255 and 256 on every axis in both layouts") {
    for (int axis = 0; axis < 4; ++axis) {
        for (int dimension = 255; dimension <= 256; ++dimension) {
            const u16 inputWidth = axis == 0 ? dimension : 2;
            const u16 inputHeight = axis == 1 ? dimension : 2;
            const u16 outputWidth = axis == 2 ? dimension : 2;
            const u16 outputHeight = axis == 3 ? dimension : 2;
            CRGB input[512];
            for (int i = 0; i < inputWidth * inputHeight; ++i) {
                input[i] = CRGB::Red;
            }
            input[inputWidth * inputHeight - 1] = CRGB::Green;

            for (int serpentine = 0; serpentine < 2; ++serpentine) {
                XYMap map(outputWidth, outputHeight, serpentine != 0);
                CRGB output[512];
                for (int i = 0; i < outputWidth * outputHeight; ++i) {
                    output[i] = CRGB::Blue;
                }
                upscale(input, output, inputWidth, inputHeight, map);
                for (int i = 0; i < outputWidth * outputHeight; ++i) {
                    FL_CHECK_EQ(output[i].b, 0);
                }
                const u16 last = map.mapToIndex(outputWidth - 1, outputHeight - 1);
                FL_CHECK_EQ(output[last], input[inputWidth * inputHeight - 1]);
            }
        }
    }
}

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

} // anonymous namespace
