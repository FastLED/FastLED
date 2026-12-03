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

} // FL_TEST_FILE
