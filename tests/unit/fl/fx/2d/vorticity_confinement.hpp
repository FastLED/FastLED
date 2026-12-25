/// @file vorticity_confinement.hpp
/// @brief Vorticity confinement for FluidSim (#5418)
///
/// The library under test is built with FL_FLUIDSIM_VORTICITY_CONFINEMENT off.
/// These tests instantiate the solver that the flag selects, so the enabled
/// path is covered by the normal test build.

#include "FastLED.h"
#include "fl/fx/2d/vorticity_confinement.h"
#include "test.h"
#include "fl/math/math.h"
#include "fl/stl/limits.h"
#include "fl/stl/vector.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;
using fl::detail::FluidFixedOps;
using fl::detail::FluidFloatOps;
using fl::detail::FluidSolver;
using fl::detail::VorticityConfinement;

namespace {

const float kDt = 0.016f;

template <typename Ops>
using Confined = FluidSolver<Ops, VorticityConfinement<Ops>>;

template <typename Solver> void step(Solver &solver, u16 iterations = 12) {
    solver.step(kDt, 0.0001f, 0.0001f, 0.995f, iterations);
}

/// Four pushes around (cx, cy) that start one small vortex.
template <typename Solver>
void addVortex(Solver &solver, float cx, float cy, float force) {
    solver.addForce(1.0f, cx + 2.0f, cy, 0.0f, force, 1.5f);
    solver.addForce(1.0f, cx - 2.0f, cy, 0.0f, -force, 1.5f);
    solver.addForce(1.0f, cx, cy + 2.0f, -force, 0.0f, 1.5f);
    solver.addForce(1.0f, cx, cy - 2.0f, force, 0.0f, 1.5f);
}

/// Sum of |curl| over the interior.
template <typename Solver> float spin(const Solver &s) {
    float total = 0.0f;
    for (u16 y = 1; y + 1 < s.height(); ++y) {
        for (u16 x = 1; x + 1 < s.width(); ++x) {
            const u16 l = x - 1, r = x + 1, u = y - 1, d = y + 1;
            total += fl::abs(s.velocityY(r, y) - s.velocityY(l, y) -
                             s.velocityX(x, d) + s.velocityX(x, u));
        }
    }
    return total;
}

template <typename Solver> float energy(const Solver &s) {
    float total = 0.0f;
    for (u16 y = 0; y < s.height(); ++y) {
        for (u16 x = 0; x < s.width(); ++x) {
            const float u = s.velocityX(x, y);
            const float v = s.velocityY(x, y);
            total += u * u + v * v;
        }
    }
    return total;
}

template <typename Solver>
void stepJets(Solver &solver, int frame, float force, u16 iterations = 12) {
    for (int k = 0; k < 3; ++k) {
        const float angle = 0.02f * static_cast<float>(frame) +
                            2.094f * static_cast<float>(k);
        const float x = solver.width() * (0.5f + 0.3f * fl::sinf(angle));
        const float y = solver.height() * (0.5f + 0.3f * fl::cosf(angle));
        solver.addForce(kDt, x, y, force * fl::cosf(angle * 1.7f),
                        force * fl::sinf(angle * 1.7f), 2.5f);
        solver.addDensity(kDt, x, y, 0.9f, 2.5f);
    }
    step(solver, iterations);
}

template <typename Ops> void checkKeepsSpin() {
    FluidSolver<Ops> off;
    Confined<Ops> on; // default strength
    FL_REQUIRE(off.resize(32, 32));
    FL_REQUIRE(on.resize(32, 32));
    addVortex(off, 16.0f, 16.0f, 1.0f);
    addVortex(on, 16.0f, 16.0f, 1.0f);
    const float start = energy(on);
    for (int i = 0; i < 80; ++i) {
        step(off);
        step(on);
    }
    FL_CHECK_GT(spin(on), 1.4f * spin(off));
    FL_CHECK_LT(energy(on), start);
}

} // namespace

FL_TEST_CASE("FluidSim vorticity - small vortex keeps its spin longer") {
    checkKeepsSpin<FluidFloatOps>();
    checkKeepsSpin<FluidFixedOps>();
}

namespace {

template <typename Ops> void checkStrengthZero() {
    FluidSolver<Ops> off;
    Confined<Ops> on;
    FL_REQUIRE(off.resize(24, 16));
    FL_REQUIRE(on.resize(24, 16));
    on.setStrength(0.0f);
    int different = 0;
    for (int i = 0; i < 100; ++i) {
        stepJets(off, i, 12.0f);
        stepJets(on, i, 12.0f);
        for (u16 y = 0; y < 16; ++y) {
            for (u16 x = 0; x < 24; ++x) {
                different += off.cell(x, y) != on.cell(x, y) ||
                             off.velocityX(x, y) != on.velocityX(x, y) ||
                             off.velocityY(x, y) != on.velocityY(x, y);
            }
        }
    }
    FL_CHECK_EQ(different, 0);
}

} // namespace

