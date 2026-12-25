/// @file    fluid_solver.h
/// @brief   Stable-Fluids solver core shared by the float and fixed-point tiers
///
/// FluidSolver is the grid algorithm; the Ops parameter supplies the cell type
/// and its arithmetic. fl::FluidSim picks the Ops for the target (see
/// fluid_sim.h), so sketches do not include this header directly.

#pragma once

// IWYU pragma: private, include "fl/fx/2d/fluid_sim.h"

#include "fl/math/math.h"
#include "fl/stl/algorithm.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"
#include "fl/stl/vector.h"

namespace fl {
namespace detail {

inline bool isFiniteFloat(float v) FL_NO_EXCEPT {
    return (v == v) && ((v - v) == 0.0f);
}

/// Cell box touched by a Gaussian splat.
struct SplatBounds {
    float invR2 = 0.0f;
    i32 i0 = 0, i1 = 0, j0 = 0, j1 = 0;

    bool compute(float x, float y, float radius, u16 w, u16 h) FL_NO_EXCEPT {
        if (!isFiniteFloat(x) || !isFiniteFloat(y) || !isFiniteFloat(radius) ||
            radius <= 0.0f) {
            return false;
        }
        const float r2 = radius * radius;
        if (!(r2 > 0.0f)) {
            return false;
        }
        invR2 = 1.0f / r2;
        if (!isFiniteFloat(invR2)) {
            return false;
        }
        const float span = 3.0f * radius;
        const float maxW = static_cast<float>(w);
        const float maxH = static_cast<float>(h);
        const float minXf = fl::max(1.0f, x - span);
        const float maxXf = fl::min(maxW, x + span + 1.0f);
        const float minYf = fl::max(1.0f, y - span);
        const float maxYf = fl::min(maxH, y + span + 1.0f);
        if (!isFiniteFloat(minXf) || !isFiniteFloat(maxXf) ||
            !isFiniteFloat(minYf) || !isFiniteFloat(maxYf) ||
            minXf > maxXf || minYf > maxYf) {
            return false;
        }
        i0 = static_cast<i32>(minXf);
        i1 = static_cast<i32>(maxXf);
        j0 = static_cast<i32>(minYf);
        j1 = static_cast<i32>(maxYf);
        return true;
    }
};

/// One field of a splat and its amount at the center.
template <typename Cell> struct Deposit {
    fl::vector<Cell> &field;
    float amount;
};

/// Float cells: the reference tier, used wherever the target has an FPU.
struct FluidFloatOps {
    using Cell = float;
    static constexpr u16 kMaxDim = 65533u; // +2 ghost cells must fit u16

    static float toFloat(Cell d) FL_NO_EXCEPT { return d; }
    static Cell average(Cell a, Cell b) FL_NO_EXCEPT { return 0.5f * (a + b); }

    /// Multiplies every density cell by a decay factor in [0, 1].
    struct Decay {
        void setFactor(float factor) FL_NO_EXCEPT { mFactor = factor; }
        Cell operator()(Cell d) FL_NO_EXCEPT { return d * mFactor; }
        float mFactor = 1.0f;
    };

    /// One Gauss-Seidel update of (1 + 4a) x - a * neighbours = x0.
    struct Diffusion {
        explicit Diffusion(float a) FL_NO_EXCEPT
            : mA(a), mRecip(1.0f / (1.0f + 4.0f * a)) {}
        Cell operator()(Cell x0, Cell sum) const FL_NO_EXCEPT {
            return (x0 + mA * sum) * mRecip;
        }
        float mA;
        float mRecip;
    };

    /// Divergence, one Gauss-Seidel pressure update, and gradient removal.
    struct Pressure {
        Pressure(u16 width, u16 iterations) FL_NO_EXCEPT
            : mH(1.0f / static_cast<float>(width)) {
            (void)iterations;
        }
        Cell divergence(Cell r, Cell l, Cell d, Cell u) const FL_NO_EXCEPT {
            return -0.5f * mH * (r - l + d - u);
        }
        void scale(fl::vector<Cell> &) FL_NO_EXCEPT {}
        Cell operator()(Cell div, Cell sum) const FL_NO_EXCEPT {
            return (div + sum) * 0.25f;
        }
        Cell subtractGradient(Cell vel, Cell hi, Cell lo) const FL_NO_EXCEPT {
            return vel - 0.5f * (hi - lo) / mH;
        }
        float mH;
    };

