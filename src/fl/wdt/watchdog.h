#pragma once

/// @file fl/wdt/watchdog.h
/// @brief Unified cross-platform Watchdog Timer API for FastLED.
///
/// Accessed via the FastLED god-object: `FastLED.watchdog()`.
///
/// See FastLED#2731 for the full design rationale and per-platform capability matrix.
///
/// **Three tiers:**
///   - Tier 0 — universal (every supported platform, incl. AVR)
///   - Tier 1 — pre-reset callback, pause-on-debug, flash crash log, bootloader reboot
///   - Tier 2 — window mode, decoded CrashReport
///
/// **Naming:** spelled-out (`watchdog`, not `wdt`). Macros: `FL_WATCHDOG_*`, not `FL_WDT_*`.
///
/// **Usage:**
/// @code
/// void setup() {
///     FastLED.watchdog().begin(15000);
///     if (FastLED.watchdog().isInSafeMode()) {
///         // skip LED init, wait for new firmware
///         while (true) {}
///     }
/// }
/// void loop() {
///     doWork();
///     FastLED.watchdog().feed();          // after the dangerous work
///     FastLED.watchdog().markCleanShutdown();
/// }
/// @endcode

#include "fl/stl/stdint.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/compiler_control.h"   // FL_NO_RETURN
#include "fl/stl/span.h"
#include "fl/stl/function.h"
#include "fl/stl/string_view.h"        // for resetCauseName() return type

namespace fl {

/// @brief Cause of the previous boot. Call once early in setup().
enum class ResetCause : fl::u8 {
    UNKNOWN = 0,
    POWER_ON,
    BROWNOUT,
    EXTERNAL_PIN,
    WATCHDOG,
    SOFTWARE,
    LOCKUP,
    DEBUGGER,
    PANIC,
};

/// @brief Return a static-lifetime name for `c` — zero-cost, no allocation.
///
/// String literal lives in flash on embedded platforms. Safe to call from any
/// context (ISR, panic handler, before setup() finishes). Backed by
/// `fl::string_view` so the result has no destructor and can be passed by
/// value freely.
inline fl::string_view resetCauseName(ResetCause c) FL_NO_EXCEPT {
    switch (c) {
        case ResetCause::POWER_ON:     return fl::string_view("POWER_ON");
        case ResetCause::BROWNOUT:     return fl::string_view("BROWNOUT");
        case ResetCause::EXTERNAL_PIN: return fl::string_view("EXTERNAL_PIN");
        case ResetCause::WATCHDOG:     return fl::string_view("WATCHDOG");
        case ResetCause::SOFTWARE:     return fl::string_view("SOFTWARE");
        case ResetCause::LOCKUP:       return fl::string_view("LOCKUP");
        case ResetCause::DEBUGGER:     return fl::string_view("DEBUGGER");
        case ResetCause::PANIC:        return fl::string_view("PANIC");
        case ResetCause::UNKNOWN:
        default:                       return fl::string_view("UNKNOWN");
    }
}

/// @brief Detailed reset information bundling the normalized cause with a
/// platform-specific subcause id and the raw cause-register value.
///
/// `subcauseId` and `rawRegister` are zero on platforms that don't expose
/// them; on Teensy 4 the subcause distinguishes WDOG3 from WDOG1/2 etc.,
/// and rawRegister holds the captured `SRC_SRSR` bits.
struct ResetInfo {
    ResetCause cause;          ///< Normalized cross-platform enum
    fl::u8     subcauseId;     ///< Platform-specific subcause id (0 = none)
    fl::u32    rawRegister;    ///< Raw value of the platform's reset-cause register

    /// Cause name (zero-cost, static string_view).
    fl::string_view causeName() const FL_NO_EXCEPT { return resetCauseName(cause); }

    /// Platform-specific subcause name (zero-cost, static string_view).
    /// Returns an empty view if `subcauseId == 0` or the platform doesn't
    /// define names. Per-platform impls extend this via a strong override.
    fl::string_view subcauseName() const FL_NO_EXCEPT;

