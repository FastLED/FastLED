
// g++ --std=c++11 test.cpp



#include "fl/fx/fx.h"
#include "fl/fx/fx_engine.h"
#include "fl/fx/fx2d.h"
#include "fl/stl/vector.h"
#include "FastLED.h"
#include "fl/stl/stdint.h"
#include "fl/stl/new.h"
#include "crgb.h"
#include "test.h"
#include "fl/fx/detail/transition.h"
#include "fl/gfx/crgb.h"
#include "fl/stl/move.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/stdio.h"
#include "fl/stl/string.h"
#include "fl/stl/utility.h"
#include "fl/math/xymap.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

FASTLED_SHARED_PTR(MockFx);

class MockFx : public fl::Fx {
public:
    MockFx(uint16_t numLeds, CRGB color) : fl::Fx(numLeds), mColor(color) {}

    void draw(fl::Fx::DrawContext ctx) override {
        mLastDrawTime = ctx.now;
        for (uint16_t i = 0; i < mNumLeds; ++i) {
            ctx.leds[i] = mColor;
        }
    }

    fl::string fxName() const override { return "MockFx"; }

private:
    CRGB mColor;
    uint32_t mLastDrawTime = 0;
};

FL_TEST_CASE("test_fx_engine") {
    constexpr uint16_t NUM_LEDS = 10;
    fl::FxEngine driver(NUM_LEDS, false);
    CRGB leds[NUM_LEDS];

    MockFxPtr redFx = fl::make_shared<MockFx>(NUM_LEDS, CRGB::Red);
    MockFxPtr blueFx = fl::make_shared<MockFx>(NUM_LEDS, CRGB::Blue);

    int id0 = driver.addFx(redFx);
    int id1 = driver.addFx(blueFx);

    FL_REQUIRE_EQ(0, id0);
    FL_REQUIRE_EQ(1, id1);

    FL_SUBCASE("Initial state") {
        int currId = driver.getCurrentFxId();
        FL_CHECK(currId == id0);
        const bool ok = driver.draw(0, leds);
        FL_CHECK(ok);
        for (uint16_t i = 0; i < NUM_LEDS; ++i) {
            // FL_CHECK(leds[i] == CRGB::Red);
            bool is_red = leds[i] == CRGB::Red;
            if (!is_red) {
                fl::string err = leds[i].toString();
                printf("leds[%d] is not red, was instead: %s\n", i, err.c_str());
                FL_CHECK(is_red);
            }
        }
    }


    FL_SUBCASE("Transition") {
        bool ok = driver.nextFx(1000);
        if (!ok) {
            auto& effects = driver._getEffects();
            for (auto it = effects.begin(); it != effects.end(); ++it) {
                auto& fx = it->second;
                printf("fx: %s\n", fx->fxName().c_str());
            }
            FL_FAIL("Failed to transition to next effect");
        }
        FL_REQUIRE(ok);
        
        // Start of transition
        ok = driver.draw(0, leds);
        FL_REQUIRE(ok);
        for (uint16_t i = 0; i < NUM_LEDS; ++i) {
            FL_REQUIRE(leds[i] == CRGB::Red);
        }

        // Middle of transition
        FL_REQUIRE(driver.draw(500, leds));
        for (uint16_t i = 0; i < NUM_LEDS; ++i) {
            FL_REQUIRE(leds[i].r == 128);
            FL_REQUIRE(leds[i].g == 0);
            FL_REQUIRE(leds[i].b == 127);
        }

        // End of transition
        FL_REQUIRE(driver.draw(1000, leds));
        for (uint16_t i = 0; i < NUM_LEDS; ++i) {
            FL_CHECK(leds[i] == CRGB::Blue);
        }
    }

    FL_SUBCASE("Transition with 0 time duration") {
        driver.nextFx(0);
        driver.draw(0, leds);
        for (uint16_t i = 0; i < NUM_LEDS; ++i) {
            FL_CHECK(leds[i] == CRGB::Blue);
        }
    }

}