    /// Back-traced sample position along one axis.
    struct Trace {
        Trace(float dt, u16 size) FL_NO_EXCEPT
            : mDt0(dt * static_cast<float>(size)),
              mMax(static_cast<float>(size) + 0.5f) {}
        /// Returns the lower cell index; frac is the weight of the next cell.
        u16 operator()(u16 cell, Cell vel, float &frac) const FL_NO_EXCEPT {
            const float x = fl::clamp(static_cast<float>(cell) - mDt0 * vel,
                                      0.5f, mMax);
            const u16 lower = static_cast<u16>(x);
            frac = x - static_cast<float>(lower);
            return lower;
        }
        float mDt0;
        float mMax;
    };
    using Fraction = float;

    static Cell bilinear(Cell d00, Cell d01, Cell d10, Cell d11, float s1,
                         float t1) FL_NO_EXCEPT {
        const float s0 = 1.0f - s1;
        const float t0 = 1.0f - t1;
        return s0 * (t0 * d00 + t1 * d01) + s1 * (t0 * d10 + t1 * d11);
    }

    static void splat(fl::span<const Deposit<Cell>> deposits,
                      fl::vector<Cell> &, u32 stride, const SplatBounds &box,
                      float x, float y, float dt) FL_NO_EXCEPT {
        for (i32 j = box.j0; j <= box.j1; ++j) {
            const float dy = static_cast<float>(j) - y;
            for (i32 i = box.i0; i <= box.i1; ++i) {
                const float dx = static_cast<float>(i) - x;
                const float w = fl::expf(-(dx * dx + dy * dy) * box.invR2);
                if (w < 0.001f) {
                    continue;
                }
                const size_t idx =
                    static_cast<size_t>(i) +
                    static_cast<size_t>(stride) * static_cast<size_t>(j);
                for (const Deposit<Cell> &deposit : deposits) {
                    deposit.field[idx] += dt * deposit.amount * w;
                }
            }
        }
    }

    /// Maps density to a brightness ramp clamped to [0, 1].
    struct Ramp {
        Ramp(float black, float range) FL_NO_EXCEPT : mBlack(black),
                                                      mRange(range) {}
        float operator()(Cell d) const FL_NO_EXCEPT {
            const float v01 = (d > mBlack) ? (d - mBlack) / mRange : 0.0f;
            return v01 > 1.0f ? 1.0f : v01;
        }
        /// base + n * v01, truncated to a byte.
        static u8 mix(u8 base, u8 n, float v01) FL_NO_EXCEPT {
            return static_cast<u8>(static_cast<float>(base) +
                                   static_cast<float>(n) * v01);
        }
        float mBlack;
        float mRange;
    };
};

/// Integer cells for targets that emulate float in software.
///
/// Every field is s12.20. At s16.16 the rounding of slow velocities bends the
/// flow visibly away from the float tier within a few hundred frames, and a
/// slow dissipation rounds back to the same value so dye never fades out.
/// Cells saturate at +/-512 so that the sum of four neighbours fits i32.
struct FluidFixedOps {
    using Cell = i32;
    static constexpr u16 kMaxDim = 32766u; // positions are s16.16
    static constexpr int kFracBits = 20;
    static constexpr i32 kHalf = static_cast<i32>(static_cast<u32>(1) << (kFracBits - 1));
    static constexpr i32 kCellMax = static_cast<i32>((static_cast<u32>(1) << 29) - 1u);

    static float toFloat(Cell d) FL_NO_EXCEPT {
        return static_cast<float>(d) / unit(kFracBits);
    }
    static Cell average(Cell a, Cell b) FL_NO_EXCEPT { return (a + b) >> 1; }

