#pragma once

// =============================================================================
// Suppress the Arduino-ESP32 boot-banner code path. (#2886 Stage 2 / #2893)
//
// The Arduino-ESP32 core's `cores/esp32/main.cpp` calls
// `printBeforeSetupInfo()` and `printAfterSetupInfo()` when the weak hook
// `shouldPrintChipDebugReport()` returns true. The hook already returns false
// by default, but the compiler cannot fold a weak function, so the report
// printers and their strings stay linked in every sketch that never prints
// them: 4,956 B of flash on ESP32-S3 Blink (Arduino 3.3.11).
//
// Setting `-DFASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT=1` provides empty
// printers. Libraries link ahead of the core archive, so the core's
// `chip-debug-report.cpp` object is then never extracted. The definitions are
// weak: a toolchain that links the core first keeps the vendor printers
// instead of failing with a duplicate symbol.
//
// USAGE (one option):
//
//   1. fbuild (or any platformio.ini-based project) — in platformio.ini:
//        build_flags = -DFASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT=1
//
//   2. Arduino IDE — in a `build_opt.h` or compiler.cpp.extra_flags
//      override:
//        -DFASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT=1
//
// This is opt-in: globally overriding a vendor weak symbol on every
// FastLED user's behalf would be surprising scope creep, and some
// users rely on the boot banner for debugging brownouts / wake-up
// sources / PSRAM detection.
//
// On non-ESP32 targets, or with the flag undefined / set to 0, this
// file expands to nothing.
// =============================================================================

#include "fl/stl/compiler_control.h"
#include "platforms/esp/is_esp.h"  // ok platform headers - for FL_IS_ESP32

#if defined(FL_IS_ESP32) && defined(FASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT) \
    && (FASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT)

// C++ linkage: Arduino.h declares it outside its extern "C" block.
bool shouldPrintChipDebugReport(void) { return false; }

// Declared in the core's chip-debug-report.h, also with C++ linkage.
FL_LINK_WEAK void printBeforeSetupInfo(void) {}
FL_LINK_WEAK void printAfterSetupInfo(void) {}

#endif  // FL_IS_ESP32 && FASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT
