// ok standalone
// #3113 host baseline: whole WaveSimulation2D_Real::update() from the start
// state of the wave2dPerf RPC, against the same step with the scalar row.

#include "FastLED.h"
#include "fl/math/wave/wave_perf_bench.h"
#include "fl/math/wave/wave_row_kernel.h"
#include "fl/stl/cstdio.h"
#include "fl/stl/vector.h"
#include "profile_result.h"

namespace {

struct ScalarSim {
    ScalarSim(int s, bool nine) : side(s), stride(s + 2), nine_point(nine) {
        a.resize(stride * stride);
        b.resize(stride * stride);
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                a[(y + 1) * stride + x + 1] = fl::wave_detail::float_to_fixed(
                    ((x + y) & 1) ? -0.5f : 0.5f);
            }
        }
    }
    void update() {
        fl::i16* c = a.data();
        for (int j = 0; j < stride; ++j) {
            c[j * stride] = c[j * stride + 1];
            c[j * stride + side + 1] = c[j * stride + side];
        }
        for (int i = 0; i < stride; ++i) {
            c[i] = c[stride + i];
            c[(side + 1) * stride + i] = c[side * stride + i];
        }
        for (int j = 1; j <= side; ++j) {
            const fl::i16* r = c + j * stride;
            fl::wave_detail::updateWaveRowScalar(
                {fl::span<const fl::i16>(r - stride, stride),
                 fl::span<const fl::i16>(r, stride),
                 fl::span<const fl::i16>(r + stride, stride),
                 fl::span<fl::i16>(b.data() + j * stride, stride), speed, decay,
                 -32768, nine_point});
        }
        fl::swap(a, b);
    }
    int side, stride;
    bool nine_point;
    fl::i16 speed = fl::wave_detail::float_to_fixed(0.16f);
    fl::i16 decay = static_cast<fl::i16>(
        fl::wave_detail::compute_damp_decay_q15(6.0f));
    fl::vector<fl::i16> a, b;
};

template <typename Sim> fl::u32 timeUs(Sim& sim, int n) {
    const fl::u32 start = fl::micros();
    for (int i = 0; i < n; ++i) {
        sim.update();
    }
    return fl::micros() - start;
}

bool run(int side, bool nine) {
    const int n = 409600 / (side * side) + 10;
    auto sim = fl::wave_perf::makeBenchSim(
        side, side,
        nine ? fl::LaplacianStencil::NinePointIsotropic
             : fl::LaplacianStencil::FivePoint);
    if (!sim) {
        return false;
    }
    ScalarSim scalar(side, nine);
    scalar.update();  // makeBenchSim does one warm-up update.
    fl::u32 best_selected = 0xffffffffu;
    fl::u32 best_scalar = 0xffffffffu;
    for (int t = 0; t < 25; ++t) {
        best_selected = fl::min(best_selected, timeUs(*sim, n));
        best_scalar = fl::min(best_scalar, timeUs(scalar, n));
    }
    for (int y = 0; y < side; ++y) {
        for (int x = 0; x < side; ++x) {
            if (sim->geti16(x, y) !=
                scalar.a[(y + 1) * scalar.stride + x + 1]) {
                fl::printf("MISMATCH %d\n", side);
                return false;
            }
        }
    }
    char target[32];
    fl::snprintf(target, sizeof(target), "wave2d_%dpt_%dx%d", nine ? 9 : 5,
                 side, side);
    ProfileResultBuilder::print_result("selected", target, n, best_selected);
    ProfileResultBuilder::print_result("scalar", target, n, best_scalar);
    return true;
}

}  // namespace

int main() {
    const int sides[] = {16, 32, 64, 128, 200};
    for (int side : sides) {
        if (!run(side, false) || !run(side, true)) {
            return 1;
        }
    }
    return 0;
}
