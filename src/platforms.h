#pragma once

#include "fastled_config.h"

// Pull in ARM-family detection so platform-routed FL_IS_ARM_* defines are
// visible before the dispatcher below.
#include "platforms/arm/is_arm.h"  // ok platform headers
#include "platforms/is_platform.h"


/// @file platforms.h
/// Determines which platforms headers to include


#if defined(FL_IS_ARM_LPC)
#include "platforms/arm/lpc/fastled_arm_lpc.h"  // ok platform headers
#elif defined(FL_IS_NRF51)
#include "platforms/arm/nrf51/fastled_arm_nrf51.h"  // ok platform headers
#elif defined(NRF52_SERIES)
#include "platforms/arm/nrf52/fastled_arm_nrf52.h"  // ok platform headers
#elif defined(__MK20DX128__) || defined(__MK20DX256__)
// Teensy 3.0/3.1/3.2 (MK20DX Cortex-M4)
#include "platforms/arm/teensy/teensy31_32/fastled_arm_k20.h"  // ok platform headers
#elif defined(__MK66FX1M0__) || defined(__MK64FX512__)
// Teensy 3.5/3.6 (MK64/MK66 Cortex-M4)
#include "platforms/arm/teensy/teensy36/fastled_arm_k66.h"  // ok platform headers
#elif defined(__MKL26Z64__)
// Teensy LC (MKL26Z64 Cortex-M0+)
#include "platforms/arm/teensy/teensy_lc/fastled_arm_kl26.h"  // ok platform headers
#elif defined(__IMXRT1062__)
// Teensy 4.0/4.1 (IMXRT1062 Cortex-M7)
#include "platforms/arm/teensy/teensy4_common/fastled_arm_mxrt1062.h"  // ok platform headers
#elif defined(__SAM3X8E__)
// Include sam/due headers
#include "platforms/arm/sam/fastled_arm_sam.h"  // ok platform headers
#elif defined(STM32F10X_MD) || defined(__STM32F1__) || defined(STM32F1) || defined(STM32F1xx) || defined(STM32F2XX) || defined(STM32F4) || defined(STM32U5) || defined(STM32U5xx) || defined(STM32U585xx) || defined(STM32U585XX) || defined(ARDUINO_UNO_Q) || defined(CONFIG_BOARD_ARDUINO_UNO_Q) || defined(CONFIG_SOC_STM32U585XX) || defined(STM32G0) || defined(STM32G0xx)
#include "platforms/arm/stm32/fastled_arm_stm32.h"  // ok platform headers
#elif defined(__SAMD21G18A__) || defined(__SAMD21J18A__) || defined(__SAMD21E17A__) || defined(__SAMD21E18A__)
#include "platforms/arm/d21/fastled_arm_d21.h"  // ok platform headers
#elif defined(__SAMD51G19A__) || defined(__SAMD51J19A__) || defined(__SAME51J19A__) || defined(__SAMD51P19A__) || defined(__SAMD51P20A__)
#include "platforms/arm/d51/fastled_arm_d51.h"  // ok platform headers
#elif defined(FL_IS_SAME53)
#include "platforms/arm/same53/fastled_arm_same53.h"  // ok platform headers
#elif defined(PICO_RP2350) || defined(ARDUINO_ARCH_RP2350)
// RP2350 (Raspberry Pi Pico 2)
#include "platforms/arm/rp/rp2350/fastled_arm_rp2350.h"  // ok platform headers
#elif defined(ARDUINO_ARCH_RP2040) || defined(PICO_RP2040)
// RP2040 (Raspberry Pi Pico etc)
#include "platforms/arm/rp/rp2040/fastled_arm_rp2040.h"  // ok platform headers
#elif defined(ESP8266)
#include "platforms/esp/8266/fastled_esp8266.h"  // ok platform headers
#elif defined(FL_IS_ESP32)
#include "platforms/esp/32/core/fastled_esp32.h"  // ok platform headers
#elif defined(FL_IS_WCH)
#include "platforms/wch/fastled_wch_ch32.h"  // ok platform headers
#elif defined(ARDUINO_ARCH_CI13XX)
#include "platforms/ci13xx/fastled_ci13xx.h"  // ok platform headers
#elif defined(ARDUINO_ARCH_APOLLO3)
#include "platforms/apollo3/fastled_apollo3.h"  // ok platform headers
#elif defined(ARDUINO_ARCH_RENESAS) || defined(ARDUINO_ARCH_RENESAS_UNO) || defined(ARDUINO_ARCH_RENESAS_PORTENTA)
#include "platforms/arm/renesas/fastled_arm_renesas.h"  // ok platform headers
#elif defined(ARDUINO_GIGA) || defined(ARDUINO_GIGA_M7)
#include "platforms/arm/giga/fastled_arm_giga.h"  // ok platform headers
#elif defined(ARDUINO_ARCH_SILABS)
// Silicon Labs MGM240 (EFR32MG24 SoC) - Arduino Nano Matter, SparkFun Thing Plus Matter
// Also supports Seeed Xiao MG24 Sense and other EFR32MG24-based boards
#include "platforms/arm/mgm240/fastled_arm_mgm240.h"  // ok platform headers
#elif defined(__x86_64__) || defined(FASTLED_STUB_IMPL)

// stub platform for testing (on cpu)
#include "platforms/stub/fastled_stub.h"  // ok platform headers
#elif defined(__AVR__) || defined(__AVR_ATmega4809__)
// AVR platforms
#include "platforms/avr/fastled_avr.h"  // ok platform headers
#else
#error "This platform isn't recognized by FastLED... yet.  See comments in FastLED/led_sysdefs.h for options."
#endif