    /// Hands the fraction lost by each cell on to the next one, and from the
    /// last cell to the next step. Rounding cells on their own would hold a
    /// dim cell at one value forever. At a factor of one nothing changes.
    struct Decay {
        void setFactor(float factor) FL_NO_EXCEPT {
            mFactor = toFixed(factor, 30, kOneQ30);
        }
        Cell operator()(Cell d) FL_NO_EXCEPT {
            const i64 scaled = static_cast<i64>(d) * mFactor + mCarry;
            mCarry = static_cast<i32>(scaled & (kOneQ30 - 1));
            return static_cast<i32>(scaled >> 30);
        }
        i32 mFactor = kOneQ30;
        i32 mCarry = 0;
    };

    /// x0 / (1 + 4a) + sum * a / (1 + 4a). The two weights are built to sum to
    /// exactly one so that repeated diffusion neither creates nor loses dye.
    struct Diffusion {
        explicit Diffusion(float a) FL_NO_EXCEPT {
            const float a0 = a > 0.0f ? a : 0.0f;
            mNeighbour = toFixed(a0 / (1.0f + 4.0f * a0), 30, kOneQ30 / 4);
            mCenter = kOneQ30 - 4 * mNeighbour;
        }
        Cell operator()(Cell x0, Cell sum) const FL_NO_EXCEPT {
            return static_cast<i32>((static_cast<i64>(x0) * mCenter +
                                     static_cast<i64>(sum) * mNeighbour +
                                     (kOneQ30 / 2)) >>
                                    30);
        }
        i32 mCenter;
        i32 mNeighbour;
    };

    /// Solves for p * width instead of p: the grid spacing cancels between
    /// divergence and gradient, and dividing by it first would cost
    /// log2(width) bits.
    struct Pressure {
        Pressure(u16 width, u16 iterations) FL_NO_EXCEPT
            : mIterations(iterations) {
            (void)width;
        }
        Cell divergence(Cell r, Cell l, Cell d, Cell u) const FL_NO_EXCEPT {
            // Fits: kCellMax is 2^29, so the sum is below 2^31.
            return negate((r - l + d - u) >> 1);
        }
        /// Each sweep grows |p| by at most max|div| / 2, so |div| * (2n + 1)
        /// bounds every intermediate. Keep it below 2^30, which leaves room
        /// for rounding. Shifting div is what lets the solve stay in 32 bits.
        /// Ordinary velocities need no shift: at 12 iterations the limit is a
        /// divergence of 40.
        void scale(fl::vector<Cell> &div) FL_NO_EXCEPT {
            u32 peak = 0;
            for (size_t i = 0; i < div.size(); ++i) {
                peak |= static_cast<u32>(div[i] < 0 ? negate(div[i]) : div[i]);
            }
            const u64 bound =
                static_cast<u64>(peak) * (2u * static_cast<u32>(mIterations) + 1u);
            while ((bound >> mShift) > 0x3fffffffu) {
                ++mShift;
            }
            if (mShift > 0) {
                for (size_t i = 0; i < div.size(); ++i) {
                    div[i] >>= mShift;
                }
            }
        }
        Cell operator()(Cell div, Cell sum) const FL_NO_EXCEPT {
            return (div + sum) >> 2;
        }
        Cell subtractGradient(Cell vel, Cell hi, Cell lo) const FL_NO_EXCEPT {
            const i64 grad =
                static_cast<i64>(hi - lo) * static_cast<i64>(static_cast<u32>(1) << mShift);
            return saturate(vel - ((grad + 1) >> 1));
        }
        u16 mIterations;
        u8 mShift = 0;
    };

