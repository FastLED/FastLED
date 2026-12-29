#pragma once

// IWYU pragma: private, include "fl/wdt/boot_guard.h"

/// @file platforms/arm/nrf52/watchdog_boot_guard_nrf52.h
/// @brief Nordic nRF52 early-boot loop guard (see fl/wdt/boot_guard.h, #5909).
///
/// `FL_WATCHDOG_BOOT_GUARD` registers a `.preinit_array` startup hook that runs
/// BEFORE C++ static constructors (`.init_array`), `main()`, FreeRTOS, and
/// TinyUSB enumeration. A hang or HardFault before USB enumerates would
/// otherwise leave a native-USB nRF52840 board (e.g. Seeed XIAO nRF52840 Sense)
/// unreachable by 1200-bps touch (hard boot wedge).
///
/// The hook:
///   - tracks consecutive unhealthy boots in `NRF_POWER->GPREGRET2` (a hardware
///     retention register untouched by `Adafruit_nRF52_Bootloader` that survives
///     WDT, HardFault/SREQ, and LOCKUP resets and clears to 0 on power-on);
///   - on the escape boot (`boots >= escape_boots`), zeroes `GPREGRET2` BEFORE
///     arming `NRF_WDT`, writes `DFU_MAGIC_UF2_RESET (0x57)` to
///     `NRF_POWER->GPREGRET`, and calls `NVIC_SystemReset()`, dropping straight
///     into the UF2 + Serial DFU bootloader with WDT stopped;
///   - otherwise arms `NRF_WDT` with `early_timeout_ms` (`SLEEP=Run`,
///     `HALT=Pause`) so any pre-USB hang becomes a reset.

#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/stdint.h"
#include "fl/wdt/boot_guard_record.h"

#include "platforms/arm/nrf52/is_nrf52.h"

#if defined(FL_IS_NRF52)
// IWYU pragma: begin_keep
#include <nrf.h>  // ok include -- NRF_WDT, NRF_POWER, NVIC_SystemReset
// IWYU pragma: end_keep
#endif

#define FL_WATCHDOG_HAS_BOOT_GUARD

// Snapshot of NRF_POWER->RESETREAS captured before Arduino wiring.c::init()
// clears it (#5909). Stored with external C linkage so watchdog_nrf52.impl.hpp
// can read the exact hardware reset cause even after wiring.c clears RESETREAS.
extern "C" {
extern volatile fl::u32 g_fl_nrf52_early_resetreas;
extern volatile fl::u8 g_fl_nrf52_early_resetreas_valid;
}