    /// Write a single-line human-readable description into the caller's
    /// buffer. Returns the number of bytes written (NOT including any
    /// trailing NUL, though a NUL is appended if there is room). Truncates
    /// safely if `out` is too small. Never allocates. Format:
    ///
    ///   "<cause>"                          if subcauseId == 0
    ///   "<cause> (<sub>)"                  if subcauseId != 0 && !verbose
    ///   "<cause> (<sub>) raw=0x<hex>"      if verbose
    fl::size describe(fl::span<char> out, bool verbose = false) const FL_NO_EXCEPT;
};

/// @brief ISR-safe C function pointer callback for `onTimeout()`.
using WatchdogTimeoutCallback = void(*)(void* user_data);

/// @brief Decoded crash report (Tier 2).
struct WatchdogCrashReport {
    bool        valid;
    fl::u32     pc;
    fl::u32     lr;
    fl::u32     psr;
    fl::u32     fault_status;
    fl::u32     fault_address;
    const char* fault_type;
};

/// @brief Unified cross-platform watchdog interface.
///
/// Singleton accessed through `FastLED.watchdog()` or `fl::Watchdog::instance()`.
class Watchdog {
public:
    // Singleton accessor — DECLARATION ONLY. The function-local `static
    // Watchdog` must live in a `.cpp.hpp` / `.impl.hpp` TU (one definition,
    // one guard variable) so the Teensy 3.x `__cxa_guard` ABI conflict does
    // not pull a guarded singleton path into every TU that includes
    // FastLED.h. See `agents/docs/cpp-standards.md` → "Header rules:
    // function-local statics with non-trivial constructors are forbidden in
    // `src/**/*.h`."
    static Watchdog& instance() FL_NO_EXCEPT;

    // ========== Tier 0 — universal ==========

    void       begin(fl::u32 timeout_ms) FL_NO_EXCEPT;
    void       feed() FL_NO_EXCEPT;
    void       disable() FL_NO_EXCEPT;

    ResetCause lastResetCause() const FL_NO_EXCEPT;
    bool       lastResetWasWatchdog() const FL_NO_EXCEPT;

    /// @brief Detailed reset information including platform raw register +
    /// subcause id. Default implementation returns {lastResetCause(), 0, 0};
    /// platforms that capture the raw register override with a strong
    /// definition in their `.impl.hpp`.
    ResetInfo lastResetInfo() const FL_NO_EXCEPT;

    fl::u8     persistRead(fl::size idx) const FL_NO_EXCEPT;
    void       persistWrite(fl::size idx, fl::u8 v) FL_NO_EXCEPT;

    fl::u16    consecutiveCrashCount() const FL_NO_EXCEPT;
    void       markCleanShutdown() FL_NO_EXCEPT;
    bool       isInSafeMode() const FL_NO_EXCEPT;
    fl::u16    safeModeThreshold() const FL_NO_EXCEPT;
    void       setSafeModeThreshold(fl::u16 threshold) FL_NO_EXCEPT;

    /// @brief Boot-loop escape hatch: drop to the bootloader instead of
    /// looping forever, so an unattended host can re-flash the board.
    ///
    /// A board whose firmware wedges before its USB stack comes up is
    /// invisible to the host -- no CDC endpoint, so no 1200-baud touch and no
    /// `picotool reboot`. Nothing on the host can recover it, because a
    /// root-hub port reset is a bus reset, not a VBUS power cycle. The only
    /// remaining fix is physical. See FastLED#3713 / #3714.
    ///
    /// Setting a non-zero threshold makes the *device* break that loop: after
    /// N consecutive watchdog resets, `escapeToBootloaderIfLooping()` reboots
    /// into the bootloader, where the board re-enumerates as a flashable
    /// target and the host can push working firmware without a human.
    ///
    /// Opt-in by design -- the default of 0 disables it. Call the check early
    /// in `setup()`, before any code that might wedge:
    /// @code
    ///   FastLED.watchdog().setBootloaderEscapeThreshold(3);
    ///   FastLED.watchdog().escapeToBootloaderIfLooping();
    /// @endcode
    /// Requires `FL_WATCHDOG_HAS_BOOTLOADER_REBOOT`; elsewhere the escape is
    /// a no-op that returns false and leaves the crash counter intact.
    fl::u16 bootloaderEscapeThreshold() const FL_NO_EXCEPT;

    /// @brief Set the consecutive-watchdog-reset count that triggers the
    /// escape. 0 (the default) disables it.
    void setBootloaderEscapeThreshold(fl::u16 threshold) FL_NO_EXCEPT;

    /// @brief True when the escape is enabled and the board has hit the
    /// consecutive-watchdog-reset threshold.
    bool shouldEscapeToBootloader() const FL_NO_EXCEPT;

