/// @file fluid_sim.cpp
/// @brief Unit tests for fl::FluidSim Fx2d solver (#5418)

#include "test.h"
#include "fl/fx/2d/fluid_sim.h"
#include "fl/math/math.h"
#include "fl/math/xymap.h"
#include "fl/stl/vector.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

FL_TEST_CASE("FluidSim - zero dye renders black in every color mode") {
    XYMap xyMap(8, 8, false);
    FluidSimConfig cfg;
    cfg.autoInject = false;
    cfg.dyeEnergy = 0.0f;

    fl::vector<CRGB> leds(64);
    for (FluidColorMode mode :
         {FluidColorMode::Heat, FluidColorMode::Ink, FluidColorMode::Aurora}) {
        for (size_t i = 0; i < leds.size(); ++i) {
            leds[i] = CRGB(123, 45, 67);
        }
        cfg.colorMode = mode;
        FluidSim sim(xyMap, cfg);
        FL_REQUIRE(sim.valid());
        sim.draw(Fx::DrawContext(16, fl::span<CRGB>(leds)));
        for (size_t i = 0; i < leds.size(); ++i) {
            FL_CHECK_EQ(leds[i].r, 0);
            FL_CHECK_EQ(leds[i].g, 0);
            FL_CHECK_EQ(leds[i].b, 0);
        }
    }
}

FL_TEST_CASE("FluidSim - manual splat advects and dissipates monotonically") {
    XYMap xyMap(16, 16, false);
    FluidSimConfig cfg;
    cfg.autoInject = false;
    cfg.dissipation = 0.95f;
    cfg.iterations = 8;

    FluidSim sim(xyMap, cfg);
    FL_REQUIRE(sim.valid());

    // Inject dye + rightward force at center
    sim.addDensity(0.05f, 8.0f, 8.0f, 10.0f, 2.0f);
    sim.addForce(0.05f, 8.0f, 8.0f, 40.0f, 0.0f, 2.0f);

    const float initialPeak = sim.peakDensity();
    FL_CHECK_GT(initialPeak, 0.1f);

    sim.step(0.05f);
    const float afterStep1 = sim.peakDensity();
    FL_CHECK_GT(afterStep1, 0.0f);
    FL_CHECK_LT(afterStep1, initialPeak);

    // Advection under rightward velocity shifts mass right of center (x=8..11)
    // relative to the symmetric left side (x=3..6).
    for (int i = 0; i < 4; ++i) {
        sim.step(0.05f);
    }
    float leftMass = 0.0f;
    float rightMass = 0.0f;
    for (u16 y = 5; y <= 9; ++y) {
        for (u16 x = 2; x <= 5; ++x) {
            leftMass += sim.density(x, y);
        }
        for (u16 x = 9; x <= 12; ++x) {
            rightMass += sim.density(x, y);
        }
    }
    FL_CHECK_GT(rightMass, leftMass);

    for (int i = 0; i < 40; ++i) {
        sim.step(0.05f);
    }
    const float afterDecay = sim.peakDensity();
    FL_CHECK_LT(afterDecay, afterStep1);
    FL_CHECK_GE(afterDecay, 0.0f);
    FL_CHECK_EQ(afterDecay, afterDecay);  // finite, non-NaN
}

FL_TEST_CASE("FluidSim - autonomous draw stays finite and bounded across 100 frames") {
    XYMap xyMap(16, 16, true);
    FluidSim sim(xyMap);
    FL_REQUIRE(sim.valid());
    FL_CHECK_EQ(sim.fxName(), fl::string("FluidSim"));

    fl::vector<CRGB> leds(xyMap.getTotal());
    u32 nowMs = 0;
    for (int frame = 0; frame < 100; ++frame) {
        nowMs += 33;
        sim.draw(Fx::DrawContext(nowMs, fl::span<CRGB>(leds)));
        for (u16 y = 0; y < 16; ++y) {
            for (u16 x = 0; x < 16; ++x) {
                const float d = sim.density(x, y);
                FL_REQUIRE(d == d);
                FL_REQUIRE_GE(d, 0.0f);
                FL_REQUIRE_LT(d, 20.0f);
            }
        }
    }

    const float peak = sim.peakDensity();
    FL_CHECK_EQ(peak, peak);  // finite, non-NaN
    FL_CHECK_GT(peak, 0.01f);
    FL_CHECK_LT(peak, 10.0f);

    bool anyLit = false;
    for (size_t i = 0; i < leds.size(); ++i) {
        if (leds[i].r > 0 || leds[i].g > 0 || leds[i].b > 0) {
            anyLit = true;
            break;
        }
    }
    FL_CHECK(anyLit);

    sim.clear();
    FL_CHECK_EQ(sim.peakDensity(), 0.0f);
}