    struct Trace {
        Trace(float dt, u16 size) FL_NO_EXCEPT
            : mDt0(toFixed(dt * static_cast<float>(size), 16, 0x7fffffff)),
              mMax(static_cast<i32>((static_cast<u32>(size) << 16) + 0x8000u)) {}
        u16 operator()(u16 cell, Cell vel, i32 &frac) const FL_NO_EXCEPT {
            const i64 x = static_cast<i64>(static_cast<u32>(cell) << 16) -
                          ((static_cast<i64>(mDt0) * vel + kHalf) >> kFracBits);
            const i32 pos = x < 0x8000 ? 0x8000
                                       : (x > mMax ? mMax : static_cast<i32>(x));
            frac = pos & 0xffff;
            return static_cast<u16>(pos >> 16);
        }
        i32 mDt0;
        i32 mMax;
    };
    using Fraction = i32;

    static Cell bilinear(Cell d00, Cell d01, Cell d10, Cell d11, i32 s1,
                         i32 t1) FL_NO_EXCEPT {
        return lerp(lerp(d00, d01, t1), lerp(d10, d11, t1), s1);
    }

    /// The Gaussian is separable, so this needs one exp per row and column
    /// instead of one per cell. Column weights go in scratch (>= width + 2).
    static void splat(fl::span<const Deposit<Cell>> deposits,
                      fl::vector<Cell> &scratch, u32 stride,
                      const SplatBounds &box, float x, float y,
                      float dt) FL_NO_EXCEPT {
        for (i32 i = box.i0; i <= box.i1; ++i) {
            const float dx = static_cast<float>(i) - x;
            scratch[static_cast<size_t>(i)] =
                toFixed(fl::expf(-dx * dx * box.invR2), 30, kOneQ30);
        }
        const i32 cutoff = kOneQ30 / 1000;
        for (i32 j = box.j0; j <= box.j1; ++j) {
            const float dy = static_cast<float>(j) - y;
            const i32 wy = toFixed(fl::expf(-dy * dy * box.invR2), 30, kOneQ30);
            for (const Deposit<Cell> &deposit : deposits) {
                // Only the weighted sum may saturate, so an amount beyond the
                // cell range is halved here and scaled back per cell. After
                // 12 halvings even the smallest weight fills the cell.
                float amount = dt * deposit.amount;
                i32 scale = 1;
                while (fl::abs(amount) >= 512.0f && scale < 4096) {
                    amount *= 0.5f;
                    scale *= 2;
                }
                const i32 peak = toFixed(amount, kFracBits, kCellMax);
                for (i32 i = box.i0; i <= box.i1; ++i) {
                    const i32 w = mulQ30(wy, scratch[static_cast<size_t>(i)]);
                    if (w < cutoff) {
                        continue;
                    }
                    Cell &cell = deposit.field[static_cast<size_t>(i) +
                                               static_cast<size_t>(stride) *
                                                   static_cast<size_t>(j)];
                    cell = saturate(static_cast<i64>(cell) +
                                    static_cast<i64>(mulQ30(peak, w)) * scale);
                }
            }
        }
    }

    /// Ramp values are 0..65536. The settings are not limited to the cell
    /// range, so large ones are stored with fewer fraction bits.
    struct Ramp {
        Ramp(float black, float range) FL_NO_EXCEPT {
            const float largest = fl::max(fl::abs(black), fl::abs(range));
            while (mShift < kFracBits &&
                   largest * unit(kFracBits - mShift) >= unit(30)) {
                ++mShift;
            }
            mBlack = toFixed(black, kFracBits - mShift, kOneQ30);
            mRange = fl::max(toFixed(range, kFracBits - mShift, kOneQ30),
                             static_cast<i32>(1));
            mRecip = (static_cast<u64>(1) << 48) / static_cast<u32>(mRange);
        }
        u32 operator()(Cell d) const FL_NO_EXCEPT {
            const i32 shifted = d >> mShift;
            if (shifted <= mBlack) {
                return 0;
            }
            const u32 above = static_cast<u32>(shifted - mBlack);
            if (above >= static_cast<u32>(mRange)) {
                return 65536u;
            }
            return static_cast<u32>((above * mRecip) >> 32);
        }
        static u8 mix(u8 base, u8 n, u32 v01) FL_NO_EXCEPT {
            return static_cast<u8>(base + ((n * v01) >> 16));
        }
        i32 mBlack = 0;
        i32 mRange = 1;
        u64 mRecip = 0;
        int mShift = 0;
    };

