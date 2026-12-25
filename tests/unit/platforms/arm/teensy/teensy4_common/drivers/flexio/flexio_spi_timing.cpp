/// @file flexio_spi_timing.cpp
/// @brief Baud, wait-deadline and wire-drain arithmetic behind the Teensy 4.x
/// FlexIO SPI mode (#3433). The register code needs hardware; this does not.

#include "test.h"

#include "fl/stl/int.h"
#include "platforms/arm/teensy/teensy4_common/drivers/flexio/flexio_spi_timing.h"

namespace fl {

FL_TEST_FILE(FL_FILEPATH) {

namespace {

// Time `num_bytes` take on the wire, rounded down, in milliseconds.
u32 wire_ms(u32 num_bytes, u32 bit_clock_hz) {
    return static_cast<u32>(static_cast<u64>(num_bytes) * 8u * 1000u /
                            bit_clock_hz);
}

} // namespace

FL_TEST_CASE("FlexIO SPI baud divider never exceeds the requested clock") {
    const u32 requests[] = {250000u, 1000000u, 6000000u, 12000000u, 25000000u};
    for (u32 hz : requests) {
        const u32 effective = flexio_spi_effective_clock_hz(flexio_spi_baud_div(hz));
        FL_CHECK_LE(effective, hz);
        FL_CHECK_GT(effective, hz / 2u);
    }
    FL_CHECK_EQ(flexio_spi_effective_clock_hz(flexio_spi_baud_div(12000000u)),
                12000000u);
    // 25 MHz is not reachable from 120 MHz / 2n; the next slower step is 20 MHz.
    FL_CHECK_EQ(flexio_spi_effective_clock_hz(flexio_spi_baud_div(25000000u)),
                20000000u);
}

FL_TEST_CASE("FlexIO SPI baud divider clamps to its 8-bit field") {
    FL_CHECK_EQ(flexio_spi_baud_div(100000u), 255u);
    FL_CHECK_EQ(flexio_spi_effective_clock_hz(255u), 234375u);
}

FL_TEST_CASE("FlexIO SPI wait deadline outlasts slow frames") {
    const u32 floor_hz = 234375u;
    // 4096 bytes at the clock floor take 139 ms: the old fixed 50 ms deadline
    // force-recovered mid-frame.
    FL_CHECK_EQ(wire_ms(4096u, floor_hz), 139u);
    FL_CHECK_GT(flexio_spi_wait_timeout_ms(4096u, floor_hz), 2u * 139u);

    // The longest frame one eDMA major loop can carry (1.1 s) also fits, and
    // the deadline stays bounded.
    const u32 longest = flexio_spi_wait_timeout_ms(kFlexIOSpiMaxFrameBytes, floor_hz);
    FL_CHECK_GT(longest, 2u * wire_ms(kFlexIOSpiMaxFrameBytes, floor_hz));
    FL_CHECK_LT(longest, 2500u);
}

FL_TEST_CASE("FlexIO SPI wait deadline keeps a floor for short frames") {
    FL_CHECK_GE(flexio_spi_wait_timeout_ms(1u, 25000000u), 50u);
    FL_CHECK_LE(flexio_spi_wait_timeout_ms(1u, 25000000u), 52u);
}

FL_TEST_CASE("FlexIO SPI drain covers the two beats DMA leaves on the wire") {
    // When the last DMA write lands, the previous byte can still be shifting
    // and the last one is waiting in SHIFTBUF: 16 bit times.
    const u32 clocks[] = {234375u, 1000000u, 12000000u, 20000000u};
    for (u32 hz : clocks) {
        const u64 drain_bits_x1e6 = static_cast<u64>(flexio_spi_drain_us(hz)) * hz;
        FL_CHECK_GE(drain_bits_x1e6, 16u * 1000000ull);
    }
    // ... and stays a few beats long, not a fixed multi-millisecond stall.
    FL_CHECK_LE(flexio_spi_drain_us(12000000u), 2u);
    FL_CHECK_LE(flexio_spi_drain_us(234375u), 80u);
}

} // FL_TEST_FILE

} // namespace fl
