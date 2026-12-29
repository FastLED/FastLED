/// @file watchdog_boot_guard_nrf52.cpp
/// @brief Host unit tests for nRF52 boot-guard GPREGRET2 packing and WDT CONFIG (#5909).

#include "test.h"

#include "platforms/arm/nrf52/watchdog_boot_guard_nrf52.h"

FL_TEST_CASE("nRF52 WDT CONFIG encoding preserves SLEEP=Run and HALT=Pause/Run") {
    // nRF52840 PS: bit 0 = SLEEP (1 = Run), bit 3 = HALT (0 = Pause, 1 = Run)
    FL_CHECK_EQ(fl::platforms::nrf52WdtConfigValue(true), 0x01u);
    FL_CHECK_EQ(fl::platforms::nrf52WdtConfigValue(false), 0x09u);
}

FL_TEST_CASE("nRF52 GPREGRET2 boot/crash packing round-trips and ignores uninitialized values") {
    // Power-on reset value (0x00) or arbitrary non-magic tag reads as 0/0.
    FL_CHECK_EQ(fl::platforms::nrf52Gpregret2ReadBoots(0x00u), 0u);
    FL_CHECK_EQ(fl::platforms::nrf52Gpregret2ReadCrashes(0x00u), 0u);
    FL_CHECK_EQ(fl::platforms::nrf52Gpregret2ReadBoots(0x3Fu), 0u);
    FL_CHECK_EQ(fl::platforms::nrf52Gpregret2ReadCrashes(0xFFu), 0u);

    // Packing (0, 0) clears the register completely.
    FL_CHECK_EQ(fl::platforms::nrf52Gpregret2Pack(0u, 0u), 0u);

    // Exhaustive round-trip across all valid (boots, crashes) in 0..7 x 0..7.
    for (fl::u32 b = 0; b <= 7u; ++b) {
        for (fl::u32 c = 0; c <= 7u; ++c) {
            const fl::u32 packed = fl::platforms::nrf52Gpregret2Pack(b, c);
            FL_CHECK_EQ(fl::platforms::nrf52Gpregret2ReadBoots(packed), b);
            FL_CHECK_EQ(fl::platforms::nrf52Gpregret2ReadCrashes(packed), c);
            FL_CHECK_LE(packed, 0xFFu);
        }
    }

    // Clamping above 7 stays within 3-bit fields without corrupting magic bits.
    const fl::u32 clamped = fl::platforms::nrf52Gpregret2Pack(99u, 42u);
    FL_CHECK_EQ(fl::platforms::nrf52Gpregret2ReadBoots(clamped), 7u);
    FL_CHECK_EQ(fl::platforms::nrf52Gpregret2ReadCrashes(clamped), 7u);
}
