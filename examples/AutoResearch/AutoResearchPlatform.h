// AutoResearchPlatform.h - Platform-specific defaults for AutoResearch example
//
// Encapsulates all platform #ifdefs so AutoResearch.ino stays clean.

#pragma once

#include "fl/stl/int.h"
#include "fl/system/platform_info.h"
#include "platforms/is_platform.h"

namespace autoresearch {

// Default TX pin for each platform
//
// NOTE: Avoid GPIO0/1/3 on classic ESP32 — GPIO1 is UART0 TX (console output),
// GPIO3 is UART0 RX, and GPIO0 is a boot-strap pin. Toggling GPIO1 from
// AutoResearch's GPIO baseline test (testRxChannel) silences the console and
// causes FastLED #3452 (RPC silence). Use GPIO 18/19 which are general-purpose
// and don't collide with peripheral fixed-function muxing on the WROOM module.
constexpr int defaultTxPin() {
#if defined(FL_IS_STUB)  // ok platform specific - the pins follow the jumper on each bench board
    return 1;  // Stub: TX and RX same pin — NativeRxDevice monitors TX output directly
#elif defined(FL_IS_ESP_32S3)
    return 1;  // ESP32-S3: Connect GPIO 1 (TX) to GPIO 2 (RX) with jumper wire
#elif defined(FL_IS_ESP_32S2)
    return 1;  // ESP32-S2
#elif defined(FL_IS_ESP_32C6)
    return 1;  // ESP32-C6 (RISC-V)
#elif defined(FL_IS_ESP_32C3)
    return 1;  // ESP32-C3 (RISC-V)
#elif defined(FL_IS_ESP_32P4)
    return 5;  // ESP32-P4: Connect GPIO 5 (TX) to GPIO 6 (RX) with jumper wire
#elif defined(FL_IS_TEENSY_4X)
    return 1;  // Teensy 4.x: any GPIO works for TX
#elif defined(FL_IS_NRF52)  // ok platform specific - XIAO nRF52840 Sense bench jumper pin D0
    return 0;  // XIAO nRF52840 Sense: D0 (P0.02) <-> D1 (P0.03) jumper wire
#elif defined(FL_IS_ESP_32DEV)
    // ESP32 (classic): GPIO 33 → GPIO 34 jumper. GPIO34 is input-only
    // (no output driver, no boot-strap role) which makes it an ideal RX
    // pin, and 33/34 avoid GPIO0/1/3 (boot strap + UART0, see #3452).
    // The WROOM COM11 bench harness is physically wired 33 → 34
    // (verified electrically in FastLED#3569 — the previously-documented
    // 18 → 19 pair was never connected there).
    return 33;
#else
    return 1;  // Other variants
#endif
}

// Default RX pin for each platform
//
// NOTE: See defaultTxPin() above for the classic-ESP32 GPIO0/1/3 caveat — the
// default RX pin must also avoid those. GPIO 19 is a safe partner for GPIO 18.
constexpr int defaultRxPin() {
#if defined(FL_IS_STUB)  // ok platform specific - the pins follow the jumper on each bench board
    return 1;  // Stub: same pin as TX — internal loopback
#elif defined(FL_IS_ESP_32S3)
    return 2;  // ESP32-S3: jumper wire from GPIO 1
#elif defined(FL_IS_ESP_32S2)
    return 0;
#elif defined(FL_IS_ESP_32C6)
    return 0;
#elif defined(FL_IS_ESP_32C3)
    return 0;
#elif defined(FL_IS_ESP_32P4)
    return 6;  // ESP32-P4: jumper wire from GPIO 5
#elif defined(FL_IS_TEENSY_4X)
    return 2;  // Teensy 4.x: FlexPWM-capable pin, jumper wire from pin 1
#elif defined(FL_IS_NRF52)  // ok platform specific - XIAO nRF52840 Sense bench jumper pin D1
    return 1;  // XIAO nRF52840 Sense: D1 (P0.03) jumper wire from D0 (P0.02)
#elif defined(FL_IS_ESP_32DEV)
    return 34;  // ESP32 (classic): input-only pad, jumper wire from GPIO 33.
#else
    return 0;  // Other variants
#endif
}

// Human-readable chip/platform name (delegates to core fl::platformName())
constexpr const char* chipName() {
    return fl::platformName();
}

// Default serial wait timeout (ms) during boot.
constexpr fl::u32 defaultSerialWaitMs() {
#if defined(FL_IS_ESP_32S3) || defined(FL_IS_ESP_32C3) ||                  \
    defined(FL_IS_ESP_32C6) || defined(FL_IS_ESP_32H2) ||                 \
    defined(FL_IS_ESP_32P4) || defined(FL_IS_RP) || defined(FL_IS_NRF52)  // ok platform specific - these bench boards use native USB, where no host may be waiting
    return 2000;
#else
    return 120000;
#endif
}

// Default RX capture buffer size (bytes) based on platform SRAM tier.
constexpr int defaultRxBufferSize() {
#if defined(FL_IS_TEENSY_4X)  // ok platform specific - the buffer is tuned to the free SRAM of each bench board
    return 1000 * 32 + 100;
#elif defined(FL_IS_ESP_32C6) || defined(FL_IS_ESP_32H2) || \
    defined(FL_IS_ESP_32C5) || defined(FL_IS_RP) || defined(FL_IS_NRF52)  // ok platform specific - buffer sized to each bench board's SRAM tier
    return 100 * 32 + 100;
#elif defined(FL_IS_ESP_32DEV)
    return 1000 * 32 + 100;
#else
    return 3000 * 32 + 100;
#endif
}

// Default SPI validation clock (Hz) used by both TX config and RX decoder.
// nRF52 SPIM hardware only offers power-of-2 rates (125K..8M), so use exact 2 MHz.
constexpr fl::u32 defaultSpiValidationClockHz() {
#if defined(FL_IS_NRF52)  // ok platform specific - nRF52 SPIM supports exact 2 MHz (not 2.4 MHz)
    return 2000000u;
#else
    return 2400000u;
#endif
}

} // namespace autoresearch