    /// @brief Reboot into the bootloader if this looks like a boot loop.
    /// @return false when not looping, or when the platform has no bootloader
    /// reboot. On success it does not return.
    ///
    /// The crash counter is deliberately left alone: if the reboot is
    /// unsupported we must not destroy the evidence that a loop is happening.
    bool escapeToBootloaderIfLooping() FL_NO_EXCEPT;

    /// @brief Early-boot loop guard counter (see `fl/wdt/boot_guard.h`):
    /// consecutive boots since the last `markBootHealthy()`, kept in
    /// reset-persistent memory. 0 on platforms without boot-guard storage.
    /// Note: platforms with narrow reset-persistent registers (such as nRF52's
    /// 3-bit `GPREGRET2` boot counter) saturate at their hardware width (7 on
    /// nRF52) when bootloader escape is disabled (`escape_boots == 0`).
    fl::u32 bootGuardCount() const FL_NO_EXCEPT;

    /// @brief Tell the early-boot guard this boot is healthy, zeroing its
    /// counter. Call once the firmware is known good (e.g. first `loop()`),
    /// so later watchdog resets never accumulate toward a bootloader escape.
    /// If the sketch never took over the watchdog with `begin()`, this also
    /// disables the guard's early timer, so it cannot reset a healthy sketch.
    /// No-op on platforms without boot-guard storage.
    void markBootHealthy() FL_NO_EXCEPT;

    FL_NO_RETURN void reboot() FL_NO_EXCEPT;

    // ========== Tier 1 — most platforms ==========

    bool       onTimeout(WatchdogTimeoutCallback cb, void* user_data = nullptr) FL_NO_EXCEPT;
    bool       onTimeout(fl::function<void()> cb) FL_NO_EXCEPT;
    bool       setPauseOnDebug(bool pause) FL_NO_EXCEPT;
    bool       writeCrashLog(fl::span<const fl::u8> payload) FL_NO_EXCEPT;
    fl::size   readCrashLog(fl::span<fl::u8> out) const FL_NO_EXCEPT;
    bool       rebootIntoBootloader() FL_NO_EXCEPT;

    // ========== Tier 2 — advanced platforms ==========

    bool                setWindow(fl::u32 window_min_ms, fl::u32 window_max_ms) FL_NO_EXCEPT;
    bool                hasCrashReport() const FL_NO_EXCEPT;
    WatchdogCrashReport readCrashReport() const FL_NO_EXCEPT;
    void                clearCrashReport() FL_NO_EXCEPT;

private:
    Watchdog() FL_NO_EXCEPT = default;
    ~Watchdog() FL_NO_EXCEPT = default;
    Watchdog(const Watchdog&) FL_NO_EXCEPT = delete;
    Watchdog& operator=(const Watchdog&) FL_NO_EXCEPT = delete;

    fl::u16 mSafeModeThreshold = 2;
    fl::u16 mBootloaderEscapeThreshold = 0;   // 0 = escape disabled
};

namespace platforms {
/// Boot-guard counter storage, supplied by the platform watchdog impl (or
/// the no-op). Backs Watchdog::bootGuardCount() / markBootHealthy().
fl::u32 watchdogBootGuardRead() FL_NO_EXCEPT;
void    watchdogBootGuardWrite(fl::u32 boots) FL_NO_EXCEPT;
/// Disable the boot guard's early watchdog timer if it is still running and
/// the sketch never armed the watchdog itself. Called by markBootHealthy().
void    watchdogBootGuardReleaseEarlyTimer() FL_NO_EXCEPT;
} // namespace platforms

/// @brief RAII watchdog guard for the canonical `loop()`-top use case.
///
/// First construction (per-process) lazily arms the watchdog with the supplied
/// timeout (default 15 000 ms), prints any prior-boot reset/crash diagnostic
/// through `fl::println`, and pauses for 3 s on a crash so the developer can
/// read the message before `loop()` repaints serial output. Construction
/// feeds the watchdog immediately so the current loop iteration starts with
/// a fresh deadline; destruction feeds it again so the next iteration also
/// starts fresh.
///
/// **Single-instance rule.** Only one `ScopedWatchdog` should be alive at a
/// time. The class detects nested / overlapping live instances at runtime
/// and prints a one-shot warning via `fl::println` (the WDT is still fed in
/// both ctors and dtors so the program keeps running). Two guards on the
/// same source line are a compile error (the `FL_WATCHDOG_AUTO` macro
/// stamps the local variable name from `__LINE__`, so a duplicate would
/// collide).
///
/// Prefer the `FL_WATCHDOG_AUTO(...)` macro below — it stamps a unique
/// stack variable name and is the canonical entry point.
class ScopedWatchdog {
public:
    /// Default construct with the library default timeout (15 000 ms).
    ScopedWatchdog() FL_NO_EXCEPT : ScopedWatchdog(15000u) {}