FL_TEST_CASE("FluidSim - empty grid, degenerate splats, and setXYMap resize are safe") {
    XYMap empty(0, 0, false);
    FluidSim sim(empty);
    FL_CHECK_FALSE(sim.valid());
    sim.step(0.016f);
    FL_CHECK_EQ(sim.peakDensity(), 0.0f);

    // Resize via setXYMap and verify solver syncs dimensions cleanly
    XYMap small(4, 6, false);
    sim.setXYMap(small);
    fl::vector<CRGB> leds(24);
    sim.draw(Fx::DrawContext(16, fl::span<CRGB>(leds)));
    FL_REQUIRE(sim.valid());

    // Extreme radii must not produce NaN or integer-conversion UB
    sim.addForce(0.016f, 2.0f, 3.0f, 5.0f, 5.0f, 1e-30f);
    sim.addDensity(0.016f, 2.0f, 3.0f, 5.0f, 1e-30f);
    sim.addForce(0.016f, 2.0f, 3.0f, 5.0f, 5.0f, 1e9f);
    sim.addDensity(0.016f, 2.0f, 3.0f, 1.0f, 1e9f);
    sim.step(0.016f);
    const float peak = sim.peakDensity();
    FL_CHECK_EQ(peak, peak);
    FL_CHECK_GE(peak, 0.0f);
}

namespace {

// The three moving jets of FluidSim::draw(), reduced to fixed positions.
template <typename Ops>
void stepJets(detail::FluidSolver<Ops> &solver, int frame, float force,
              float dye, float dissipation, u16 iterations) {
    const float dt = 0.016f;
    for (int k = 0; k < 3; ++k) {
        const float angle = 0.02f * static_cast<float>(frame) +
                            2.094f * static_cast<float>(k);
        const float x = solver.width() * (0.5f + 0.3f * fl::sinf(angle));
        const float y = solver.height() * (0.5f + 0.3f * fl::cosf(angle));
        solver.addForce(dt, x, y, force * fl::cosf(angle * 1.7f),
                        force * fl::sinf(angle * 1.7f), 2.5f);
        solver.addDensity(dt, x, y, dye, 2.5f);
    }
    solver.step(dt, 0.0001f, 0.0001f, dissipation, iterations);
}

} // namespace

FL_TEST_CASE("FluidSim - fixed-point cells track float cells") {
    // #5418: the tier used on RISC-V parts without an FPU. One display step
    // is densityRange / 255 = 0.0012.
    const u16 sizes[][2] = {{16, 16}, {48, 32}, {64, 64}};
    for (const auto &size : sizes) {
        detail::FluidSolver<detail::FluidFloatOps> reference;
        detail::FluidSolver<detail::FluidFixedOps> fixed;
        FL_REQUIRE(reference.resize(size[0], size[1]));
        FL_REQUIRE(fixed.resize(size[0], size[1]));
        float worst = 0.0f;
        float peak = 0.0f;
        for (int frame = 0; frame < 150; ++frame) {
            stepJets(reference, frame, 12.0f, 0.9f, 0.995f, 12);
            stepJets(fixed, frame, 12.0f, 0.9f, 0.995f, 12);
            for (u16 y = 0; y < size[1]; ++y) {
                for (u16 x = 0; x < size[0]; ++x) {
                    const float want = reference.density(x, y);
                    peak = fl::max(peak, want);
                    worst = fl::max(worst,
                                    fl::abs(fixed.density(x, y) - want));
                }
            }
        }
        FL_CHECK_GT(peak, 0.1f);
        FL_CHECK_LT(worst, 0.0012f);
    }
}