FL_TEST_CASE("FluidSim vorticity - strength 0 matches the plain solver") {
    checkStrengthZero<FluidFloatOps>();
    checkStrengthZero<FluidFixedOps>();
}

namespace {

template <typename Ops> void checkBadStrengths() {
    Confined<Ops> solver;
    FL_CHECK_GT(solver.strength(), 0.0f);
    solver.setStrength(-3.0f);
    FL_CHECK_EQ(solver.strength(), 0.0f);
    solver.setStrength(fl::numeric_limits<float>::quiet_NaN());
    FL_CHECK_EQ(solver.strength(), 0.0f);
    solver.setStrength(fl::numeric_limits<float>::infinity());
    FL_CHECK_LE(solver.strength(), 1.0e6f);
}

} // namespace

FL_TEST_CASE("FluidSim vorticity - bad strengths turn it off") {
    checkBadStrengths<FluidFloatOps>();
    checkBadStrengths<FluidFixedOps>();
}

FL_TEST_CASE("FluidSim vorticity - fixed cells track float cells") {
    Confined<FluidFloatOps> reference;
    Confined<FluidFixedOps> fixed;
    FL_REQUIRE(reference.resize(48, 32));
    FL_REQUIRE(fixed.resize(48, 32));
    float worst = 0.0f;
    for (int i = 0; i < 150; ++i) {
        stepJets(reference, i, 12.0f);
        stepJets(fixed, i, 12.0f);
        for (u16 y = 0; y < 32; ++y) {
            for (u16 x = 0; x < 48; ++x) {
                worst = fl::max(worst, fl::abs(reference.density(x, y) -
                                               fixed.density(x, y)));
            }
        }
    }
    FL_CHECK_LT(worst, 1.0f / 255.0f);
}

namespace {

template <typename Ops> void checkEnergyBounded() {
    // 12 is the default force; the other is far outside the useful range.
    const float forces[] = {12.0f, 1.0e6f};
    for (float force : forces) {
        FluidSolver<Ops> off;
        Confined<Ops> on;
        FL_REQUIRE(off.resize(16, 12));
        FL_REQUIRE(on.resize(16, 12));
        on.setStrength(1.0e6f);
        float peakOff = 0.0f;
        float early = 0.0f;
        float late = 0.0f;
        for (int i = 0; i < 1500; ++i) {
            stepJets(off, i, force, 4);
            stepJets(on, i, force, 4);
            if (i % 10 != 0) {
                continue;
            }
            peakOff = fl::max(peakOff, energy(off));
            const float now = energy(on);
            FL_REQUIRE(now == now);
            float &peak = i < 750 ? early : late;
            peak = fl::max(peak, now);
        }
        // The pushes put more energy into a faster flow, so the level is
        // higher than without confinement (1.5 times here), but it is level.
        FL_CHECK_LT(early, 4.0f * peakOff);
        FL_CHECK_LT(late, 1.5f * early);

        // Without new pushes it must run down, not feed itself.
        for (int i = 0; i < 300; ++i) {
            step(on);
        }
        FL_CHECK_LT(energy(on), 0.5f * late);
    }
}

} // namespace

FL_TEST_CASE("FluidSim vorticity - energy stays bounded at any strength") {
    checkEnergyBounded<FluidFloatOps>();
    checkEnergyBounded<FluidFixedOps>();
}

namespace {

/// In a step too short to move anything, advection removes no energy, so the
/// force is refused. No trace of it may reach the next step.
template <typename Ops> void checkRefusedForceLeavesNoTrace() {
    FluidSolver<Ops> plain;
    Confined<Ops> confined;
    FL_REQUIRE(plain.resize(16, 16));
    FL_REQUIRE(confined.resize(16, 16));
    addVortex(plain, 8.0f, 8.0f, 1.0f);
    addVortex(confined, 8.0f, 8.0f, 1.0f);
    confined.setStrength(1.0e6f);
    plain.step(1.0e-6f, 0.0f, 0.0f, 1.0f, 12);
    confined.step(1.0e-6f, 0.0f, 0.0f, 1.0f, 12);
    // High viscosity and one iteration: the result depends on what the
    // scratch fields held before.
    confined.setStrength(0.0f);
    plain.step(kDt, 1.0f, 0.0f, 1.0f, 1);
    confined.step(kDt, 1.0f, 0.0f, 1.0f, 1);
    float worst = 0.0f;
    float fastest = 0.0f;
    for (u16 y = 0; y < 16; ++y) {
        for (u16 x = 0; x < 16; ++x) {
            fastest = fl::max(fastest, fl::abs(plain.velocityX(x, y)));
            worst = fl::max(worst, fl::abs(plain.velocityX(x, y) -
                                           confined.velocityX(x, y)));
        }
    }
    FL_CHECK_GT(fastest, 0.01f);
    FL_CHECK_LT(worst, 0.001f * fastest);
}

} // namespace

