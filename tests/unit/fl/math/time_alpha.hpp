// test_transition_ramp.cpp
// g++ --std=c++11 test_transition_ramp.cpp

#include "fl/math/time_alpha.h"
#include "fl/stl/stdint.h"
#include "test.h"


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

FL_TEST_CASE("TimeRamp - byte output expands across the full range") {
    struct CountingRamp : fl::TimeRamp {
        CountingRamp() : fl::TimeRamp(255, 10, 10) {}
        fl::u8 update8(fl::u32 now) FL_NO_EXCEPT override {
            ++calls;
            return fl::TimeRamp::update8(now);
        }
        unsigned calls = 0;
    } ramp;
    FL_CHECK_FALSE(ramp.isActive(0));
    FL_CHECK_EQ(ramp.update16(0), 0);
    FL_CHECK_EQ(ramp.updatef(0), 0.0f);

    ramp.trigger(100);
    for (fl::u32 byte = 0; byte <= 255; ++byte) {
        ramp.calls = 0;
        FL_CHECK_EQ(ramp.update16(100 + byte), byte * 257u);
        FL_CHECK_EQ(ramp.calls, 1u);
        FL_CHECK_EQ(ramp.updatef(100 + byte), static_cast<float>(byte) / 255.0f);
        FL_CHECK_EQ(ramp.calls, 2u);
    }
}

FL_TEST_CASE("time alpha - long intervals do not overflow") {
    FL_CHECK_EQ(fl::time_alpha16(65537, 0, 100000), 42949);
    FL_CHECK_EQ(fl::time_alpha16(65538, 0, 100000), 42950);
    FL_CHECK_EQ(fl::time_alpha16(100000, 0, 100000), 65535);
    FL_CHECK_EQ(fl::time_alpha8(16843009, 0, 18000000), 238);
    FL_CHECK_EQ(fl::time_alpha8(16843010, 0, 18000000), 238);
    FL_CHECK_EQ(fl::time_alpha8(18000000, 0, 18000000), 255);
    FL_CHECK_EQ(fl::time_alpha8(9, 10, 10), 0);
    FL_CHECK_EQ(fl::time_alpha8(10, 10, 10), 255);
    FL_CHECK_EQ(fl::time_alpha16(10, 10, 10), 65535);
}

FL_TEST_CASE("TimeClampedTransition - rollover matches ordinary timestamps") {
    fl::TimeClampedTransition ordinary(32);
    fl::TimeClampedTransition rollover(32);
    ordinary.trigger(100);
    rollover.trigger(0xfffffff0u);
    FL_CHECK_EQ(rollover.update8(0xfffffff0u), 0);
    FL_CHECK(rollover.isActive(0));
    FL_CHECK_EQ(rollover.update8(0), 127);
    FL_CHECK_EQ(rollover.updatef(0), 0.5f);
    FL_CHECK(rollover.isActive(16));
    FL_CHECK_FALSE(rollover.isActive(17));
    FL_CHECK_EQ(rollover.updatef(17), 33.0f / 32.0f);
    ordinary.set_max_clamp(0.75f);
    rollover.set_max_clamp(0.75f);
    FL_CHECK_EQ(rollover.updatef(16), 0.75f);

    for (int offset = -1; offset <= 33; ++offset) {
        const fl::u32 a = 100u + offset;
        const fl::u32 b = 0xfffffff0u + offset;
        FL_CHECK_EQ(rollover.isActive(b), ordinary.isActive(a));
        FL_CHECK_EQ(rollover.update8(b), ordinary.update8(a));
        FL_CHECK_EQ(rollover.update16(b), ordinary.update16(a));
        FL_CHECK_EQ(rollover.updatef(b), ordinary.updatef(a));
    }
}

FL_TEST_CASE("TimeClampedTransition - sampling window and zero duration") {
    fl::TimeClampedTransition transition(32);
    FL_CHECK_FALSE(transition.isActive(0));
    transition.trigger(0xffffffe0u);
    FL_CHECK(transition.isActive(0));
    FL_CHECK_EQ(transition.update8(0), 255);
    transition.trigger(0);
    FL_CHECK_EQ(transition.update8(0x7fffffffu), 255);
    FL_CHECK_EQ(transition.update8(0x80000000u), 0);
    fl::TimeClampedTransition instant(0);
    FL_CHECK_FALSE(instant.isActive(0));
    instant.trigger(0);
    FL_CHECK(instant.isActive(0));
    FL_CHECK_EQ(instant.update8(0), 255);
    FL_CHECK_EQ(instant.updatef(0), 1.0f);
}

FL_TEST_CASE("time alpha - zero duration is an instantaneous step") {
    FL_CHECK_EQ(fl::time_alpha8(11, 12, 12), 0);
    FL_CHECK_EQ(fl::time_alpha8(12, 12, 12), 255);
    FL_CHECK_EQ(fl::time_alpha8(13, 12, 12), 255);
    FL_CHECK_EQ(fl::time_alpha16(11, 12, 12), 0);
    FL_CHECK_EQ(fl::time_alpha16(12, 12, 12), 65535);
    FL_CHECK_EQ(fl::time_alpha16(13, 12, 12), 65535);
    FL_CHECK_EQ(fl::time_alphaf(11, 12, 12), 0.0f);
    FL_CHECK_EQ(fl::time_alphaf(12, 12, 12), 1.0f);
    FL_CHECK_EQ(fl::time_alphaf(13, 12, 12), 1.0f);
    FL_CHECK_EQ(fl::time_alphaf(15, 10, 20), 0.5f);
    FL_CHECK_EQ(fl::time_alphaf(25, 10, 20), 1.5f);
}

FL_TEST_CASE("TimeClampedTransition - instantaneous step and clamp") {
    fl::TimeClampedTransition transition(0);
    FL_CHECK_EQ(transition.update8(0), 0);
    FL_CHECK_EQ(transition.update16(0), 0);
    FL_CHECK_EQ(transition.updatef(0), 0.0f);
    transition.trigger(12);
    FL_CHECK_EQ(transition.update8(11), 0);
    FL_CHECK_EQ(transition.update16(12), 65535);
    FL_CHECK_EQ(transition.update8(13), 255);
    FL_CHECK_EQ(transition.updatef(12), 1.0f);
    transition.set_max_clamp(0.5f);
    FL_CHECK_EQ(transition.updatef(11), 0.0f);
    FL_CHECK_EQ(transition.updatef(12), 0.5f);
    FL_CHECK_EQ(transition.updatef(13), 0.5f);
    transition.trigger(0);
    FL_CHECK_EQ(transition.update8(0), 255);
    FL_CHECK_EQ(transition.update16(0), 65535);
    FL_CHECK_EQ(transition.updatef(0), 0.5f);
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