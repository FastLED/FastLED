// IWYU pragma: private

/// @file platforms/arm/nrf52/watchdog_nrf52.impl.hpp
/// @brief nRF52 (Adafruit / Seeed BSP) watchdog implementation.
///
/// `NRF_WDT` registers — 32 kHz LFCLK with 32-bit CRV; range ~1 ms to 36 h.
/// Cannot be stopped once started until reset. Reset cause comes from
/// `NRF_POWER->RESETREAS`.
///
/// Retention registers:
/// - `NRF_POWER->GPREGRET` is reserved for Adafruit/Seeed bootloader DFU
///   signaling (`0x57` = UF2 + Serial DFU, `0x4e` = Serial DFU only). We write
///   `0x57` only in `Watchdog::rebootIntoBootloader()`.
/// - `NRF_POWER->GPREGRET2` is untouched by the bootloader and stores the
///   early-boot guard count and consecutive watchdog crash count across resets.

#include "fl/stl/has_include.h"
#include "fl/wdt/watchdog.h"
#include "platforms/arm/nrf52/watchdog_boot_guard_nrf52.h"

// IWYU pragma: begin_keep
#include <nrf.h>  // ok include — NRF_WDT, NRF_POWER, NVIC_SystemReset
// IWYU pragma: end_keep

extern "C" {
volatile fl::u32 g_fl_nrf52_early_resetreas = 0u;
volatile fl::u8 g_fl_nrf52_early_resetreas_valid = 0u;
#if defined(ARDUINO_NRF52_ADAFRUIT) || FL_HAS_INCLUDE(<wiring.h>)
FL_LINK_WEAK fl::u32 readResetReason(void);
#endif
}

#define FL_WATCHDOG_HAS_HARDWARE
#define FL_WATCHDOG_PERSIST_BYTES 8
#define FL_WATCHDOG_MAX_TIMEOUT_MS 600000u  // 10 min — well under 36 h ceiling
#define FL_WATCHDOG_HAS_BOOTLOADER_REBOOT
#define FL_WATCHDOG_HAS_BOOT_GUARD_STORAGE