FL_TEST_CASE("FluidSim vorticity - a refused force leaves no trace") {
    checkRefusedForceLeavesNoTrace<FluidFloatOps>();
    checkRefusedForceLeavesNoTrace<FluidFixedOps>();
}

namespace {

/// The fields a solver hands to its policy, open to the test.
template <typename Ops> struct Fields {
    using Cell = typename Ops::Cell;
    Fields(u16 w, u16 h) : mW(w), mH(h), mStride(w + 2u) {
        fl::vector<Cell> *const all[] = {&mU, &mV, &mU0, &mV0, &mP};
        for (fl::vector<Cell> *field : all) {
            field->resize(mStride * (h + 2u), Cell(0));
        }
    }
    size_t ix(u16 i, u16 j) const { return i + size_t(mStride) * j; }
    void setBnd(u8, fl::vector<Cell> &) {}
    fl::vector<Cell> mU, mV, mU0, mV0, mP;
    u16 mW, mH;
    u32 mStride;
};

template <typename Ops> struct OpenPolicy : VorticityConfinement<Ops> {
    using VorticityConfinement<Ops>::afterAdvect;
};

i64 exactEnergy(const Fields<FluidFixedOps> &s) {
    i64 total = 0;
    for (size_t idx = 0; idx < s.mU.size(); ++idx) {
        total += static_cast<i64>(s.mU[idx]) * s.mU[idx] +
                 static_cast<i64>(s.mV[idx]) * s.mV[idx];
    }
    return total;
}

} // namespace

FL_TEST_CASE("FluidSim vorticity - rounding never adds energy") {
    u32 seed = 1;
    const auto noise = [&seed](i32 limit) {
        seed = seed * 1664525u + 1013904223u;
        return static_cast<i32>((seed >> 8) % (2u * limit + 1u)) - limit;
    };
    int applied = 0;
    const i32 speeds[] = {3, 100, 5000, 1000000};
    for (i32 speed : speeds) {
        for (int round = 0; round < 200; ++round) {
            // Advection changed every cell by at most one unit.
            Fields<FluidFixedOps> fields(16, 12);
            i64 before = 0;
            for (u16 j = 1; j <= fields.mH; ++j) {
                for (u16 i = 1; i <= fields.mW; ++i) {
                    const size_t idx = fields.ix(i, j);
                    fields.mU[idx] = noise(speed);
                    fields.mV[idx] = noise(speed);
                    const i32 u0 = fields.mU[idx] + noise(1);
                    const i32 v0 = fields.mV[idx] + noise(1);
                    fields.mU0[idx] = u0;
                    fields.mV0[idx] = v0;
                    before += static_cast<i64>(u0) * u0 +
                              static_cast<i64>(v0) * v0;
                }
            }
            const i64 after = exactEnergy(fields);
            OpenPolicy<FluidFixedOps> policy;
            policy.setStrength(1.0e6f);
            policy.afterAdvect(fields, kDt);
            const i64 end = exactEnergy(fields);
            FL_REQUIRE_LE(end, fl::max(before, after));
            applied += end != after ? 1 : 0;
        }
    }
    // The check above means nothing if the force is always refused.
    FL_CHECK_GT(applied, 100);
}

FL_TEST_CASE("FluidSim vorticity - the share never exceeds the energy budget") {
    using Confinement = VorticityConfinement<FluidFloatOps>;
    const float budget = 1.0e-3f;
    for (float ratio = 1.0e-6f; ratio < 1.0e12f; ratio *= 7.0f) {
        const float square = budget * ratio;
        // |along| is at most |u| |f|: from against the flow to with it.
        const float slopes[] = {-10.0f, -1.0f, -0.01f, 0.0f, 0.01f, 1.0f};
        for (float slope : slopes) {
            const float along = slope * budget * fl::sqrtf(ratio);
            const float x =
                Confinement::affordableShare(budget, along, square);
            FL_REQUIRE_GT(x, 0.0f);
            FL_REQUIRE_LE(x, 1.0f);
            const float added = 2.0f * x * along + x * x * square;
            FL_CHECK_LT(added, 1.001f * budget);
            // Below full strength it uses the whole budget.
            if (x < 1.0f) {
                FL_CHECK_GT(added, 0.999f * budget);
            }
        }
    }
}

FL_TEST_CASE("FluidSim vorticity - force does not depend on gradient length") {
    const fl::detail::VorticityMath<FluidFloatOps> math(100, 0.5f);
    for (float length = 1.0e-3f; length < 1.0e4f; length *= 3.0f) {
        float fu = 0.0f;
        float fv = 0.0f;
        math.force(2.0f, 0.6f * length, 0.8f * length, fu, fv);
        // gain * w = 1, except for the softening near length 0.
        const float expected = length / (length + 1.0e-4f);
        FL_CHECK_LT(fl::abs(fu - 0.8f * expected), 1.0e-5f);
        FL_CHECK_LT(fl::abs(fv + 0.6f * expected), 1.0e-5f);
    }
}

} // FL_TEST_FILE
