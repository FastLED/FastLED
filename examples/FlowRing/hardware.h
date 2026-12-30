#pragma once

// FlowRing hardware settings. Override individual values with -D flags or
// #defines above the hardware.h include in FlowRing.ino. Use GPIO numbers.
// See README.md for wiring, power, build and checkout instructions.
#ifndef FLOWRING_KITCHEN
#if defined(ARDUINO_XIAO_ESP32C6)
#define FLOWRING_KITCHEN 1
#else
#define FLOWRING_KITCHEN 0
#endif
#endif

#if FLOWRING_KITCHEN
// XIAO ESP32-C6 silk labels are NOT the GPIO numbers.
#ifndef PIN_DATA
#define PIN_DATA 21 // D3: WS2812B DIN
#endif
#ifndef FLOWRING_PIR_PIN
#define FLOWRING_PIR_PIN 18 // D10: motion sensor OUT (active high)
#endif
#ifndef FLOWRING_I2S_WS
#define FLOWRING_I2S_WS 22 // D4: word select / LRCLK
#endif
#ifndef FLOWRING_I2S_BCLK
#define FLOWRING_I2S_BCLK 23 // D5: bit clock / SCK
#endif
#ifndef FLOWRING_I2S_SD
#define FLOWRING_I2S_SD 19 // D8: microphone data OUT -> MCU IN
#endif
#ifndef FLOWRING_MIC_RIGHT
#define FLOWRING_MIC_RIGHT 1 // INMP441 L/R: 3V3 = 1, GND = 0
#endif
#else
#ifndef PIN_DATA
#define PIN_DATA FL_PIN_CLOCKLESS_1
#endif
#endif

// Opt in only on an OTA-partitioned board provisioned for FastLED Link.
#ifndef FLOWRING_LINK
#define FLOWRING_LINK 0
#endif

#if FLOWRING_LINK && !FLOWRING_KITCHEN
#error "Link updates require FLOWRING_KITCHEN=1."
#endif
#ifndef FLOWRING_EXTERNAL_ANTENNA
#define FLOWRING_EXTERNAL_ANTENNA 0 // XIAO: set to 1 only with an antenna attached
#endif

#ifndef FLOWRING_CHECK
#define FLOWRING_CHECK 0 // 1: blink four red pixels instead of rendering moods
#endif
#if FLOWRING_CHECK && !FLOWRING_KITCHEN
#error "For the four-pixel test, enable FLOWRING_KITCHEN=1 and check your GPIO assignments."
#endif
