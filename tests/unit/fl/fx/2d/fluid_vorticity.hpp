/// @file fluid_vorticity.hpp
/// @brief Vorticity confinement for FluidSim (#5418)
///
/// The library under test is built with FL_FLUIDSIM_VORTICITY_CONFINEMENT off.
/// These tests instantiate the solver that the flag selects, so the enabled
/// path is covered by the normal test build.

#include "fl/fx/2d/fluid_vorticity.h"
#include "test.h"
#include "fl/math/math.h"
#include "fl/stl/limits.h"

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

} // namespace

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

FL_TEST_CASE("FluidSim vorticity - small vortex keeps its spin longer") {
    checkKeepsSpin<FluidFloatOps>();
    checkKeepsSpin<FluidFixedOps>();
}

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

FL_TEST_CASE("FluidSim vorticity - strength 0 matches the plain solver") {
    checkStrengthZero<FluidFloatOps>();
    checkStrengthZero<FluidFixedOps>();
}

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

FL_TEST_CASE("FluidSim vorticity - energy stays bounded at any strength") {
    checkEnergyBounded<FluidFloatOps>();
    checkEnergyBounded<FluidFixedOps>();
}

} // FL_TEST_FILE