namespace fl {
namespace platforms {

struct Nrf52WatchdogState {
    fl::u8     persist[FL_WATCHDOG_PERSIST_BYTES] = {0};
    fl::u16    crash_count = 0;
    bool       armed = false;
    bool       pause_on_debug = true;
    ResetCause cached_cause = ResetCause::UNKNOWN;
    bool       cause_cached = false;
};

inline Nrf52WatchdogState& nrf52WatchdogState() {
    static Nrf52WatchdogState s{};  // okay static in header — single-TU `.impl.hpp`
    return s;
}

inline ResetCause translateNrf52ResetReas(fl::u32 r) {
    // POWER->RESETREAS bits; multiple may be set — most-specific wins.
    if (r & 0x00000002u) return ResetCause::WATCHDOG;      // DOG
    if (r & 0x00000004u) return ResetCause::SOFTWARE;      // SREQ
    if (r & 0x00000008u) return ResetCause::LOCKUP;        // LOCKUP
    if (r & 0x00000001u) return ResetCause::EXTERNAL_PIN;  // RESETPIN
    if (r == 0u)         return ResetCause::POWER_ON;      // all zero = POR
    return ResetCause::UNKNOWN;
}

fl::u32 watchdogBootGuardRead() FL_NO_EXCEPT {
    return nrf52Gpregret2ReadBoots(nrf52ReadGpregret2Raw());
}

void watchdogBootGuardWrite(fl::u32 boots) FL_NO_EXCEPT {
    const fl::u32 crashes = nrf52Gpregret2ReadCrashes(nrf52ReadGpregret2Raw());
    nrf52WriteGpregret2Raw(nrf52Gpregret2Pack(boots, crashes));
}

void watchdogBootGuardReleaseEarlyTimer() FL_NO_EXCEPT {
    // nRF52 NRF_WDT cannot be stopped once started until reset; feed it so the
    // caller gets a full window if it never calls begin() explicitly.
    if (NRF_WDT->RUNSTATUS != 0u) {
        NRF_WDT->RR[0] = 0x6E524635u;
    }
}

}  // namespace platforms

Watchdog& Watchdog::instance() FL_NO_EXCEPT {
    static Watchdog sInstance;
    return sInstance;
}

void Watchdog::begin(fl::u32 timeout_ms) FL_NO_EXCEPT {
    auto& s = platforms::nrf52WatchdogState();
    platforms::nrf52StartWdtHardware(timeout_ms, s.pause_on_debug);
    s.armed = true;
}

void Watchdog::feed() FL_NO_EXCEPT {
    NRF_WDT->RR[0] = 0x6E524635u;  // WDT_RR_RR_Reload magic
}

void Watchdog::disable() FL_NO_EXCEPT {
    // nRF52 WDT cannot be disabled once started. Document and no-op.
}

ResetCause Watchdog::lastResetCause() const FL_NO_EXCEPT {
    auto& s = platforms::nrf52WatchdogState();
    if (!s.cause_cached) {
        fl::u32 raw_reas = 0u;
        if (g_fl_nrf52_early_resetreas_valid != 0u) {
            raw_reas = g_fl_nrf52_early_resetreas;
        } else {
            raw_reas = NRF_POWER->RESETREAS;
#if defined(ARDUINO_NRF52_ADAFRUIT) || FL_HAS_INCLUDE(<wiring.h>)
            // Adafruit/Seeed wiring.c::init() reads and clears RESETREAS
            // before setup() runs; fall back to its cached readResetReason().
            if (raw_reas == 0u && readResetReason != nullptr) {
                raw_reas = readResetReason();
            }
#endif
        }
        s.cached_cause = platforms::translateNrf52ResetReas(raw_reas);
        // RESETREAS is sticky; write-1-to-clear so the next boot sees a
        // clean value.
        NRF_POWER->RESETREAS = 0xFFFFFFFFu;
        s.cause_cached = true;

        const fl::u32 raw = platforms::nrf52ReadGpregret2Raw();
        const fl::u32 boots = platforms::nrf52Gpregret2ReadBoots(raw);
        fl::u32 crashes = platforms::nrf52Gpregret2ReadCrashes(raw);
        if (s.cached_cause == ResetCause::WATCHDOG && crashes < platforms::kNrf52Gpregret2CrashesMask) {
            crashes++;
            platforms::nrf52WriteGpregret2Raw(platforms::nrf52Gpregret2Pack(boots, crashes));
        } else if (s.cached_cause == ResetCause::POWER_ON) {
            crashes = 0u;
        }
        s.crash_count = static_cast<fl::u16>(crashes);
    }
    return s.cached_cause;
}

bool Watchdog::lastResetWasWatchdog() const FL_NO_EXCEPT {
    return lastResetCause() == ResetCause::WATCHDOG;
}

fl::u8 Watchdog::persistRead(fl::size idx) const FL_NO_EXCEPT {
    if (idx >= FL_WATCHDOG_PERSIST_BYTES) return 0;
    return platforms::nrf52WatchdogState().persist[idx];
}
void Watchdog::persistWrite(fl::size idx, fl::u8 v) FL_NO_EXCEPT {
    if (idx >= FL_WATCHDOG_PERSIST_BYTES) return;
    platforms::nrf52WatchdogState().persist[idx] = v;
}

fl::u16 Watchdog::consecutiveCrashCount() const FL_NO_EXCEPT {
    (void)lastResetCause();
    return platforms::nrf52WatchdogState().crash_count;
}

void Watchdog::markCleanShutdown() FL_NO_EXCEPT {
    platforms::nrf52WatchdogState().crash_count = 0;
    const fl::u32 boots = platforms::nrf52Gpregret2ReadBoots(platforms::nrf52ReadGpregret2Raw());
    platforms::nrf52WriteGpregret2Raw(platforms::nrf52Gpregret2Pack(boots, 0u));
}

bool Watchdog::isInSafeMode() const FL_NO_EXCEPT { return consecutiveCrashCount() >= mSafeModeThreshold; }
fl::u16 Watchdog::safeModeThreshold() const FL_NO_EXCEPT { return mSafeModeThreshold; }
void    Watchdog::setSafeModeThreshold(fl::u16 t) FL_NO_EXCEPT { mSafeModeThreshold = t; }

FL_NO_RETURN void Watchdog::reboot() FL_NO_EXCEPT {
    NVIC_SystemReset();
    while (true) {}
}

bool Watchdog::onTimeout(WatchdogTimeoutCallback, void*) FL_NO_EXCEPT { return false; }
bool Watchdog::onTimeout(fl::function<void()>) FL_NO_EXCEPT { return false; }

bool Watchdog::setPauseOnDebug(bool pause) FL_NO_EXCEPT {
    if (NRF_WDT->RUNSTATUS != 0u) {
        return false;  // NRF_WDT->CONFIG is locked once started
    }
    platforms::nrf52WatchdogState().pause_on_debug = pause;
    return true;
}

bool Watchdog::writeCrashLog(fl::span<const fl::u8>) FL_NO_EXCEPT { return false; }
fl::size Watchdog::readCrashLog(fl::span<fl::u8>) const FL_NO_EXCEPT { return 0; }

bool Watchdog::rebootIntoBootloader() FL_NO_EXCEPT {
    platforms::nrf52RebootIntoUf2Bootloader();
}

bool Watchdog::setWindow(fl::u32, fl::u32) FL_NO_EXCEPT { return false; }
bool Watchdog::hasCrashReport() const FL_NO_EXCEPT { return false; }
WatchdogCrashReport Watchdog::readCrashReport() const FL_NO_EXCEPT {
    WatchdogCrashReport r{}; r.valid = false; r.fault_type = ""; return r;
}
void Watchdog::clearCrashReport() FL_NO_EXCEPT {}

}  // namespace fl