FL_TEST_CASE("Transition handles rollover and large durations") {
    fl::Transition transition;
    transition.start(0xffffff00u, 512);
    FL_CHECK_TRUE(transition.isTransitioning(0xffffff00u));
    FL_CHECK_EQ(transition.getProgress(0xffffff00u), 0);
    FL_CHECK_TRUE(transition.isTransitioning(0));
    FL_CHECK_EQ(transition.getProgress(0), 127);
    FL_CHECK_FALSE(transition.isTransitioning(0x100u));
    FL_CHECK_EQ(transition.getProgress(0x100u), 255);

    transition.start(10, 1000);
    FL_CHECK_EQ(transition.getProgress(0xffffffffu), 0);
    FL_CHECK_FALSE(transition.isTransitioning(0xffffffffu));

    transition.start(100, 0x80000000u);
    FL_CHECK_EQ(transition.getProgress(99), 0);
    FL_CHECK_FALSE(transition.isTransitioning(99));
    FL_CHECK_EQ(transition.getProgress(0x80000064u), 255);

    transition.start(100, 40000000u);
    FL_CHECK_TRUE(transition.isTransitioning(20000100u));
    FL_CHECK_EQ(transition.getProgress(20000100u), 127);
    FL_CHECK_FALSE(transition.isTransitioning(40000100u));
    FL_CHECK_EQ(transition.getProgress(40000100u), 255);
}

FL_TEST_CASE("test_transition") {

    FL_SUBCASE("Initial state") {
        fl::Transition transition;
        FL_CHECK(transition.getProgress(0) == 0);
        FL_CHECK_FALSE(transition.isTransitioning(0));
    }

    FL_SUBCASE("Start transition") {
        fl::Transition transition;
        transition.start(100, 1000);
        FL_CHECK(transition.isTransitioning(100));
        FL_CHECK(transition.isTransitioning(1099));
        FL_CHECK_FALSE(transition.isTransitioning(1100));
    }

    FL_SUBCASE("Progress calculation") {
        fl::Transition transition;
        transition.start(100, 1000);
        FL_CHECK(transition.getProgress(100) == 0);
        FL_CHECK(transition.getProgress(600) == 127);
        FL_CHECK(transition.getProgress(1100) == 255);
    }

    FL_SUBCASE("Progress before start time") {
        fl::Transition transition;
        transition.start(100, 1000);
        FL_CHECK(transition.getProgress(50) == 0);
    }

    FL_SUBCASE("Progress after end time") {
        fl::Transition transition;
        transition.start(100, 1000);
        FL_CHECK(transition.getProgress(1200) == 255);
    }

    FL_SUBCASE("Multiple transitions") {
        fl::Transition transition;
        transition.start(100, 1000);
        FL_CHECK(transition.isTransitioning(600));
        
        transition.start(2000, 500);
        FL_CHECK_FALSE(transition.isTransitioning(1500));
        FL_CHECK(transition.isTransitioning(2200));
        FL_CHECK(transition.getProgress(2250) == 127);
    }

    FL_SUBCASE("Zero duration transition") {
        fl::Transition transition;
        transition.start(100, 0);
        FL_CHECK_FALSE(transition.isTransitioning(100));
        FL_CHECK(transition.getProgress(99) == 0);
        FL_CHECK(transition.getProgress(100) == 255);
        FL_CHECK(transition.getProgress(101) == 255);
    }
}

namespace {

// Simple Fx2d object which writes a single red pixel to the first LED
// with the red component being the intensity of the frame counter.
class Fake2dEngine : public Fx2d {
  public:
    Fake2dEngine() : Fx2d(XYMap::constructRectangularGrid(1,1)) {}

    void draw(fl::Fx::DrawContext context) override {
        CRGB c = mColors[mFrameCounter % mColors.size()];
        context.leds[0] = c;
        mFrameCounter++;
    }

    bool hasFixedFrameRate(float *fps) const override {
        *fps = 1;
        return true;
    }

    fl::string fxName() const override { return "Fake2d"; }
    uint8_t mFrameCounter = 0;
    FixedVector<CRGB, 5> mColors;
};

} // anonymous namespace

FL_TEST_CASE("test_fixed_fps") {
    Fake2dEngine fake;
    fake.mColors.push_back(CRGB(0, 0, 0));
    fake.mColors.push_back(CRGB(255, 0, 0));

    CRGB leds[1];
    bool interpolate = true;
    fl::FxEngine driver(1, interpolate);
    int id = driver.addFx(fake);
    FL_CHECK_EQ(0, id);
    driver.draw(0, leds);
    FL_CHECK_EQ(1, fake.mFrameCounter);
    FL_CHECK_EQ(leds[0], CRGB(0, 0, 0));
    driver.draw(500, leds);
    FL_CHECK_EQ(2, fake.mFrameCounter);
    FL_CHECK_EQ(leds[0], CRGB(127, 0, 0));
}

} // FL_TEST_FILE