    /// Construct with an explicit timeout. Same semantics as the default
    /// constructor — first-call init, feed on construction.
    explicit ScopedWatchdog(fl::u32 timeout_ms) FL_NO_EXCEPT;

    /// Feed the watchdog at end-of-scope so the next `loop()` iteration has
    /// a clean deadline window.
    ~ScopedWatchdog() FL_NO_EXCEPT;

    /// Observability: number of simultaneously-alive ScopedWatchdog instances.
    /// Used by tests + diagnostics. A value > 1 means a nested-guard
    /// programmer error was hit; the WDT is still being fed.
    static int activeScopeCount() FL_NO_EXCEPT;

    ScopedWatchdog(const ScopedWatchdog&)            FL_NO_EXCEPT = delete;
    ScopedWatchdog& operator=(const ScopedWatchdog&) FL_NO_EXCEPT = delete;
};

} // namespace fl

// ============================================================================
// FL_WATCHDOG_AUTO(...) — the canonical zero-setup loop()-top guard.
//
// Variadic so the same macro covers both the no-argument default (15 000 ms)
// and the explicit-timeout form:
//
//   void loop() {
//       FL_WATCHDOG_AUTO();      // 15 000 ms default
//       doWork();
//   }
//
//   void loop() {
//       FL_WATCHDOG_AUTO(5000);  // 5-second timeout
//       doWork();
//   }
//
// "AUTO" because this macro does more than just feed: it lazily arms the WDT
// on first call, prints the prior-boot reset/crash diagnostic, pauses 3 s on
// a crash so the developer can read the message, and feeds the WDT on both
// construction AND destruction. Single source-line use; the macro stamps the
// local variable name from `__LINE__` so two `FL_WATCHDOG_AUTO()` on the same
// line are a compile error. Two on different lines but simultaneously alive
// (nested scopes) trigger a one-shot runtime warning — see ScopedWatchdog.
//
// Future variants stay grouped under the `FL_WATCHDOG_*` prefix:
//   FL_WATCHDOG_AUTO_QUIET / FL_WATCHDOG_AUTO_VERBOSE — log-level variants
//   FL_WATCHDOG_MANUAL                                — non-RAII setup helper
// ============================================================================

#define FL_WATCHDOG__CONCAT_INNER(a, b) a##b
#define FL_WATCHDOG__CONCAT(a, b)       FL_WATCHDOG__CONCAT_INNER(a, b)
#define FL_WATCHDOG_AUTO(...)                                                  \
    ::fl::ScopedWatchdog FL_WATCHDOG__CONCAT(_fl_wdt_, __LINE__) { __VA_ARGS__ }

// ============================================================================
// FL_WATCHDOG_* capability macros — defined by the per-platform impl.
// The noop fallback defines NONE of the boolean flags and defaults numerics to 0.
// User code may #ifdef on the boolean flags or static_assert on the numerics.
// ============================================================================
//
//   #define FL_WATCHDOG_HAS_HARDWARE          // 1 wherever a real or emulated WDT runs
//   #define FL_WATCHDOG_PERSIST_BYTES N       // small persistent buffer size, >= 8
//   #define FL_WATCHDOG_HAS_PRE_TIMEOUT_IRQ   // pre-reset callback honored at HW level
//   #define FL_WATCHDOG_HAS_WINDOW_MODE       // setWindow() honored
//   #define FL_WATCHDOG_HAS_CRASH_REPORT      // hasCrashReport()/readCrashReport() honored
//   #define FL_WATCHDOG_HAS_BOOTLOADER_REBOOT // rebootIntoBootloader() honored
//   #define FL_WATCHDOG_HAS_BOOT_GUARD        // FL_WATCHDOG_BOOT_GUARD() early hook (fl/wdt/boot_guard.h)
//   #define FL_WATCHDOG_HAS_BOOT_GUARD_STORAGE // bootGuardCount()/markBootHealthy() persist
//   #define FL_WATCHDOG_MAX_TIMEOUT_MS N      // upper bound, in ms
//
// The Tier 0 surface is always callable; Tier 1/2 methods return false on
// platforms whose impl does not honor them, so user code that checks the
// return value works portably.