    static constexpr i32 kOneQ30 = static_cast<i32>(static_cast<u32>(1) << 30);

    /// 2^bits as a float.
    static float unit(int bits) FL_NO_EXCEPT {
        return static_cast<float>(static_cast<u32>(1) << bits);
    }
    static i32 negate(i32 v) FL_NO_EXCEPT {
        return static_cast<i32>(0u - static_cast<u32>(v));
    }

    /// Rounds v to a fixed-point value, saturating at +/-limit. NaN gives 0.
    static i32 toFixed(float v, int bits, i32 limit) FL_NO_EXCEPT {
        const float scaled = v * unit(bits);
        if (scaled >= static_cast<float>(limit)) {
            return limit;
        }
        if (scaled <= -static_cast<float>(limit)) {
            return negate(limit);
        }
        if (!(scaled == scaled)) {
            return 0;
        }
        return static_cast<i32>(scaled + (scaled < 0.0f ? -0.5f : 0.5f));
    }
    static i32 mulQ30(i32 a, i32 b) FL_NO_EXCEPT {
        return static_cast<i32>((static_cast<i64>(a) * b + (kOneQ30 / 2)) >> 30);
    }
    static i32 saturate(i64 v) FL_NO_EXCEPT {
        return v > kCellMax ? kCellMax
                            : (v < -kCellMax ? -kCellMax : static_cast<i32>(v));
    }
    static i32 lerp(i32 a, i32 b, i32 t) FL_NO_EXCEPT {
        return a + static_cast<i32>((static_cast<i64>(b - a) * t + 0x8000) >> 16);
    }
};

/// Default Vorticity policy: no confinement, no state and no code.
/// The alternative is VorticityConfinement in vorticity_confinement.h.
class NoVorticity {
  protected:
    template <typename Solver>
    void beforeAdvect(const Solver &, float) FL_NO_EXCEPT {}
    template <typename Solver> void afterAdvect(Solver &, float) FL_NO_EXCEPT {}
};

/// Stable-Fluids grid on a padded (W+2)x(H+2) layout with 8 cell fields.
template <typename Ops, typename Vorticity = NoVorticity>
class FluidSolver : public Vorticity {
    friend Vorticity;

  public:
    using Cell = typename Ops::Cell;

    bool resize(u16 w, u16 h) FL_NO_EXCEPT {
        release();
        if (w == 0 || h == 0 || w > Ops::kMaxDim || h > Ops::kMaxDim) {
            return false;
        }
        const size_t paddedW = static_cast<size_t>(w) + 2u;
        const size_t paddedH = static_cast<size_t>(h) + 2u;
        if (paddedH > static_cast<size_t>(-1) / paddedW) {
            return false;
        }
        const size_t cells = paddedW * paddedH;
        if (cells > static_cast<size_t>(-1) / sizeof(Cell)) {
            return false;
        }
        fl::vector<Cell> *const fields[] = {&mU, &mV,  &mU0, &mV0,
                                            &mD, &mD0, &mP,  &mDiv};
        for (fl::vector<Cell> *field : fields) {
            field->resize(cells, Cell(0));
            if (field->size() != cells) {
                release();
                return false;
            }
        }
        mW = w;
        mH = h;
        mStride = static_cast<u32>(paddedW);
        return true;
    }

    void clear() FL_NO_EXCEPT {
        fl::vector<Cell> *const fields[] = {&mU, &mV,  &mU0, &mV0,
                                            &mD, &mD0, &mP,  &mDiv};
        for (fl::vector<Cell> *field : fields) {
            for (size_t i = 0; i < field->size(); ++i) {
                (*field)[i] = Cell(0);
            }
        }
    }

    u16 width() const FL_NO_EXCEPT { return mW; }
    u16 height() const FL_NO_EXCEPT { return mH; }
    bool valid() const FL_NO_EXCEPT { return mW != 0; }

