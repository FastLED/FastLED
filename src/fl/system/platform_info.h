/// @file fl/system/platform_info.h
/// @brief Compile-time platform identity helpers for FastLED sketches and diagnostics.

#pragma once

#include "fl/stl/noexcept.h"
// IWYU pragma: begin_keep
#include "platforms/is_platform.h"
#include "platforms/sdk_version.h"
// IWYU pragma: end_keep

namespace fl {

/// Return a human-readable name for the active build target.
constexpr const char* platformName() FL_NO_EXCEPT {
#if defined(FL_IS_STUB)
    return "Stub/Native";
#elif defined(FL_IS_WASM)
    return "WebAssembly";
#elif defined(FL_IS_ESP_32C6)
    return "ESP32-C6 (RISC-V)";
#elif defined(FL_IS_ESP_32S3)
    return "ESP32-S3 (Xtensa)";
#elif defined(FL_IS_ESP_32C3)
    return "ESP32-C3 (RISC-V)";
#elif defined(FL_IS_ESP_32S2)
    return "ESP32-S2 (Xtensa)";
#elif defined(FL_IS_ESP_32C5)
    return "ESP32-C5 (RISC-V)";
#elif defined(FL_IS_ESP_32H2)
    return "ESP32-H2 (RISC-V)";
#elif defined(FL_IS_ESP_32S31)
    return "ESP32-S31 (dual-core RISC-V)";
#elif defined(FL_IS_ESP_32P4)
    return "ESP32-P4 (dual-core RISC-V)";
#elif defined(FL_IS_ESP_32DEV)
    return "ESP32 (Xtensa)";
#elif defined(FL_IS_ESP8266)
    return "ESP8266";
#elif defined(FL_IS_TEENSY_4X)
    return "Teensy 4.x (Cortex-M7)";
#elif defined(ARDUINO_RASPBERRY_PI_PICO_2W) || defined(ARDUINO_RPIPICO2W)
    return "Raspberry Pi Pico 2 W (RP2350)";
#elif defined(FL_IS_RP2350)
    return "RP2350";
#elif defined(FL_IS_RP2040)
    return "RP2040";
#elif defined(FL_IS_ARM_LPC_845)
    return "LPC845 (Cortex-M0+)";
#elif defined(FL_IS_NRF52840)
    return "nRF52840 (Cortex-M4F)";
#elif defined(FL_IS_NRF52833)
    return "nRF52833 (Cortex-M4F)";
#elif defined(FL_IS_NRF52832)
    return "nRF52832 (Cortex-M4F)";
#elif defined(FL_IS_NRF52)
    return "nRF52 (Cortex-M4F)";
#elif defined(FL_IS_AVR)
    return "AVR";
#else
    return "Unknown platform";
#endif
}

/// Return the vendor SDK version for the active build target, e.g. the
/// ESP-IDF version ("5.5.4") on ESP32, or "n/a" where no versioned
/// vendor SDK applies (host, WASM, and other platforms).
constexpr const char* platformSdkVersion() FL_NO_EXCEPT {
    return FL_PLATFORM_SDK_VERSION;
}

}  // namespace fl
