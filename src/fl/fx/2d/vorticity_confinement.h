/// @file    vorticity_confinement.h
/// @brief   Vorticity confinement for FluidSolver
///
/// Included by fluid_sim.h only when FL_FLUIDSIM_VORTICITY_CONFINEMENT is 1.
///
/// Each advection step smooths the velocity field and wears small vortices
/// away. Confinement (Fedkiw, Stam and Jensen, SIGGRAPH 2001) adds a force
/// that pushes along existing vortices to give some of that spin back.
///
/// On its own that force grows with the flow it feeds, so a large strength
/// would blow the simulation up. Here the hard limit is the kinetic
/// energy the same step's advection removed, whatever the strength. The force
/// is scaled to return at most nine tenths of it, which leaves room for
/// rounding. If the rounded velocities would still add more than advection
/// removed, the step gets no force.

#pragma once

// IWYU pragma: private, include "fl/fx/2d/fluid_sim.h"

#include "fl/fx/2d/fluid_solver.h"
#include "fl/math/fixed_point/isqrt.h"
#include "fl/math/math.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace detail {

/// Cell arithmetic for VorticityConfinement, one specialization per Ops.
template <typename Ops> struct VorticityMath;

template <> struct VorticityMath<FluidFloatOps> {
    using Cell = float;
    using Term = float;

    /// Sum of dot() terms, good to float rounding: a sum whose true value is
    /// that close to zero may get the wrong sign.
    class Energy {
      public:
        explicit Energy(const VorticityMath &) FL_NO_EXCEPT {}
        void add(float term) FL_NO_EXCEPT { mSum += term; }
        void subtract(float term) FL_NO_EXCEPT { mSum -= term; }
        /// True for NaN as well.
        bool negative() const FL_NO_EXCEPT { return !(mSum >= 0.0f); }
        float value() const FL_NO_EXCEPT { return mSum; }

      private:
        float mSum = 0.0f;
    };

    /// gain is strength * dt, 0..1.
    VorticityMath(size_t cells, float gain) FL_NO_EXCEPT : mGain(gain) {
        (void)cells;
    }
    static Cell curl(Cell vr, Cell vl, Cell ud, Cell uu) FL_NO_EXCEPT {
        return 0.5f * ((vr - vl) - (ud - uu));
    }
    static Cell magnitude(Cell w) FL_NO_EXCEPT { return fl::abs(w); }
    /// (fu, fv) = gain * w * (ny, -nx), n the unit vector along (gx, gy).
    void force(Cell w, Cell gx, Cell gy, Cell &fu, Cell &fv) const FL_NO_EXCEPT {
        // The small constant fades the force out where the gradient is noise.
        const float k = mGain * w / (fl::sqrtf(gx * gx + gy * gy) + 1e-4f);
        fu = gy * k;
        fv = -gx * k;
    }
    static float dot(Cell a, Cell b, Cell c, Cell d) FL_NO_EXCEPT {
        return a * b + c * d;
    }
    static Cell apply(Cell vel, Cell f, float share) FL_NO_EXCEPT {
        return vel + share * f;
    }
    using Share = float;
    static Share toShare(float share) FL_NO_EXCEPT { return share; }
    float mGain;
};