    /// Density of the interior cell at 0-based (x, y); no bounds check.
    Cell cell(u16 x, u16 y) const FL_NO_EXCEPT {
        return mD[ix(static_cast<u16>(x + 1u), static_cast<u16>(y + 1u))];
    }
    float density(u16 x, u16 y) const FL_NO_EXCEPT {
        return Ops::toFloat(cell(x, y));
    }
    /// Velocity of the interior cell at 0-based (x, y); no bounds check.
    float velocityX(u16 x, u16 y) const FL_NO_EXCEPT {
        return Ops::toFloat(
            mU[ix(static_cast<u16>(x + 1u), static_cast<u16>(y + 1u))]);
    }
    float velocityY(u16 x, u16 y) const FL_NO_EXCEPT {
        return Ops::toFloat(
            mV[ix(static_cast<u16>(x + 1u), static_cast<u16>(y + 1u))]);
    }

    void addForce(float dt, float x, float y, float fx, float fy,
                  float radius) FL_NO_EXCEPT {
        SplatBounds box;
        if (!valid() || !isFiniteFloat(dt) || dt <= 0.0f || !isFiniteFloat(fx) ||
            !isFiniteFloat(fy) || !box.compute(x, y, radius, mW, mH)) {
            return;
        }
        const Deposit<Cell> deposits[] = {{mU, fx}, {mV, fy}};
        Ops::splat(deposits, mDiv, mStride, box, x, y, dt);
    }

    void addDensity(float dt, float x, float y, float amount,
                    float radius) FL_NO_EXCEPT {
        SplatBounds box;
        if (!valid() || !isFiniteFloat(dt) || dt <= 0.0f ||
            !isFiniteFloat(amount) || !box.compute(x, y, radius, mW, mH)) {
            return;
        }
        const Deposit<Cell> deposits[] = {{mD, amount}};
        Ops::splat(deposits, mDiv, mStride, box, x, y, dt);
    }

    void step(float dt, float viscosity, float diffusion, float dissipation,
              u16 iterations) FL_NO_EXCEPT {
        if (!valid() || !isFiniteFloat(dt) || dt <= 0.0f) {
            return;
        }
        const u16 iter = iterations > 0 ? iterations : 1u;
        diffuse(1, mU0, mU, viscosity, dt, iter);
        diffuse(2, mV0, mV, viscosity, dt, iter);
        project(mU0, mV0, iter);
        Vorticity::beforeAdvect(*this, dt);
        advect(1, mU, mU0, mU0, mV0, dt);
        advect(2, mV, mV0, mU0, mV0, dt);
        Vorticity::afterAdvect(*this, dt);
        project(mU, mV, iter);

        diffuse(0, mD0, mD, diffusion, dt, iter);
        advect(0, mD, mD0, mU, mV, dt);
        mDecay.setFactor(
            fl::powf(fl::clamp(dissipation, 0.0f, 1.0f), dt * 60.0f));
        for (size_t i = 0; i < mD.size(); ++i) {
            mD[i] = mDecay(mD[i]);
        }
    }

  private:
    using Field = fl::vector<Cell>;

    size_t ix(u16 i, u16 j) const FL_NO_EXCEPT {
        return static_cast<size_t>(i) +
               static_cast<size_t>(mStride) * static_cast<size_t>(j);
    }

    void release() FL_NO_EXCEPT {
        Field *const fields[] = {&mU, &mV,  &mU0, &mV0,
                                 &mD, &mD0, &mP,  &mDiv};
        for (Field *field : fields) {
            field->clear();
        }
        mW = 0;
        mH = 0;
        mStride = 0;
    }

    template <typename Update>
    void linSolve(u8 b, Field &x, const Field &x0, const Update &update,
                  u16 iter) FL_NO_EXCEPT {
        for (u16 k = 0; k < iter; ++k) {
            for (u16 j = 1; j <= mH; ++j) {
                for (u16 i = 1; i <= mW; ++i) {
                    const size_t idx = ix(i, j);
                    x[idx] = update(x0[idx], x[idx - 1u] + x[idx + 1u] +
                                                 x[idx - mStride] +
                                                 x[idx + mStride]);
                }
            }
            setBnd(b, x);
        }
    }