FL_TEST_CASE("FluidSim - fixed-point cells saturate instead of wrapping") {
    detail::FluidSolver<detail::FluidFixedOps> solver;
    FL_REQUIRE(solver.resize(24, 16));
    for (int frame = 0; frame < 60; ++frame) {
        stepJets(solver, frame, 1e9f, 1e9f, 1.0f, 40);
    }
    float peak = 0.0f;
    for (u16 y = 0; y < 16; ++y) {
        for (u16 x = 0; x < 24; ++x) {
            const float d = solver.density(x, y);
            FL_REQUIRE_GE(d, 0.0f);
            FL_REQUIRE_LE(d, 512.0f);
            peak = fl::max(peak, d);
        }
    }
    FL_CHECK_GT(peak, 100.0f);
}

FL_TEST_CASE("FluidSim - fixed-point dye fades out under slow dissipation") {
    detail::FluidSolver<detail::FluidFixedOps> solver;
    FL_REQUIRE(solver.resize(8, 8));
    solver.addDensity(1.0f, 4.0f, 4.0f, 0.5f, 2.0f);
    for (int frame = 0; frame < 20000; ++frame) {
        solver.step(0.016f, 0.0f, 0.0f, 0.9995f, 1);
    }
    for (u16 y = 0; y < 8; ++y) {
        for (u16 x = 0; x < 8; ++x) {
            FL_CHECK_LT(solver.density(x, y), 0.002f); // blackLevel is 0.020
        }
    }
}

FL_TEST_CASE("FluidSim - fixed-point decay never stalls on visible dye") {
    // The center cell loses a third of an LSB per step here, so rounding to
    // nearest would hold it at 0.03 forever.
    detail::FluidSolver<detail::FluidFixedOps> solver;
    FL_REQUIRE(solver.resize(8, 8));
    solver.addDensity(1.0f, 4.0f, 4.0f, 0.03f, 1.0f);
    for (int step = 0; step < 10000; ++step) {
        solver.step(1.0f / 60.0f, 0.0f, 0.0f, 0.99999f, 1);
    }
    // 0.03 * 0.99999^10000
    FL_CHECK_LT(fl::abs(solver.density(3, 3) - 0.02715f), 0.0002f);
}

FL_TEST_CASE("FluidSim - fixed-point splat saturates the cell, not the amount") {
    detail::FluidSolver<detail::FluidFloatOps> reference;
    detail::FluidSolver<detail::FluidFixedOps> fixed;
    FL_REQUIRE(reference.resize(9, 9));
    FL_REQUIRE(fixed.resize(9, 9));
    reference.addDensity(1.0f, 5.0f, 5.0f, 4096.0f, 1.0f);
    fixed.addDensity(1.0f, 5.0f, 5.0f, 4096.0f, 1.0f);
    for (u16 x = 0; x < 9; ++x) {
        const float want = fl::min(reference.density(x, 4), 512.0f);
        FL_CHECK_LT(fl::abs(fixed.density(x, 4) - want), 0.01f);
    }
}

FL_TEST_CASE("FluidSim - fixed-point ramp accepts settings beyond the cell range") {
    const i32 density256 = static_cast<i32>(256) << 20;
    const detail::FluidFixedOps::Ramp wide(0.0f, 1024.0f);
    FL_CHECK_EQ(wide(density256), 16384u); // a quarter of 65536
    const detail::FluidFixedOps::Ramp lifted(-1024.0f, 2048.0f);
    FL_CHECK_EQ(lifted(0), 32768u);
}

FL_TEST_CASE("FluidSim - step ignores a non-finite duration") {
    XYMap xyMap(8, 8, false);
    FluidSim sim(xyMap);
    sim.addDensity(1.0f, 4.0f, 4.0f, 0.5f, 2.0f);
    const float before = sim.density(3, 3);
    const float inf = 1e30f * 1e30f;
    sim.step(inf);
    sim.step(inf - inf);
    FL_CHECK_EQ(sim.density(3, 3), before);
}

} // FL_TEST_FILE