template <> struct VorticityMath<FluidFixedOps> {
    using Ops = FluidFixedOps;
    using Cell = i32;
    using Term = i64;

    /// Exact sum of dot() terms. Whole units of 2^mShift and the rest are kept
    /// apart, because the plain sum could overflow on a large, fast grid.
    class Energy {
      public:
        explicit Energy(const VorticityMath &math) FL_NO_EXCEPT
            : mShift(math.mShift) {}
        void add(i64 term) FL_NO_EXCEPT {
            mUnits += term >> mShift;
            mRest += static_cast<i64>(static_cast<u64>(term) & (unit() - 1u));
        }
        void subtract(i64 term) FL_NO_EXCEPT {
            add(static_cast<i64>(0u - static_cast<u64>(term)));
        }
        bool negative() const FL_NO_EXCEPT {
            return mUnits + (mRest >> mShift) < 0;
        }
        float value() const FL_NO_EXCEPT {
            return static_cast<float>(mUnits) *
                       static_cast<float>(unit()) +
                   static_cast<float>(mRest);
        }

      private:
        u64 unit() const FL_NO_EXCEPT { return static_cast<u64>(1) << mShift; }
        i64 mUnits = 0;
        i64 mRest = 0;
        int mShift;
    };

    VorticityMath(size_t cells, float gain) FL_NO_EXCEPT
        : mGain(Ops::toFixed(gain, 16, 65536)) {
        // One term is at most 2^59. Keep the sum of the units below 2^62.
        while ((cells >> (mShift + 3)) > 0u) {
            ++mShift;
        }
    }
    static Cell curl(Cell vr, Cell vl, Cell ud, Cell uu) FL_NO_EXCEPT {
        // Cells are below 2^29, so the sum is below 2^31.
        return ((vr - vl) - (ud - uu)) >> 1;
    }
    static Cell magnitude(Cell w) FL_NO_EXCEPT {
        return w < 0 ? Ops::negate(w) : w;
    }
    void force(Cell w, Cell gx, Cell gy, Cell &fu, Cell &fv) const FL_NO_EXCEPT {
        u32 peak = static_cast<u32>(fl::max(magnitude(gx), magnitude(gy)));
        if (peak == 0) {
            fu = 0;
            fv = 0;
            return;
        }
        // Scale the gradient to 15 bits so its length needs only a 32-bit
        // root and the quotients below only a 32-bit divide.
        u32 softening = 105; // 1e-4 in s12.20
        while (peak >= 0x8000u) {
            peak >>= 1;
            gx >>= 1;
            gy >>= 1;
            softening >>= 1;
        }
        while (peak < 0x4000u) {
            peak <<= 1;
            gx *= 2;
            gy *= 2;
            softening <<= 1;
        }
        const i32 length = static_cast<i32>(
            isqrt32(static_cast<u32>(gx * gx) + static_cast<u32>(gy * gy)) +
            softening);
        const i32 push = static_cast<i32>((static_cast<i64>(w) * mGain) >> 16);
        fu = scale(push, gy * 32768 / length);
        fv = Ops::negate(scale(push, gx * 32768 / length));
    }
    static i64 dot(Cell a, Cell b, Cell c, Cell d) FL_NO_EXCEPT {
        return static_cast<i64>(a) * b + static_cast<i64>(c) * d;
    }
    using Share = i32;
    static Share toShare(float share) FL_NO_EXCEPT {
        return Ops::toFixed(share, 30, Ops::kOneQ30);
    }
    static Cell apply(Cell vel, Cell f, Share share) FL_NO_EXCEPT {
        return Ops::saturate(static_cast<i64>(vel) + Ops::mulQ30(f, share));
    }

  private:
    static Cell scale(i32 push, i32 unitQ15) FL_NO_EXCEPT {
        return Ops::saturate((static_cast<i64>(push) * unitQ15 + 0x4000) >> 15);
    }
    i32 mGain;
    int mShift = 0;
};

