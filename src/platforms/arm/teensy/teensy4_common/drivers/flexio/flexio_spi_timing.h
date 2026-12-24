#pragma once

/// @file flexio_spi_timing.h
/// @brief Clock, deadline and drain arithmetic for the FlexIO2 SPI mode.
///
/// Register-free so host tests can cover it. See flexio_spi_mode.cpp.hpp for
/// the driver and #3433 for why the deadline and drain follow the clock.

// IWYU pragma: private

#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"

namespace fl {

/// FlexIO2 base clock under the standard Teensy 4.x CCM setup
/// (PLL3_PFD3 / pred=2 / podf=2 = 120 MHz). Must match the divisor pair
/// programmed by flexio_clock_init() in flexio_driver.cpp.hpp.
constexpr u32 kFlexIO2BaseClockHz = 120000000u;

/// Largest frame one eDMA major loop can send: CITER/BITER are 15 bits wide,
/// bit 15 (ELINK) turns on channel linking.
constexpr u32 kFlexIOSpiMaxFrameBytes = 32767u;

/// Timer divider field for `clock_hz` (nonzero): SCLK = base / (2 * (div + 1)).
/// Rounds up so SCLK never exceeds the request, and clamps to the 8-bit field,
/// which puts the slowest SCLK at ~234 kHz.
constexpr u32 flexio_spi_baud_div(u32 clock_hz) FL_NO_EXCEPT {
    return clock_hz >= kFlexIO2BaseClockHz / 2u ? 0u
         : clock_hz <= kFlexIO2BaseClockHz / 512u ? 255u
         : (kFlexIO2BaseClockHz + 2u * clock_hz - 1u) / (2u * clock_hz) - 1u;
}

/// SCLK the hardware really emits for a divider field.
constexpr u32 flexio_spi_effective_clock_hz(u32 baud_div) FL_NO_EXCEPT {
    return kFlexIO2BaseClockHz / (2u * (baud_div + 1u));
}

/// Deadline for the DMA major loop: twice the frame's wire time on top of a
/// 50 ms floor. Bounded by kFlexIOSpiMaxFrameBytes at the slowest SCLK, ~2.3 s.
constexpr u32 flexio_spi_wait_timeout_ms(u32 num_bytes,
                                         u32 bit_clock_hz) FL_NO_EXCEPT {
    return 50u + static_cast<u32>(
        (static_cast<u64>(num_bytes) * 8u * 2u * 1000u + bit_clock_hz - 1u) /
        bit_clock_hz);
}

/// Time until the wire is idle after the last DMA write. The byte before it can
/// still be in the shifter and the last one waits in SHIFTBUF, so up to two
/// 8-bit beats are left; two more bit times cover the timer restart gaps.
constexpr u32 flexio_spi_drain_us(u32 bit_clock_hz) FL_NO_EXCEPT {
    return (18u * 1000000u + bit_clock_hz - 1u) / bit_clock_hz;
}

} // namespace fl
