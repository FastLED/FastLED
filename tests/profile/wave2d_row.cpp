// ok standalone
// #3106: scalar vs selected SIMD backend for one 64x64 WaveSimulation2D_Real
// step, on identical inputs. Halo handling is excluded: it is shared.

#include "fl/math/wave/wave_row_kernel.h"
#include "fl/stl/chrono.h"
#include "fl/stl/vector.h"
#include "profile_result.h"

namespace {

using RowFn = void (*)(const fl::wave_detail::WaveRow2D&);

constexpr fl::size kSide = 64;
constexpr fl::size kStride = kSide + 2;
constexpr int kSteps = 4000;
constexpr int kTrials = 9;

void scalarRow(const fl::wave_detail::WaveRow2D& row) {
    fl::wave_detail::updateWaveRowScalar(row);
}

// Best of kTrials, to reject scheduler noise.
fl::u32 timeSteps(RowFn fn, bool nine_point, fl::u32* checksum) {
    fl::vector<fl::i16> curr(kStride * (kSide + 2));
    fl::vector<fl::i16> next(kStride * (kSide + 2));
    fl::u32 seed = 1;
    for (fl::size i = 0; i < curr.size(); ++i) {
        seed = seed * 1664525u + 1013904223u;
        curr[i] = static_cast<fl::i16>(seed >> 17);
    }
    fl::u32 best = 0xffffffffu;
    for (int trial = 0; trial < kTrials; ++trial) {
        const fl::u32 start = fl::micros();
        for (int step = 0; step < kSteps; ++step) {
            for (fl::size j = 1; j <= kSide; ++j) {
                const fl::i16* r = curr.data() + j * kStride;
                fn({fl::span<const fl::i16>(r - kStride, kStride),
                    fl::span<const fl::i16>(r, kStride),
                    fl::span<const fl::i16>(r + kStride, kStride),
                    fl::span<fl::i16>(next.data() + j * kStride, kStride),
                    5242, 32255, -32768, nine_point});
            }
            fl::swap(curr, next);
        }
        const fl::u32 elapsed = fl::micros() - start;
        best = elapsed < best ? elapsed : best;
    }
    for (fl::size i = 0; i < curr.size(); ++i) {
        *checksum = *checksum * 31u + static_cast<fl::u16>(curr[i]);
    }
    return best;
}

}  // namespace

int main() {
    const char* targets[] = {"wave2d_5pt_64x64", "wave2d_9pt_64x64"};
    for (int nine = 0; nine < 2; ++nine) {
        fl::u32 scalar_sum = 0;
        fl::u32 simd_sum = 0;
        const fl::u32 scalar = timeSteps(scalarRow, nine == 1, &scalar_sum);
        const fl::u32 simd = timeSteps(fl::wave_detail::updateWaveRow,
                                       nine == 1, &simd_sum);
        ProfileResultBuilder::print_result("scalar", targets[nine], kSteps,
                                           scalar);
        ProfileResultBuilder::print_result("selected", targets[nine], kSteps,
                                           simd);
        if (scalar_sum != simd_sum) {
            return 1;
        }
    }
    return 0;
}
