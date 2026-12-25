#pragma once

// Inner row kernel of WaveSimulation2D_Real::update(), split out so the
// vector backends can be compared with the scalar reference cell for cell.

#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"

namespace fl {
namespace wave_detail {

// One row of the leapfrog update. Every span is `width + 2` cells long: the
// inner cells are 1..width, with one halo cell at each end.
struct WaveRow2D {
    fl::span<const i16> above;
    fl::span<const i16> curr;
    fl::span<const i16> below;
    fl::span<i16> next;  // Holds the previous step on entry.
    i16 courantSqQ15;    // In [0, 0.5], see WaveSimulation2D_Real::setSpeed().
    i16 dampDecayQ15;    // In [0, 1).
    i16 floorQ15;        // Lower clamp: 0 when half-duplex, else -32768.
    bool ninePoint;      // NinePointIsotropic, else FivePoint.
};

// Reference implementation. Updates inner cells first..width.
void updateWaveRowScalar(const WaveRow2D& row, fl::size first = 1) FL_NO_EXCEPT;

// Vector implementation for the target: AVX2, SSE2, AArch64 NEON or ESP32-S3
// PIE when the compiler targets them, otherwise the scalar row. Always
// bit-identical to updateWaveRowScalar().
void updateWaveRow(const WaveRow2D& row) FL_NO_EXCEPT;

}  // namespace wave_detail
}  // namespace fl