/// FluidSolver policy that adds the confinement force between advection and
/// the final projection. Uses the solver's scratch fields, so it needs no
/// memory of its own.
template <typename Ops> class VorticityConfinement {
  public:
    /// Fraction of the energy lost to advection that the force is scaled to
    /// return at most. Rounding may add to it, up to the whole loss.
    static float energyReturn() FL_NO_EXCEPT { return 0.9f; }

    /// Per second; 0, a negative value or NaN turns the force off.
    void setStrength(float strength) FL_NO_EXCEPT {
        mStrength = strength > 0.0f ? fl::min(strength, 1.0e6f) : 0.0f;
    }
    float strength() const FL_NO_EXCEPT { return mStrength; }

    /// Largest share x in [0, 1] of the force f with
    /// |u + x f|^2 - |u|^2 = 2 x along + x^2 square <= budget.
    static float affordableShare(float budget, float along,
                                 float square) FL_NO_EXCEPT {
        if (!(budget > 0.0f) || !(square > 0.0f)) {
            return 0.0f;
        }
        // Divided by the budget first so that the squares cannot overflow.
        const float c = along / budget;
        const float a = square / budget;
        const float root = fl::sqrtf(c * c + a);
        const float share = c > 0.0f ? 1.0f / (c + root) : (root - c) / a;
        return share < 1.0f ? share : (share >= 1.0f ? 1.0f : 0.0f);
    }

  protected:
    template <typename Solver>
    void afterAdvect(Solver &s, float dt) FL_NO_EXCEPT {
        if (mStrength <= 0.0f) {
            return;
        }
        const Math math = makeMath(s, dt);
        for (u16 j = 1; j <= s.mH; ++j) {
            for (u16 i = 1; i <= s.mW; ++i) {
                const size_t idx = s.ix(i, j);
                s.mP[idx] = Math::curl(s.mV[idx + 1u], s.mV[idx - 1u],
                                       s.mU[idx + s.mStride],
                                       s.mU[idx - s.mStride]);
            }
        }
        s.setBnd(0, s.mP);

        // mU0 and mV0 hold the velocities from before advection. They are not
        // read again in this step, so the force replaces them.
        Energy removed(math);
        Energy along(math);
        Energy square(math);
        for (u16 j = 1; j <= s.mH; ++j) {
            for (u16 i = 1; i <= s.mW; ++i) {
                const size_t idx = s.ix(i, j);
                Cell fu;
                Cell fv;
                math.force(s.mP[idx],
                           Math::magnitude(s.mP[idx + 1u]) -
                               Math::magnitude(s.mP[idx - 1u]),
                           Math::magnitude(s.mP[idx + s.mStride]) -
                               Math::magnitude(s.mP[idx - s.mStride]),
                           fu, fv);
                const Cell u = s.mU[idx];
                const Cell v = s.mV[idx];
                removed.subtract(energyChange(s.mU0[idx], s.mV0[idx], u, v));
                along.add(Math::dot(u, fu, v, fv));
                square.add(Math::dot(fu, fu, fv, fv));
                s.mU0[idx] = fu;
                s.mV0[idx] = fv;
            }
        }

        const float share = affordableShare(
            energyReturn() * removed.value(), along.value(), square.value());
        if (share > 0.0f) {
            applyForce(s, Math::toShare(share), removed);
        }
        // These two are the first guess of the next step's diffusion, so the
        // force must not stay there. The current velocities are a good guess.
        for (size_t idx = 0; idx < s.mU.size(); ++idx) {
            s.mU0[idx] = s.mU[idx];
            s.mV0[idx] = s.mV[idx];
        }
    }

  private:
    using Math = VorticityMath<Ops>;
    using Cell = typename Ops::Cell;
    using Energy = typename Math::Energy;

    template <typename Solver>
    Math makeMath(const Solver &s, float dt) const FL_NO_EXCEPT {
        return Math(s.mU.size(), fl::min(mStrength * dt, 1.0f));
    }

    /// |to|^2 - |from|^2
    static typename Math::Term energyChange(Cell fromU, Cell fromV, Cell toU,
                                            Cell toV) FL_NO_EXCEPT {
        return Math::dot(toU - fromU, toU + fromU, toV - fromV, toV + fromV);
    }

    /// Adds the given share of the force in mU0 and mV0 to the velocities,
    /// unless the rounded result gains more energy than advection removed.
    template <typename Solver>
    static void applyForce(Solver &s, typename Math::Share share,
                           Energy removed) FL_NO_EXCEPT {
        for (u16 j = 1; j <= s.mH; ++j) {
            for (u16 i = 1; i <= s.mW; ++i) {
                const size_t idx = s.ix(i, j);
                const Cell u = s.mU[idx];
                const Cell v = s.mV[idx];
                s.mU0[idx] = Math::apply(u, s.mU0[idx], share);
                s.mV0[idx] = Math::apply(v, s.mV0[idx], share);
                removed.subtract(energyChange(u, v, s.mU0[idx], s.mV0[idx]));
            }
        }
        if (removed.negative()) {
            return;
        }
        for (u16 j = 1; j <= s.mH; ++j) {
            for (u16 i = 1; i <= s.mW; ++i) {
                const size_t idx = s.ix(i, j);
                s.mU[idx] = s.mU0[idx];
                s.mV[idx] = s.mV0[idx];
            }
        }
        s.setBnd(1, s.mU);
        s.setBnd(2, s.mV);
    }

    float mStrength = 5.0f;
};

} // namespace detail
} // namespace fl
