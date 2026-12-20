// test_transition_ramp.cpp
// g++ --std=c++11 test_transition_ramp.cpp

#include "fl/math/time_alpha.h"
#include "fl/stl/stdint.h"
#include "test.h"


FL_TEST_CASE("TimeRamp preserves normalized alpha at every byte level") {
    fl::TimeRamp ramp(255, 1, 255);
    FL_CHECK_EQ(ramp.update16(0), 0);
    FL_CHECK_EQ(ramp.updatef(0), 0.0f);
    ramp.trigger(1);
    for (fl::u32 level = 0; level <= 255; ++level) {
        FL_REQUIRE_EQ(ramp.update16(1 + level), level * 257u);
        FL_REQUIRE_EQ(ramp.updatef(1 + level), level / 255.0f);
    }
    FL_CHECK_EQ(ramp.updatef(512), 0.0f);
}

FL_TEST_CASE("Long time alpha ramps cross the 32-bit product boundary") {
    FL_CHECK_EQ(fl::time_alpha16(65537, 0, 100000), 42949);
    FL_CHECK_EQ(fl::time_alpha16(65538, 0, 100000), 42950);
    FL_CHECK_EQ(fl::time_alpha16(100000, 0, 100000), 65535);
    FL_CHECK_EQ(fl::time_alpha8(16843009, 0, 18000000), 238);
    FL_CHECK_EQ(fl::time_alpha8(16843010, 0, 18000000), 238);
    FL_CHECK_EQ(fl::time_alpha8(18000000, 0, 18000000), 255);
    FL_CHECK_EQ(fl::time_alpha16(0xfffffffeu, 1, 0xffffffffu), 65534);
}

FL_TEST_CASE("A zero-duration transition steps to full alpha at its start") {
    fl::TimeClampedTransition transition(0);
    FL_CHECK_FALSE(transition.isActive(0));
    FL_CHECK_EQ(transition.update8(0), 0);
    transition.trigger(0);
    FL_CHECK(transition.isActive(0));
    FL_CHECK_EQ(transition.update8(0), 255);
    FL_CHECK_EQ(transition.updatef(0), 1.0f);
    FL_CHECK_FALSE(transition.isActive(1));
    transition.set_max_clamp(0.5f);
    FL_CHECK_EQ(transition.updatef(1), 0.5f);
    transition.set_max_clamp(-1.0f);
    transition.trigger(12);
    FL_CHECK_EQ(transition.update8(11), 0);
    FL_CHECK_EQ(transition.update8(12), 255);
    FL_CHECK_EQ(transition.updatef(12), 1.0f);
    FL_CHECK_EQ(transition.updatef(13), 1.0f);
    FL_CHECK_EQ(fl::time_alpha16(12, 12, 12), 65535);
}

FL_TEST_CASE("Test transition ramp") {
    // total latch = 100 ms, ramp‑up = 10 ms, ramp‑down = 10 ms
    fl::TimeRamp ramp(10, 100, 10);
    uint32_t t0 = 0;
    ramp.trigger(t0);

    // at start: still at zero
    FL_REQUIRE(ramp.update8(t0) == 0);

    // mid‑rise: 5 ms → (5*255/10) ≈ 127
    FL_REQUIRE(ramp.update8(t0 + 5) == static_cast<uint8_t>((5 * 255) / 10));

    // end of rise: 10 ms → full on
    FL_REQUIRE(ramp.update8(t0 + 10) == 255);

    // plateau: well within [10, 90) ms
    FL_REQUIRE(ramp.update8(t0 + 50) == 255);

    // mid‑fall: elapsed=95 ms → fallingElapsed=5 ms → 255 - (5*255/10) ≈ 128
    uint8_t value = ramp.update8(t0 + 115);
    uint8_t expected = static_cast<uint8_t>(255 - (5 * 255) / 10);
    FL_REQUIRE_EQ(expected, value);

    // after latch: 110 ms → off
    // FL_REQUIRE(ramp.update8(t0 + 110) == 0);

    // now do it again
    ramp.trigger(200);
    // at start: still at zero
    FL_REQUIRE(ramp.update8(200) == 0);
    // mid‑rise: 205 ms → (5*255/10) ≈ 127
    FL_REQUIRE(ramp.update8(205) == static_cast<uint8_t>((5 * 255) / 10));
    // end of rise: 210 ms → full on
    FL_REQUIRE(ramp.update8(210) == 255);
    // plateau: well within [210, 290) ms
    FL_REQUIRE(ramp.update8(250) == 255);
    // mid‑fall: elapsed=295 ms → fallingElapsed=5 ms → 255 - (5*255/10) ≈ 128
    FL_REQUIRE(ramp.update8(315) == static_cast<uint8_t>(255 - (5 * 255) / 10));
    // after latch: 310 ms → off
    FL_REQUIRE(ramp.update8(320) == 0);
    // after latch: 410 ms → off
    FL_REQUIRE(ramp.update8(410) == 0);
}

FL_TEST_CASE("Real world Bug") {
    fl::TimeRamp transition = fl::TimeRamp(500, 0, 500);

    uint8_t value = transition.update8(0);
    FL_CHECK(value == 0);
    value = transition.update8(1);
    FL_CHECK(value == 0);

    transition.trigger(6900);
    value = transition.update8(6900);
    FL_REQUIRE_EQ(value, 0);

    value = transition.update8(6900 + 500);
    FL_REQUIRE_EQ(value, 255);

    value = transition.update8(6900 + 250);
    FL_REQUIRE_EQ(value, 127);
}