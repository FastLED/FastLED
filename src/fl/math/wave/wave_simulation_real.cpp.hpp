// Based on works and code by Shawn Silverman.

#include "fl/stl/stdint.h"

#include "fl/math/math.h"
#include "fl/math/wave/wave_row_kernel.h"
#include "fl/math/wave/wave_simulation_real.h"
#include "fl/stl/noexcept.h"
#include "fl/system/heap.h"

namespace fl {

// Define Q15 conversion constants.
// #define FIXED_SCALE (1 << 15) // 32768: 1.0 in Q15
#define INT16_POS (32767)  // Maximum value for i16
#define INT16_NEG (-32768) // Minimum value for i16

namespace wave_detail { // Anonymous namespace for internal linkage
// Convert float to fixed Q15.
// i16 float_to_fixed(float f) { return (i16)(f * FIXED_SCALE); }

i16 float_to_fixed(float f) FL_NO_EXCEPT {
    f = fl::clamp(f, -1.0f, 1.0f);
    if (f < 0.0f) {
        return static_cast<i16>(f * 32768.0f);
    } else {
        return (i16)(f * INT16_POS); // Round to nearest
    }
}

// Convert fixed Q15 to float.
float fixed_to_float(i16 f) FL_NO_EXCEPT {
    // return ((float)f) / FIXED_SCALE;
    if (f < 0) {
        return static_cast<float>(f) / 32768.0f; // Negative values
    } else {
        return ((float)f) / INT16_POS; // Positive values
    }
}

// // Multiply two Q15 fixed point numbers.
// i16 fixed_mul(i16 a, i16 b) {
//     return (i16)(((i32)a * b) >> 15);
// }

// Precompute the Q15 damping decay factor for a power-of-two exponent.
// The damping update is `f_new = f * (1 - 1/2^damp)`, equivalent to the
// arithmetic-shift form `f -= f >> damp` (modulo 1-LSB rounding). Caching
// it as Q15 here lets the kernel use a single Q15 multiply per cell and
// opens the door to non-power-of-two damping if the public API ever
// needs it (today it's still int-only). damp <= 0 means no decay.
i16 compute_damp_decay_q15(int damp) FL_NO_EXCEPT {
    if (damp <= 0) return INT16_POS;  // ~1.0 — no decay
    // At this exponent the decay rounds to 1.0f; avoid an oversized shift.
    if (damp >= 32) return INT16_POS;
    const float decay = 1.0f - 1.0f / static_cast<float>(u32(1) << damp);
    return float_to_fixed(decay);
}
void allocateGrids(vector<i16>& first, vector<i16>& second, fl::size cells,
                   fl::size free_bytes, memory_resource* internal) FL_NO_EXCEPT {
    // Assignment must not grow a small internal grid past the budget.
    first.swap(vector<i16>());
    second.swap(vector<i16>());
    // The padded 128x128 pair takes 67,600 bytes. Limit each simulation
    // to 72 KiB and half the available SRAM, leaving room for other users.
    // Compare cell counts so even very large requested sizes cannot wrap.
    constexpr fl::size kMaxCells = (72UL * 1024) / (2 * sizeof(i16));
    if (cells <= kMaxCells && cells <= free_bytes / (4 * sizeof(i16))) {
        vector<i16> a(internal), b(internal);
        a.resize(cells);
        if (a.size() == cells) {
            b.resize(cells);
            if (b.size() == cells) {
                first.swap(a);
                second.swap(b);
                return;
            }
        }
    }
    // Release any partial internal allocation before retrying both grids.
    first.resize(cells);
    second.resize(cells);
}
} // namespace wave_detail

WaveSimulation1D_Real::WaveSimulation1D_Real(u32 len, float courantSq,
                                             int dampening) FL_NO_EXCEPT
    : length(len),
      grid1(length + 2), // Initialize vector with correct size
      grid2(length + 2), // Initialize vector with correct size
      whichGrid(0),
      // CFL stability bound for the explicit leapfrog 5-point stencil in 1D
      // is C^2 <= 1. Negative speed has no physical meaning. Clamp at the
      // boundary to keep the Q15 fixed-point kernel both stable and within
      // i32 overflow margins (paired with the i64 promote in update()).
      mCourantSq(wave_detail::float_to_fixed(fl::clamp(courantSq, 0.0f, 1.0f))),
      mDampenening(dampening),
      mDampDecayQ15(wave_detail::compute_damp_decay_q15(dampening)) {
    // Additional initialization can be added here if needed.
}

void WaveSimulation1D_Real::setSpeed(float something) FL_NO_EXCEPT {
    // See constructor for clamp rationale.
    mCourantSq = wave_detail::float_to_fixed(fl::clamp(something, 0.0f, 1.0f));
}

void WaveSimulation1D_Real::setDampening(int damp) FL_NO_EXCEPT {
    mDampenening = damp;
    mDampDecayQ15 = wave_detail::compute_damp_decay_q15(damp);
}

int WaveSimulation1D_Real::getDampenening() const FL_NO_EXCEPT { return mDampenening; }

float WaveSimulation1D_Real::getSpeed() const FL_NO_EXCEPT {
    return wave_detail::fixed_to_float(mCourantSq);
}

i16 WaveSimulation1D_Real::geti16(fl::size x) const FL_NO_EXCEPT {
    if (x >= length) {
        FL_WARN("Out of range.");
        return 0;
    }
    const i16 *curr = (whichGrid == 0) ? grid1.data() : grid2.data();
    return curr[x + 1];
}

i16 WaveSimulation1D_Real::geti16Previous(fl::size x) const FL_NO_EXCEPT {
    if (x >= length) {
        FL_WARN("Out of range.");
        return 0;
    }
    const i16 *prev = (whichGrid == 0) ? grid2.data() : grid1.data();
    return prev[x + 1];
}

float WaveSimulation1D_Real::getf(fl::size x) const FL_NO_EXCEPT {
    if (x >= length) {
        FL_WARN("Out of range.");
        return 0.0f;
    }
    // Retrieve value from the active grid (offset by 1 for boundary).
    const i16 *curr = (whichGrid == 0) ? grid1.data() : grid2.data();
    return wave_detail::fixed_to_float(curr[x + 1]);
}

bool WaveSimulation1D_Real::has(fl::size x) const FL_NO_EXCEPT { return (x < length); }

void WaveSimulation1D_Real::set(fl::size x, float value) FL_NO_EXCEPT {
    if (x >= length) {
        FL_WARN("warning X value too high");
        return;
    }
    i16 *curr = (whichGrid == 0) ? grid1.data() : grid2.data();
    curr[x + 1] = wave_detail::float_to_fixed(value);
}

void WaveSimulation1D_Real::update() FL_NO_EXCEPT {
    i16 *curr = (whichGrid == 0) ? grid1.data() : grid2.data();
    i16 *next = (whichGrid == 0) ? grid2.data() : grid1.data();

    // Update boundaries with a Neumann (zero-gradient) condition:
    curr[0] = curr[1];
    curr[length + 1] = curr[length];

    i32 mCourantSq32 = static_cast<i32>(mCourantSq);
    // Hoist the lower-saturation bound: in half-duplex mode the new value
    // must be >= 0 (negative parts of the wave are clipped); in full-duplex
    // mode the full Q15 negative range is allowed. Folding this into the
    // per-cell clamp via fl::clamp lets us drop the dedicated second pass
    // that used to walk the whole grid after the update loop.
    const i32 q15_min = mHalfDuplex ? 0 : -32768;
    // Iterate over each inner cell.
    for (fl::size i = 1; i < length + 1; i++) {
        // Compute the 1D Laplacian:
        // lap = curr[i+1] - 2 * curr[i] + curr[i-1]
        i32 lap =
            (i32)curr[i + 1] - (i32)curr[i] * 2 + curr[i - 1];

        // Multiply the Laplacian by the simulation speed using Q15 arithmetic.
        // Promote to i64 before the multiply. With the 1D CFL clamp at 1.0,
        // max |mCourantSq32| = 32767 and max |lap| ~131,070 (saturated
        // alternating cells) give a worst-case product of ~4.3e9 — past
        // i32 max (2.15e9). The i64 promote also acts as a safety net if
        // the clamp is ever regressed; pre-clamp the same product could
        // already reach ~4.3e9 in 1D and ~8.6e9 in 2D.
        i32 term = static_cast<i32>(
            (static_cast<i64>(mCourantSq32) * lap) >> 15);

        // Compute the new value:
        // f = -next[i] + 2 * curr[i] + term
        i32 f = -(i32)next[i] + (i32)curr[i] * 2 + term;

        // Apply damping: use a precomputed Q15 multiplier in place of the
        // arithmetic shift. Functionally equivalent for power-of-two damp
        // (modulo 1-LSB rounding) but generalizes cleanly to non-power-of-
        // two damping if the public API ever needs it. On Cortex-M4+ this
        // lowers to a single smmlsr/smulwb; on AVR it's a 16x32 multiply
        // (~30 cycles) — same ballpark as the shift but cleaner semantics.
        f = static_cast<i32>(
            (static_cast<i64>(f) * mDampDecayQ15) >> 15);

        // Clamp f into [q15_min, 32767] in a single step. q15_min is 0 when
        // half-duplex is on, -32768 otherwise. This subsumes both the Q15
        // saturation clamp and the post-pass that used to zero negatives.
        next[i] = static_cast<i16>(fl::clamp(f, q15_min, static_cast<i32>(32767)));
    }

    // Toggle the active grid.
    whichGrid ^= 1;
}

WaveSimulation2D_Real::WaveSimulation2D_Real(memory_resource* grids,
                                             u32 W, u32 H, float speed,
                                             float dampening) FL_NO_EXCEPT
    : width(W), height(H), stride(W + 2),
      grid1(grids ? grids : default_memory_resource()),
      grid2(grids ? grids : default_memory_resource()), whichGrid(0),
      // CFL stability bound for the explicit leapfrog 5-point stencil in 2D
      // is C^2 <= 1/2. Negative speed has no physical meaning. Clamp at the
      // boundary to keep the Q15 fixed-point kernel both stable and within
      // i32 overflow margins (paired with the i64 promote in update()).
      mCourantSq(wave_detail::float_to_fixed(fl::clamp(speed, 0.0f, 0.5f))),
      // Dampening exponent; e.g., 6 means a factor of 2^6 = 64.
      mDampening(static_cast<int>(dampening)),
      mDampDecayQ15(wave_detail::compute_damp_decay_q15(static_cast<int>(dampening))),
      mAutoStorage(!grids && internal_memory_resource() != default_memory_resource()) {
    // W + 2, H + 2 and the size in bytes must not wrap around.
    constexpr u32 kMaxSide = 0xFFFFFFFFu - 2;
    constexpr fl::size kMaxCells = static_cast<fl::size>(-1) / sizeof(i16);
    fl::size cells = 0;
    if (W <= kMaxSide && H <= kMaxSide && H + 2 <= kMaxCells / (W + 2)) {
        cells = static_cast<fl::size>(W + 2) * (H + 2);
        resizeGrids(cells);
    }
    requireCells(cells);
}

void WaveSimulation2D_Real::resizeGrids(fl::size cells) FL_NO_EXCEPT {
    if (mAutoStorage) {
        const HeapInfo heap = getFreeHeap();
        wave_detail::allocateGrids(grid1, grid2, cells,
                                   heap.has_psram() ? heap.free_sram : 0,
                                   internal_memory_resource());
    } else {
        grid1.resize(cells);
        grid2.resize(cells);
    }
}

void WaveSimulation2D_Real::requireCells(fl::size cells) FL_NO_EXCEPT {
    if (cells == 0 || grid1.size() != cells || grid2.size() != cells) {
        FL_WARN("WaveSimulation2D: no memory for a " << width << "x" << height
                                                     << " grid");
        width = 0;
        height = 0;
    }
}

WaveSimulation2D_Real::WaveSimulation2D_Real(
    const WaveSimulation2D_Real& other) FL_NO_EXCEPT
    : grid1(other.grid1.get_resource()), grid2(other.grid2.get_resource()),
      mAutoStorage(other.mAutoStorage) {
    *this = other;
}

WaveSimulation2D_Real& WaveSimulation2D_Real::operator=(
    const WaveSimulation2D_Real& other) FL_NO_EXCEPT {
    if (this == &other) {
        return *this;
    }
    width = other.width;
    height = other.height;
    stride = other.stride;
    whichGrid = other.whichGrid;
    mCourantSq = other.mCourantSq;
    mDampening = other.mDampening;
    mDampDecayQ15 = other.mDampDecayQ15;
    mHalfDuplex = other.mHalfDuplex;
    mXCylindrical = other.mXCylindrical;
    mStencil = other.mStencil;
    if (!other.valid()) {
        grid1.clear();
        grid2.clear();
        return *this;
    }
    if (mAutoStorage &&
        (grid1.size() != other.grid1.size() || grid2.size() != other.grid2.size())) {
        resizeGrids(other.grid1.size());
        requireCells(other.grid1.size());
        if (!valid()) {
            return *this;
        }
    }
    grid1 = other.grid1;
    grid2 = other.grid2;
    requireCells(other.grid1.size());
    return *this;
}

bool WaveSimulation2D_Real::valid() const FL_NO_EXCEPT {
    return width > 0 && height > 0;
}

WaveSimulation2D_Real::WaveSimulation2D_Real(u32 W, u32 H,
                                             float speed, float dampening) FL_NO_EXCEPT
    : WaveSimulation2D_Real(nullptr, W, H, speed, dampening) {}

WaveSimulation2D_Real::WaveSimulation2D_Real(PsramStorage, u32 W, u32 H,
                                             float speed, float dampening) FL_NO_EXCEPT
    : WaveSimulation2D_Real(psram_memory_resource(), W, H, speed, dampening) {}

WaveSimulation2D_Real::WaveSimulation2D_Real(InternalStorage, u32 W, u32 H,
                                             float speed, float dampening) FL_NO_EXCEPT
    : WaveSimulation2D_Real(internal_memory_resource(), W, H, speed, dampening) {}

void WaveSimulation2D_Real::setSpeed(float something) FL_NO_EXCEPT {
    // See constructor for clamp rationale.
    mCourantSq = wave_detail::float_to_fixed(fl::clamp(something, 0.0f, 0.5f));
}

void WaveSimulation2D_Real::setDampening(int damp) FL_NO_EXCEPT {
    mDampening = damp;
    mDampDecayQ15 = wave_detail::compute_damp_decay_q15(damp);
}

int WaveSimulation2D_Real::getDampenening() const FL_NO_EXCEPT { return mDampening; }

float WaveSimulation2D_Real::getSpeed() const FL_NO_EXCEPT {
    return wave_detail::fixed_to_float(mCourantSq);
}

float WaveSimulation2D_Real::getf(fl::size x, fl::size y) const FL_NO_EXCEPT {
    if (x >= width || y >= height) {
        FL_WARN("Out of range: " << x << ", " << y);
        return 0.0f;
    }
    const i16 *curr = (whichGrid == 0 ? grid1.data() : grid2.data());
    return wave_detail::fixed_to_float(curr[(y + 1) * stride + (x + 1)]);
}

i16 WaveSimulation2D_Real::geti16(fl::size x, fl::size y) const FL_NO_EXCEPT {
    if (x >= width || y >= height) {
        FL_WARN("Out of range: " << x << ", " << y);
        return 0;
    }
    const i16 *curr = (whichGrid == 0 ? grid1.data() : grid2.data());
    return curr[(y + 1) * stride + (x + 1)];
}

i16 WaveSimulation2D_Real::geti16Previous(fl::size x, fl::size y) const FL_NO_EXCEPT {
    if (x >= width || y >= height) {
        FL_WARN("Out of range: " << x << ", " << y);
        return 0;
    }
    const i16 *prev = (whichGrid == 0 ? grid2.data() : grid1.data());
    return prev[(y + 1) * stride + (x + 1)];
}

fl::span<const i16> WaveSimulation2D_Real::getRow(fl::size y) const FL_NO_EXCEPT {
    if (y >= height) {
        return {};
    }
    const fl::vector<i16> &curr = whichGrid == 0 ? grid1 : grid2;
    return fl::span<const i16>(curr.data() + (y + 1) * stride + 1, width);
}

bool WaveSimulation2D_Real::has(fl::size x, fl::size y) const FL_NO_EXCEPT {
    return (x < width && y < height);
}

void WaveSimulation2D_Real::setf(fl::size x, fl::size y, float value) FL_NO_EXCEPT {
    i16 v = wave_detail::float_to_fixed(value);
    return seti16(x, y, v);
}

void WaveSimulation2D_Real::seti16(fl::size x, fl::size y, i16 value) FL_NO_EXCEPT {
    if (x >= width || y >= height) {
        FL_WARN("Out of range: " << x << ", " << y);
        return;
    }
    i16 *curr = (whichGrid == 0 ? grid1.data() : grid2.data());
    curr[(y + 1) * stride + (x + 1)] = value;
}

void WaveSimulation2D_Real::update() FL_NO_EXCEPT {
    if (!valid()) return;
    i16 *curr = (whichGrid == 0 ? grid1.data() : grid2.data());
    i16 *next = (whichGrid == 0 ? grid2.data() : grid1.data());

    // Update horizontal boundaries.
    for (fl::size j = 0; j < height + 2; ++j) {
        if (mXCylindrical) {
            curr[j * stride + 0] = curr[j * stride + width];
            curr[j * stride + (width + 1)] = curr[j * stride + 1];
        } else {
            curr[j * stride + 0] = curr[j * stride + 1];
            curr[j * stride + (width + 1)] = curr[j * stride + width];
        }
    }

    // Update vertical boundaries.
    for (fl::size i = 0; i < width + 2; ++i) {
        curr[0 * stride + i] = curr[1 * stride + i];
        curr[(height + 1) * stride + i] = curr[height * stride + i];
    }

    // Update each inner row. The kernel (scalar or SIMD) lives in
    // wave_row_kernel.cpp.hpp. The stencil is chosen per row, not per cell.
    // FivePoint is the backward-compatible default; the wrapper class
    // WaveSimulation2D auto-selects NinePointIsotropic at high super-sample
    // factors where the anisotropy of the 5-point stencil becomes visually
    // obvious.
    //
    // floorQ15 folds half-duplex into the per-cell clamp instead of running a
    // second pass over the grid (especially expensive on PSRAM-backed grids).
    for (fl::size j = 1; j <= height; ++j) {
        const fl::size row = j * stride;
        const wave_detail::WaveRow2D args = {
            fl::span<const i16>(curr + (row - stride), stride),
            fl::span<const i16>(curr + row, stride),
            fl::span<const i16>(curr + (row + stride), stride),
            fl::span<i16>(next + row, stride),
            mCourantSq,
            mDampDecayQ15,
            static_cast<i16>(mHalfDuplex ? 0 : INT16_NEG),
            mStencil == LaplacianStencil::NinePointIsotropic};
        wave_detail::updateWaveRow(args);
    }

    // Swap the roles of the grids.
    whichGrid ^= 1;
}

} // namespace fl
