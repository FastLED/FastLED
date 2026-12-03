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

    fl::vector<CRGB> leds(64, CRGB(123, 45, 67));
    for (FluidColorMode mode :
         {FluidColorMode::Heat, FluidColorMode::Ink, FluidColorMode::Aurora}) {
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
    sim.addForce(0.05f, 8.0f, 8.0f, 20.0f, 0.0f, 2.0f);

    const float initialPeak = sim.peakDensity();
    FL_CHECK_GT(initialPeak, 0.1f);

    sim.step(0.05f);
    const float afterStep1 = sim.peakDensity();
    FL_CHECK_GT(afterStep1, 0.0f);
    FL_CHECK_LT(afterStep1, initialPeak);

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

FL_TEST_CASE("FluidSim - empty grid is safely ignored") {
    XYMap empty(0, 0, false);
    FluidSim sim(empty);
    FL_CHECK_FALSE(sim.valid());
    sim.step(0.016f);
    FL_CHECK_EQ(sim.peakDensity(), 0.0f);
}

} // FL_TEST_FILE