namespace fl {
namespace platforms {

// Adafruit / Seeed nRF52 bootloader DFU magic in NRF_POWER->GPREGRET
// (cores/nRF5/wiring.c: DFU_MAGIC_UF2_RESET = 0x57). Exposes both UF2 MSC and
// Serial DFU CDC so `fbuild deploy` can recover the board automatically.
constexpr fl::u32 kNrf52DfuMagicUf2Reset = 0x57u;

// NRF_POWER->GPREGRET2 packed layout (8-bit hardware retention register):
//   bits [7:6] = 0b10 (0x80 magic tag; 0x00 on POR)
//   bits [5:3] = consecutive watchdog crash count (0..7)
//   bits [2:0] = consecutive unhealthy boot-guard count (0..7)
constexpr fl::u32 kNrf52Gpregret2MagicMask = 0xC0u;
constexpr fl::u32 kNrf52Gpregret2MagicVal = 0x80u;
constexpr fl::u32 kNrf52Gpregret2BootsMask = 0x07u;
constexpr fl::u32 kNrf52Gpregret2CrashesShift = 3u;
constexpr fl::u32 kNrf52Gpregret2CrashesMask = 0x07u;

/// Compute NRF_WDT->CONFIG value per nRF52840 PS:
///   bit 0 (SLEEP): 1 = WDT_CONFIG_SLEEP_Run (keep counting during CPU sleep)
///   bit 3 (HALT):  0 = WDT_CONFIG_HALT_Pause (pause when debugger halts CPU)
///                  1 = WDT_CONFIG_HALT_Run   (keep counting while halted)
FL_ALWAYS_INLINE constexpr fl::u32 nrf52WdtConfigValue(bool pause_on_debug) FL_NO_EXCEPT {
    return (1u << 0) | (pause_on_debug ? 0u : (1u << 3));
}

FL_ALWAYS_INLINE constexpr fl::u32 nrf52Gpregret2ReadBoots(fl::u32 reg) FL_NO_EXCEPT {
    return ((reg & kNrf52Gpregret2MagicMask) == kNrf52Gpregret2MagicVal)
               ? (reg & kNrf52Gpregret2BootsMask)
               : 0u;
}

FL_ALWAYS_INLINE constexpr fl::u32 nrf52Gpregret2ReadCrashes(fl::u32 reg) FL_NO_EXCEPT {
    return ((reg & kNrf52Gpregret2MagicMask) == kNrf52Gpregret2MagicVal)
               ? ((reg >> kNrf52Gpregret2CrashesShift) & kNrf52Gpregret2CrashesMask)
               : 0u;
}

FL_ALWAYS_INLINE constexpr fl::u32 nrf52Gpregret2Pack(fl::u32 boots, fl::u32 crashes) FL_NO_EXCEPT {
    return (boots == 0u && crashes == 0u)
               ? 0u
               : (kNrf52Gpregret2MagicVal |
                  (((crashes > kNrf52Gpregret2CrashesMask) ? kNrf52Gpregret2CrashesMask : crashes)
                   << kNrf52Gpregret2CrashesShift) |
                  ((boots > kNrf52Gpregret2BootsMask) ? kNrf52Gpregret2BootsMask : boots));
}

#if defined(FL_IS_NRF52)
FL_ALWAYS_INLINE fl::u32 nrf52ReadGpregret2Raw() FL_NO_EXCEPT {
#if defined(POWER_GPREGRET2_GPREGRET_Msk)
    return NRF_POWER->GPREGRET2 & 0xFFu;
#else
    return 0u;
#endif
}

FL_ALWAYS_INLINE void nrf52WriteGpregret2Raw(fl::u32 val) FL_NO_EXCEPT {
#if defined(POWER_GPREGRET2_GPREGRET_Msk)
    NRF_POWER->GPREGRET2 = val & 0xFFu;
#else
    (void)val;
#endif
}

FL_ALWAYS_INLINE void nrf52StartWdtHardware(fl::u32 timeout_ms, bool pause_on_debug) FL_NO_EXCEPT {
    if (timeout_ms == 0u) timeout_ms = 1000u;
    if (timeout_ms > 600000u) timeout_ms = 600000u;
    if (NRF_WDT->RUNSTATUS == 0u) {
        // CRV = (timeout_ms * 32768 / 1000) - 1, rounded up.
        NRF_WDT->CRV = ((static_cast<fl::u64>(timeout_ms) * 32768u + 999u) / 1000u) - 1u;
        NRF_WDT->RREN = 1u;  // enable reload register 0
        NRF_WDT->CONFIG = nrf52WdtConfigValue(pause_on_debug);
        NRF_WDT->TASKS_START = 1u;
    } else {
        // Already running: reload so the caller gets a fresh window.
        NRF_WDT->RR[0] = 0x6E524635u;
    }
}

FL_NO_RETURN FL_ALWAYS_INLINE void nrf52RebootIntoUf2Bootloader() FL_NO_EXCEPT {
    // Clear boot-guard/crash retention before entering bootloader so the next
    // flashed image starts from a clean count.
    nrf52WriteGpregret2Raw(0u);
    NRF_POWER->GPREGRET = kNrf52DfuMagicUf2Reset;
    __DSB();
    NVIC_SystemReset();
    while (true) {
    }
}

FL_ALWAYS_INLINE void nrf52BootGuardEarly(fl::u32 escape_boots, fl::u32 timeout_ms) FL_NO_EXCEPT {
    // Capture RESETREAS before Arduino wiring.c::init() clears it, without
    // clearing the register so Arduino's readResetReason() still works too.
    g_fl_nrf52_early_resetreas = NRF_POWER->RESETREAS;
    g_fl_nrf52_early_resetreas_valid = 1u;

    const fl::u32 raw = nrf52ReadGpregret2Raw();
    const fl::u32 stored_boots = nrf52Gpregret2ReadBoots(raw);
    const fl::u32 stored_crashes = nrf52Gpregret2ReadCrashes(raw);
    const BootGuardDecision d = bootGuardOnBoot(stored_boots, escape_boots);
    if (d.escape) {
        // Escape BEFORE starting NRF_WDT so the bootloader runs with WDT stopped.
        nrf52RebootIntoUf2Bootloader();
    }
    nrf52WriteGpregret2Raw(nrf52Gpregret2Pack(d.boots, stored_crashes));
    nrf52StartWdtHardware(timeout_ms, true);
#ifdef FL_WATCHDOG_DEBUG_EARLY_HANG
    // Hardware test: hang before TinyUSB / static constructors on every boot.
    // Boots 1..(escape_boots-1) trip NRF_WDT; boot `escape_boots` drops into
    // the UF2/DFU bootloader with zero button presses.
    while (true) {
    }
#endif
}
#endif  // FL_IS_NRF52

}  // namespace platforms
}  // namespace fl

#define FL_WATCHDOG_BOOT_GUARD_IMPL(escape_boots, early_timeout_ms)            \
    FL_STATIC_ASSERT((escape_boots) <= 8u,                                     \
                     "nRF52 GPREGRET2 3-bit boot counter supports escape_boots in 0..8 (0 disables escape)"); \
    extern "C" void fl_nrf52_boot_guard_preinit(void) {                        \
        ::fl::platforms::nrf52BootGuardEarly((escape_boots),                   \
                                             (early_timeout_ms));              \
    }                                                                          \
    __attribute__((used, section(".preinit_array")))                           \
    static void (*const fl_nrf52_boot_guard_preinit_entry)(void) =             \
        &fl_nrf52_boot_guard_preinit;                                          \
    FL_STATIC_ASSERT(true, "")
