#include "test.h"
#include "fl/fx/1d/particles.h"
#include "fl/system/fastled.h"

FL_TEST_CASE("Particles1d uses the configured lifetime for new and reused slots") {
    fl::Particles1d fx(8, 1);
    fx.setOverdrawCount(1);
    fx.setSpeed(0);
    const auto visibleAfter500ms = [&]() {
        CRGB leds[8] = {};
        fx.draw(fl::Fx::DrawContext(fl::millis() + 500, leds));
        for (const auto &pixel : leds) {
            if (pixel != CRGB::Black) return true;
        }
        return false;
    };

    FL_SUBCASE("default lifetime spans 2000 to 5996 ms") {
        for (fl::u16 draw = 0; draw < 1000; ++draw) {
            FL_CHECK_EQ(fl::detail::particleLifetimeMs(
                            fl::detail::kDefaultParticleLifetimeMs, draw),
                        2000u + 4u * draw);
        }
        fx.spawnRandomParticle();
        FL_CHECK(visibleAfter500ms());
    }
    FL_SUBCASE("short lifetime in a free slot") {
        fx.setLifetime(100);
        fx.spawnRandomParticle();
        FL_CHECK_FALSE(visibleAfter500ms());
    }
    FL_SUBCASE("short lifetime replaces the active particle") {
        fx.spawnRandomParticle();
        fx.setLifetime(100);
        fx.spawnRandomParticle();
        FL_CHECK_FALSE(visibleAfter500ms());
    }
}
