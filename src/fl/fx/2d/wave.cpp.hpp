/// @file wave.cpp
/// @brief Implementation of gradient-based wave color mapping with batch optimization

#include "fl/fx/2d/wave.h"

#include "fl/math/math.h"
#include "fl/stl/span.h"
#include "fl/stl/noexcept.h"

namespace fl {

void WaveCrgbGradientMap::mapWaveToLEDs(const XYMap &xymap,
                                        WaveSimulation2D &waveSim, fl::span<CRGB> leds) FL_NO_EXCEPT {
    const fl::u32 width = waveSim.getWidth();
    const fl::u32 height = waveSim.getHeight();
    u8 values[32];
    CRGB colors[32] = {};  // An empty gradient fills nothing: stay black.
    for (fl::u32 y = 0; y < height; y++) {
        for (fl::u32 x = 0; x < width; x += sizeof(values)) {
            const fl::size n = fl::min<fl::size>(sizeof(values), width - x);
            waveSim.getu8Row(x, y, fl::span<u8>(values, n));
            mGradient.fill(fl::span<const u8>(values, n),
                           fl::span<CRGB>(colors, n));
            for (fl::size i = 0; i < n; i++) {
                leds[xymap(x + i, y)] = colors[i];
            }
        }
    }
}

} // namespace fl
