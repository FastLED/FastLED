#include "fl/gfx/upscale.h"
#include "fl/gfx/crgb.h"
#include "fl/math/xymap.h"
#include "test.h"
#include "fl/stl/stdint.h"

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

FL_TEST_CASE("upscale handles wide coordinate numerators on both axes") {
    for (int vertical = 0; vertical < 2; ++vertical) {
        const fl::u16 inputWidth = vertical ? 2 : 4097;
        const fl::u16 inputHeight = vertical ? 4097 : 2;
        const fl::u16 outputWidth = vertical ? 2 : 8194;
        const fl::u16 outputHeight = vertical ? 8194 : 2;
        CRGB input[4097 * 2] = {};
        input[inputWidth * inputHeight - 1].r = 255;
        // The penultimate sample lies between the last two input pixels.
        const fl::u64 coordinate = (fl::u64(8192) * 4096 * 256) / 8193;
        const fl::u8 expected = ((coordinate % 256) * 255 + 128) / 256;

        for (int serpentine = 0; serpentine < 2; ++serpentine) {
            CRGB output[8194 * 2] = {};
            fl::XYMap map(outputWidth, outputHeight, serpentine != 0);
            fl::upscale(input, output, inputWidth, inputHeight, map);
            const auto last = map.mapToIndex(outputWidth - 1, outputHeight - 1);
            FL_CHECK_EQ(output[last].r, 255);
            const fl::u16 x = vertical ? 1 : 8192;
            const fl::u16 y = vertical ? 8192 : 1;
            FL_CHECK_EQ(output[map.mapToIndex(x, y)].r, expected);
        }
    }
}