    void diffuse(u8 b, Field &x, const Field &x0, float diff, float dt,
                 u16 iter) FL_NO_EXCEPT {
        const float a =
            dt * diff * static_cast<float>(mW) * static_cast<float>(mW);
        linSolve(b, x, x0, typename Ops::Diffusion(a), iter);
    }

    void project(Field &u, Field &v, u16 iter) FL_NO_EXCEPT {
        typename Ops::Pressure pressure(mW, iter);
        for (u16 j = 1; j <= mH; ++j) {
            for (u16 i = 1; i <= mW; ++i) {
                const size_t idx = ix(i, j);
                mDiv[idx] = pressure.divergence(u[idx + 1u], u[idx - 1u],
                                                v[idx + mStride],
                                                v[idx - mStride]);
                mP[idx] = Cell(0);
            }
        }
        setBnd(0, mDiv);
        setBnd(0, mP);
        pressure.scale(mDiv);
        linSolve(0, mP, mDiv, pressure, iter);
        for (u16 j = 1; j <= mH; ++j) {
            for (u16 i = 1; i <= mW; ++i) {
                const size_t idx = ix(i, j);
                u[idx] = pressure.subtractGradient(u[idx], mP[idx + 1u],
                                                   mP[idx - 1u]);
                v[idx] = pressure.subtractGradient(v[idx], mP[idx + mStride],
                                                   mP[idx - mStride]);
            }
        }
        setBnd(1, u);
        setBnd(2, v);
    }

    void advect(u8 b, Field &d, const Field &d0, const Field &u, const Field &v,
                float dt) FL_NO_EXCEPT {
        const typename Ops::Trace traceX(dt, mW);
        const typename Ops::Trace traceY(dt, mH);
        for (u16 j = 1; j <= mH; ++j) {
            for (u16 i = 1; i <= mW; ++i) {
                const size_t idx = ix(i, j);
                typename Ops::Fraction s1;
                typename Ops::Fraction t1;
                const u16 i0 = traceX(i, u[idx], s1);
                const u16 j0 = traceY(j, v[idx], t1);
                const size_t src = ix(i0, j0);
                d[idx] = Ops::bilinear(d0[src], d0[src + mStride], d0[src + 1u],
                                       d0[src + mStride + 1u], s1, t1);
            }
        }
        setBnd(b, d);
    }

    void setBnd(u8 b, Field &x) FL_NO_EXCEPT {
        const u16 right = static_cast<u16>(mW + 1u);
        const u16 bottom = static_cast<u16>(mH + 1u);
        for (u16 i = 1; i <= mW; ++i) {
            x[ix(i, 0)] = (b == 2) ? -x[ix(i, 1)] : x[ix(i, 1)];
            x[ix(i, bottom)] = (b == 2) ? -x[ix(i, mH)] : x[ix(i, mH)];
        }
        for (u16 j = 1; j <= mH; ++j) {
            x[ix(0, j)] = (b == 1) ? -x[ix(1, j)] : x[ix(1, j)];
            x[ix(right, j)] = (b == 1) ? -x[ix(mW, j)] : x[ix(mW, j)];
        }
        x[ix(0, 0)] = Ops::average(x[ix(1, 0)], x[ix(0, 1)]);
        x[ix(0, bottom)] = Ops::average(x[ix(1, bottom)], x[ix(0, mH)]);
        x[ix(right, 0)] = Ops::average(x[ix(mW, 0)], x[ix(right, 1)]);
        x[ix(right, bottom)] =
            Ops::average(x[ix(mW, bottom)], x[ix(right, mH)]);
    }

    u16 mW = 0;
    u16 mH = 0;
    u32 mStride = 0;
    Field mU;
    Field mV;
    Field mU0;
    Field mV0;
    Field mD;
    Field mD0;
    Field mP;
    Field mDiv;
    typename Ops::Decay mDecay;
};

} // namespace detail
} // namespace fl
