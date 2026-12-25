/// @file fl/chipsets/pulse_limits.h
/// @brief Datasheet pulse limits, used to pick a waveform encoding per chipset
///
/// DMA drivers send each LED bit as 3 ticks (wave3) or 8 ticks (wave8). Wave3
/// needs 2.7x less memory but can only place an edge at 1/3 or 2/3 of the bit
/// period, which some chips do not accept (FastLED#5764).
///
/// Limits belong to the chip, not to its T1/T2/T3: WS2813 and WS2814 share the
/// same nominal timing, and only WS2813 accepts the wave3 pulses.

#pragma once

#include "fl/chipsets/led_timing.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"

namespace fl {

/// @brief Accepted width of each pulse, in nanoseconds
struct PulseLimits {
    u32 t0h_min, t0h_max;
    u32 t1h_min, t1h_max;
    u32 t0l_min, t0l_max;
    u32 t1l_min, t1l_max;
};

/// @brief Datasheet limits of a chipset. Specialize when a datasheet is known.
template <typename CHIPSET> struct DatasheetPulseLimits {
    static constexpr bool known = false;
    static constexpr PulseLimits get() FL_NO_EXCEPT {
        return PulseLimits{0, 0, 0, 0, 0, 0, 0, 0};
    }
};

#define FL_DATASHEET_PULSE_LIMITS(TIMING, ...)                                 \
    template <> struct DatasheetPulseLimits<TIMING> {                          \
        static constexpr bool known = true;                                    \
        static constexpr PulseLimits get() FL_NO_EXCEPT {                      \
            return PulseLimits{__VA_ARGS__};                                   \
        }                                                                      \
    }

// Order: T0H min, max, T1H min, max, T0L min, max, T1L min, max.
// Sources: https://github.com/FastLED/datasheets unless noted.
FL_DATASHEET_PULSE_LIMITS(TIMING_WS2812_800KHZ, // WS2812B: +-150 ns
                          250, 550, 650, 950, 700, 1000, 300, 600);
FL_DATASHEET_PULSE_LIMITS(TIMING_WS2813,
                          220, 480, 750, 2000, 750, 2000, 220, 480);
FL_DATASHEET_PULSE_LIMITS(TIMING_SK6812, // +-150 ns
                          150, 450, 450, 750, 750, 1050, 450, 750);
FL_DATASHEET_PULSE_LIMITS(TIMING_SM16824E, // +-50 ns
                          250, 350, 850, 950, 850, 950, 250, 350);
FL_DATASHEET_PULSE_LIMITS(TIMING_UCS1903_400KHZ, // +-150 ns
                          350, 650, 1850, 2150, 1850, 2150, 350, 650);
// Published copies of the WS2814 and WS2818B datasheets agree on T0H but not
// on T1L, so T1L spans both (220-420 and 580-1000).
FL_DATASHEET_PULSE_LIMITS(TIMING_WS2814,
                          220, 380, 580, 1000, 580, 1000, 220, 1000);
FL_DATASHEET_PULSE_LIMITS(TIMING_WS2818,
                          220, 380, 580, 1000, 580, 1000, 220, 1000);

#undef FL_DATASHEET_PULSE_LIMITS

namespace detail {

/// How far `ns` lies outside [lo, hi].
constexpr u32 nsOutside(u32 ns, u32 lo, u32 hi) FL_NO_EXCEPT {
    return ns < lo ? lo - ns : (ns > hi ? ns - hi : 0);
}

/// Width of a `high_ns` pulse once rounded to `ticks` per bit period.
constexpr u32 encodedHighNs(u32 high_ns, u32 period_ns, u32 ticks) FL_NO_EXCEPT {
    return ((2 * high_ns * ticks + period_ns) / (2 * period_ns)) * period_ns / ticks;
}

constexpr u32 nsOutsideLimits(u32 t0h, u32 t1h, u32 period,
                              PulseLimits lim) FL_NO_EXCEPT {
    return nsOutside(t0h, lim.t0h_min, lim.t0h_max) +
           nsOutside(t1h, lim.t1h_min, lim.t1h_max) +
           nsOutside(period - t0h, lim.t0l_min, lim.t0l_max) +
           nsOutside(period - t1h, lim.t1l_min, lim.t1l_max);
}

/// Total ns by which the pulses of a `ticks`-per-bit encoding miss the limits.
constexpr u32 encodingErrorNs(u32 t1, u32 t2, u32 t3, u32 ticks,
                              PulseLimits lim) FL_NO_EXCEPT {
    return nsOutsideLimits(encodedHighNs(t1, t1 + t2 + t3, ticks),
                           encodedHighNs(t1 + t2, t1 + t2 + t3, ticks),
                           t1 + t2 + t3, lim);
}

} // namespace detail

/// @brief False when the datasheet rules out wave3 for this chipset
///
/// Wave3 is refused only when its pulses miss the datasheet limits by more
/// than wave8's would. Without known limits it stays allowed.
template <typename CHIPSET>
constexpr bool datasheetAllowsWave3() FL_NO_EXCEPT {
    return !DatasheetPulseLimits<CHIPSET>::known ||
           detail::encodingErrorNs(CHIPSET::T1, CHIPSET::T2, CHIPSET::T3, 3,
                                   DatasheetPulseLimits<CHIPSET>::get()) <=
               detail::encodingErrorNs(CHIPSET::T1, CHIPSET::T2, CHIPSET::T3, 8,
                                       DatasheetPulseLimits<CHIPSET>::get());
}

} // namespace fl
