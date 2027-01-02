# FastLED - The Universal LED Library for Embedded and Arduino

**Transform any microcontroller into an LED powerhouse.**

Drive **30,000+ LEDs** on high-end devices • **Sub-$1 compatibility** on tiny chips • **Background rendering** for responsive apps • **Nearly every LED chipset supported** • [**#2 most popular Arduino library**](https://docs.arduino.cc/libraries/)

[![Arduino's 2nd Most Popular Library](https://www.ardu-badge.com/badge/FastLED.svg)](https://www.ardu-badge.com/FastLED) [![Smoke Build](https://github.com/FastLED/FastLED/workflows/build/badge.svg)](https://github.com/FastLED/FastLED/actions/workflows/build.yml) [![Project Tracker](https://img.shields.io/badge/Project-Tracker-blue?logo=github)](https://github.com/orgs/FastLED/projects/1)

[![Unit Tests (Linux)](https://github.com/FastLED/FastLED/actions/workflows/unit_test_linux.yml/badge.svg?event=push)](https://github.com/FastLED/FastLED/actions/workflows/unit_test_linux.yml) [![Unit Tests (macOS)](https://github.com/FastLED/FastLED/actions/workflows/unit_test_macos.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/unit_test_macos.yml)

[![Nightly Examples (Linux)](https://github.com/FastLED/FastLED/actions/workflows/nightly-examples.yml/badge.svg)](https://github.com/FastLED/FastLED/actions/workflows/nightly-examples.yml) [![Compile Tests (macOS)](https://github.com/FastLED/FastLED/actions/workflows/example_test_macos.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/example_test_macos.yml)

[![Documentation](https://img.shields.io/badge/Docs-Doxygen-blue.svg)](https://fastled.github.io/dox/) [![Community](https://img.shields.io/badge/reddit-/r/FastLED-orange.svg?logo=reddit)](https://www.reddit.com/r/FastLED/)


## ⚡ Get Blinking in 30 Seconds

```cpp
#include <FastLED.h>
#define NUM_LEDS 60
CRGB leds[NUM_LEDS];

void setup() { 
  FastLED.addLeds<WS2812, 6>(leds, NUM_LEDS); 
}

void loop() {
  leds[0] = CRGB::Red; FastLED.show(); delay(500);
  leds[0] = CRGB::Blue; FastLED.show(); delay(500);
}
```

**✅ Works on Arduino, ESP32, Teensy, Raspberry Pi, and 50+ other platforms**

## 📖 Just Getting Started?

**[See our Cookbook for tutorials and walkthroughs →](cookbook/README.md)**

The FastLED Cookbook provides practical guides, step-by-step examples, and copy-paste recipes to help you create stunning LED effects - from your first blink to advanced animations.

## 🚀 Why FastLED?

| **Massive Scale** | **Tiny Footprint** | **Background Rendering** | **Universal** |
|-------------------|---------------------|--------------------------|---------------|
| Drive 30,000 LEDs on Teensy 4.1 | Runs on $0.50 ATtiny chips | ESP32/Teensy render while you code | Works on 50+ platforms |
| 50 parallel strips on Teensy | <2KB on Arduino Uno | Never miss user input | Nearly every LED chipset |

**🎯 Performance**: Zero-cost global brightness • High-performance 8-bit math, memory efficient on platforms that need it.
**🔧 Developer Experience**: Quick platform switching • Extensive examples • Active community support

## 📂 Source Code Directory Structure

FastLED's codebase is organized into several major areas. Each directory contains a README with detailed documentation:

| **Path** | **Description** |
|----------|-----------------|
| [src/README.md](src/README.md) | Overview of the FastLED source tree including public headers, core foundation, effects, platforms, sensors, and third-party integrations |
| [src/fl/README.md](src/fl/README.md) | FastLED core library (`fl::`) providing cross-platform STL-like containers, graphics primitives, math, async, JSON, and I/O utilities |
| [src/fx/README.md](src/fx/README.md) | FX library with 1D/2D effects, video playback, composition utilities, and links to effect subdirectories |
| [src/platforms/readme.md](src/platforms/readme.md) | Platform directory overview with backend selection guide, controller types, board-specific documentation, and links to all platform subdirectories |

## Table of Contents

- [🎵 Audio Reactive LEDs](#-audio-reactive-leds)
- [⏱️ Async Tasks Instead of delay()](#-async-tasks-instead-of-delay)
- [🆕 Latest Feature](#-latest-feature)
- [⭐ Community Growth](#-community-growth)
- [🆕 Latest Features](#-latest-features)
- [🌍 Platform Support](#-platform-support)
- [📦 Installation](#-installation)
- [📚 Documentation & Support](#-documentation--support)
- [🎮 Advanced Features](#-advanced-features)
- [🤝 Contributing](#-contributing)

📊 <strong>Detailed Build Status</strong>

The **Smoke Build** badge above tracks `build.yml`, which compiles a small
default example set across a subset of boards. Every per-board build badge
below proves compile coverage only; it does not validate hardware or timing.
The QEMU and AVR8JS badges are the explicitly labelled emulation exceptions.
Most per-board workflows compile that board's full example sweep, while a
narrower set is called out next to the affected badge. A per-board badge can
therefore be red while the smoke badge is green.

## Emulation Tests

**ESP32 (QEMU):** [![ESP32-DEV QEMU Test](https://github.com/FastLED/FastLED/actions/workflows/qemu_esp32dev_test.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/qemu_esp32dev_test.yml) [![ESP32-C3 QEMU Test](https://github.com/FastLED/FastLED/actions/workflows/qemu_esp32c3_test.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/qemu_esp32c3_test.yml) [![ESP32-S3 QEMU Test](https://github.com/FastLED/FastLED/actions/workflows/qemu_esp32s3_test.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/qemu_esp32s3_test.yml)

**AVR (AVR8JS):** [![uno AVR8JS Test](https://github.com/FastLED/FastLED/actions/workflows/avr8js_uno_test.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/avr8js_uno_test.yml)

### Arduino Family
**Core Boards:** [![uno](https://github.com/FastLED/FastLED/actions/workflows/build_uno.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_uno.yml) [![atmega8a](https://github.com/FastLED/FastLED/actions/workflows/build_atmega8a.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_atmega8a.yml) [![nano_every](https://github.com/FastLED/FastLED/actions/workflows/build_nano_every.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_nano_every.yml) [![uno_r4_wifi](https://github.com/FastLED/FastLED/actions/workflows/build_uno_r4_wifif.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_uno_r4_wifif.yml) [![atmega32u4_leonardo](https://github.com/FastLED/FastLED/actions/workflows/build_yun.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_yun.yml)

### Microchip SAM Family

**SAM3X (Arduino core):** [![sam3x8e_arduino_due](https://github.com/FastLED/FastLED/actions/workflows/build_due.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_due.yml) [![sam3x8e_digix](https://github.com/FastLED/FastLED/actions/workflows/build_digix.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_digix.yml)

**SAMD (Adafruit core unless noted):** [![samd21_adafruit_feather_m0](https://github.com/FastLED/FastLED/actions/workflows/build_samd21.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_samd21.yml) [![samd21_zeroUSB](https://github.com/FastLED/FastLED/actions/workflows/build_samd21_zero.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_samd21_zero.yml) [![samd51j_adafruit_feather_m4](https://github.com/FastLED/FastLED/actions/workflows/build_samd51j.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_samd51j.yml) [![samd51p_adafruit_grand_central_m4](https://github.com/FastLED/FastLED/actions/workflows/build_samd51p.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_samd51p.yml) [![samd51j_adafruit_metro_m4](https://github.com/FastLED/FastLED/actions/workflows/build_metro_m4.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_metro_m4.yml)

*The Arduino Zero badge uses upstream ArduinoCore-samd. The other SAMD badges use Adafruit's fork, which supplies SAMD51 support.*

**SAME53 (Teknic core):** [![same53_teknic_clearcore](https://github.com/FastLED/FastLED/actions/workflows/build_clearcore.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_clearcore.yml)

*ClearCore deliberately compiles Blink only against the pinned Teknic Arduino core.*

**ATtiny Series:** [![attiny85](https://github.com/FastLED/FastLED/actions/workflows/build_attiny85.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_attiny85.yml) [![attiny88](https://github.com/FastLED/FastLED/actions/workflows/build_attiny88.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_attiny88.yml) [![attiny1604](https://github.com/FastLED/FastLED/actions/workflows/build_attiny1604.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_attiny1604.yml) [![attiny1616](https://github.com/FastLED/FastLED/actions/workflows/build_attiny1616.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_attiny1616.yml) [![attiny4313](https://github.com/FastLED/FastLED/actions/workflows/build_attiny4313.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_attiny4313.yml)

*ATtiny4313 has limited memory, so its workflow compiles only WS2812 Blink and APA102 examples.*

### Teensy Series
**Standard Models:** [![teensy30](https://github.com/FastLED/FastLED/actions/workflows/build_teensy30.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy30.yml) [![teensy31](https://github.com/FastLED/FastLED/actions/workflows/build_teensy31.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy31.yml) [![teensy32](https://github.com/FastLED/FastLED/actions/workflows/build_teensy32.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy32.yml) [![teensy35](https://github.com/FastLED/FastLED/actions/workflows/build_teensy35.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy35.yml) [![teensy36](https://github.com/FastLED/FastLED/actions/workflows/build_teensy36.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy36.yml) [![teensyLC](https://github.com/FastLED/FastLED/actions/workflows/build_teensyLC.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensyLC.yml) [![teensy40](https://github.com/FastLED/FastLED/actions/workflows/build_teensy40.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy40.yml) [![teensy41](https://github.com/FastLED/FastLED/actions/workflows/build_teensy41.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy41.yml)

**Special Features:** [![teensy_octoWS2811](https://github.com/FastLED/FastLED/actions/workflows/build_teensy_octo.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy_octo.yml) [![teensy41 ObjectFLED](https://github.com/FastLED/FastLED/actions/workflows/build_teensy41_ofled.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_teensy41_ofled.yml)

### NRF52 (Nordic)
[![nrf52840_sense](https://github.com/FastLED/FastLED/actions/workflows/build_adafruit_feather_nrf52840_sense.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_adafruit_feather_nrf52840_sense.yml) [![nordicnrf52_dk](https://github.com/FastLED/FastLED/actions/workflows/build_nrf52840_dk.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_nrf52840_dk.yml) [![adafruit_xiaoblesense](https://github.com/FastLED/FastLED/actions/workflows/build_adafruit_xiaoblesense.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_adafruit_xiaoblesense.yml) [![nrf52_xiaoblesense](https://github.com/FastLED/FastLED/actions/workflows/build_nrf52_xiaoblesense.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_nrf52_xiaoblesense.yml) [![nrf52840_supermini](https://github.com/FastLED/FastLED/actions/workflows/build_nrf52840_supermini.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_nrf52840_supermini.yml)

*Core coverage: all five badges use Adafruit's nRF52 core. Both Xiao variants and the DK/SuperMini workflows compile against the pinned `nrf52840_dk_adafruit` BSP target recorded in `ci/boards.py`; they do not cover Arduino's mbed core.*

### Apollo3 (Ambiq)
[![apollo3_red](https://github.com/FastLED/FastLED/actions/workflows/build_apollo3_red.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_apollo3_red.yml) [![apollo3_thing_explorable](https://github.com/FastLED/FastLED/actions/workflows/build_apollo3_thing_explorable.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_apollo3_thing_explorable.yml)

*Beta support added in 3.10.2

### STM32 (STMicroelectronics)
[![stm32f103c8_bluepill](https://github.com/FastLED/FastLED/actions/workflows/build_bluepill.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_bluepill.yml) [![stm32f411ce_blackpill](https://github.com/FastLED/FastLED/actions/workflows/build_blackpill_stm32f4.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_blackpill_stm32f4.yml) [![stm32f103cb_maplemini](https://github.com/FastLED/FastLED/actions/workflows/build_maple_map.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_maple_map.yml) [![stm32f103tb_tinystm](https://github.com/FastLED/FastLED/actions/workflows/build_stm103tb.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_stm103tb.yml) [![nucleo_f429zi](https://github.com/FastLED/FastLED/actions/workflows/build_nucleo_f429zi.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_nucleo_f429zi.yml) [![nucleo_f439zi](https://github.com/FastLED/FastLED/actions/workflows/build_nucleo_f439zi.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_nucleo_f439zi.yml) [![stm32h747xi_giga](https://github.com/FastLED/FastLED/actions/workflows/build_giga_r1.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_giga_r1.yml) [![arduino_uno_q](https://github.com/FastLED/FastLED/actions/workflows/build_arduino_uno_q.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_arduino_uno_q.yml) [![arduino_uno_q_zephyr](https://github.com/FastLED/FastLED/actions/workflows/build_arduino_uno_q_zephyr.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_arduino_uno_q_zephyr.yml)

*Core coverage: these `ststm32` builds use STM32duino except the explicitly configured Maple-compatible target; Arduino GIGA uses its mbed core. The UNO Q badge is an STM32duino compile proxy, as documented in `ci/boards.py`.*

### NXP LPC (Cortex-M0+)
[![lpc804](https://github.com/FastLED/FastLED/actions/workflows/build_lpc804.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_lpc804.yml) [![lpc845](https://github.com/FastLED/FastLED/actions/workflows/build_lpc845.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_lpc845.yml) [![lpc845brk](https://github.com/FastLED/FastLED/actions/workflows/build_lpc845brk.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_lpc845brk.yml) [![lpcxpresso804](https://github.com/FastLED/FastLED/actions/workflows/build_lpcxpresso804.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_lpcxpresso804.yml) [![lpcxpresso845max](https://github.com/FastLED/FastLED/actions/workflows/build_lpcxpresso845max.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_lpcxpresso845max.yml)

*LPC804 and LPCXpresso804 are currently failing on master. These builds had no
badge before, so the breakage was not visible from this page.

### Silicon Labs (SiLabs)
[![ThingPlusMatter_mgm240s](https://github.com/FastLED/FastLED/actions/workflows/build_mgm240s_thingplusmatter.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_mgm240s_thingplusmatter.yml)

*MGM240 (EFR32MG24) support for Arduino Nano Matter, SparkFun Thing Plus Matter, and Seeed Xiao MG24 Sense boards

### Raspberry Pi Pico
[![rp2040](https://github.com/FastLED/FastLED/actions/workflows/build_rp2040.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_rp2040.yml) [![rp2350](https://github.com/FastLED/FastLED/actions/workflows/build_rp2350.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_rp2350.yml) [![rp2350B SparkfunXRP](https://github.com/FastLED/FastLED/actions/workflows/build_rp2350B.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_rp2350B.yml)

*All three badges use Earle Philhower's Arduino-Pico core; none exercises Arduino's Mbed OS RP2040 core.*

### ESP32 (Espressif)
**ESP8266:** [![esp32-8266](https://github.com/FastLED/FastLED/actions/workflows/build_esp8266.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp8266.yml)

**ESP32 Classic:** [![esp32dev](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev.yml) [![esp32wroom](https://github.com/FastLED/FastLED/actions/workflows/build_esp32wroom.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32wroom.yml)

**ESP32 S-Series:** [![esp32s2](https://github.com/FastLED/FastLED/actions/workflows/build_esp32s2.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32s2.yml) [![esp32s3](https://github.com/FastLED/FastLED/actions/workflows/build_esp32s3.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32s3.yml)

**ESP32 C-Series:** [![esp32c2](https://github.com/FastLED/FastLED/actions/workflows/build_esp32c2.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32c2.yml) [![esp32c3](https://github.com/FastLED/FastLED/actions/workflows/build_esp32c3.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32c3.yml) [![esp32c5](https://github.com/FastLED/FastLED/actions/workflows/build_esp32c5.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32c5.yml) [![esp32c6](https://github.com/FastLED/FastLED/actions/workflows/build_esp32c6.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32c6.yml)

**ESP32 Advanced:** [![esp32h2](https://github.com/FastLED/FastLED/actions/workflows/build_esp32h2.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32h2.yml) [![esp32p4](https://github.com/FastLED/FastLED/actions/workflows/build_esp32p4.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32p4.yml)

**RGBW:** [![rgbw](https://github.com/FastLED/FastLED/actions/workflows/build_rgbw.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_rgbw.yml)

**Special Features:** [![esp32_i2s_ws2812](https://github.com/FastLED/FastLED/actions/workflows/build_esp32_i2s_ws2812.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32_i2s_ws2812.yml) [![esp32 extra libs](https://github.com/FastLED/FastLED/actions/workflows/build_esp_extra_libs.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp_extra_libs.yml) [![esp32dev_namespace](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_namespace.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_namespace.yml)

**IDF Variants:** [![esp32dev_idf4.4](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_idf4.4.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_idf4.4.yml) [![esp32dev_idf5_component](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_idf5_component.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_idf5_component.yml) [![esp32dev_idf6](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_idf6.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_idf6.yml)

**Bare IDF:** [![bare_idf](https://github.com/FastLED/FastLED/actions/workflows/build_bare_idf.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_bare_idf.yml)

**Legacy:** [![esp32dev-idf3.3-lts](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_idf3.3.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_esp32dev_idf3.3.yml)

*ESP32-C2 support was added in 3.9.10. See the [Espressif compatibility evaluation](https://github.com/espressif/arduino-esp32/blob/gh-pages/LIBRARIES_TEST.md).*

### Specialty Platforms
**x86:** [![linux_native](https://github.com/FastLED/FastLED/actions/workflows/build_linux.yml/badge.svg?event=push)](https://github.com/FastLED/FastLED/actions/workflows/build_linux.yml)

**WebAssembly:** [![wasm](https://github.com/FastLED/FastLED/actions/workflows/build_wasm.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_wasm.yml) [![wasm_compile_test](https://github.com/FastLED/FastLED/actions/workflows/build_wasm_compilers.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_wasm_compilers.yml)

### Library Size Validation
**STM32:** [![check_bluepill_size](https://github.com/FastLED/FastLED/actions/workflows/check_bluepill_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_bluepill_size.yml)

**Core Platforms:** [![attiny85_binary_size](https://github.com/FastLED/FastLED/actions/workflows/check_attiny85.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_attiny85.yml) [![uno_binary_size](https://github.com/FastLED/FastLED/actions/workflows/check_uno_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_uno_size.yml) [![esp32dev_binary_size](https://github.com/FastLED/FastLED/actions/workflows/check_esp32_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_esp32_size.yml)

**Teensy Platforms:** [![check_teensylc_size](https://github.com/FastLED/FastLED/actions/workflows/check_teensylc_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_teensylc_size.yml) [![check_teensy30_size](https://github.com/FastLED/FastLED/actions/workflows/check_teensy30_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_teensy30_size.yml) [![check_teensy31_size](https://github.com/FastLED/FastLED/actions/workflows/check_teensy31_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_teensy31_size.yml) [![check_teensy32_size](https://github.com/FastLED/FastLED/actions/workflows/check_teensy32_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_teensy32_size.yml) [![check_teensy35_size](https://github.com/FastLED/FastLED/actions/workflows/check_teensy35_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_teensy35_size.yml) [![check_teensy36_size](https://github.com/FastLED/FastLED/actions/workflows/check_teensy36_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_teensy36_size.yml) [![teensy41_binary_size](https://github.com/FastLED/FastLED/actions/workflows/check_teensy41_size.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/check_teensy41_size.yml)



### Quality Gates
[![arduino_library_lint](https://github.com/FastLED/FastLED/actions/workflows/arduino_library_lint.yml/badge.svg?event=push)](https://github.com/FastLED/FastLED/actions/workflows/arduino_library_lint.yml) [![iwyu](https://github.com/FastLED/FastLED/actions/workflows/iwyu.yml/badge.svg?event=push)](https://github.com/FastLED/FastLED/actions/workflows/iwyu.yml) [![bloat_regression_esp32s3](https://github.com/FastLED/FastLED/actions/workflows/bloat_regression_esp32s3.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/bloat_regression_esp32s3.yml)

### Header Compilation Performance

[![Header Compilation Performance](https://github.com/FastLED/FastLED/actions/workflows/header-perf.yml/badge.svg?event=push)](https://github.com/FastLED/FastLED/actions/workflows/header-perf.yml)

Tracks compilation speed and performance of FastLED header files across different platforms.

## 🤖 AI-Driven Driver Development

FastLED includes an automated research and validation framework for developing hardware drivers using real devices. An AI agent edits code, flashes firmware, and uses an RX device to score LED signal accuracy against expected timings — iterating until the driver works.

```bash
#!/usr/bin/env bash

PROMPT="Use the auto research framework to implement I2S driver for esp32dev
on the attached device. Don't stop until it works."

# solder pin 1 to pin 2 on esp32dev, then attach it to the computer through the USB port.
git clone https://github.com/fastled/fastled
cd fastled

claude --dangerously-skip-permissions -m "$PROMPT"

# now get a cup of coffee and come back in an hour
```

This works because FastLED's drivers are split into two layers: a **platform-neutral channel driver** (waveform generation, buffering, scheduling) that can be unit tested in isolation, and a thin **platform-specific peripheral layer** (ESP32 RMT, PARLIO, I2S, LCD_CAM) that just transmits the bitstream. The AI agent is effective because most complex logic lives in the testable layer, while the hardware-specific code is small enough to reason about at the datasheet level.

## ⭐ Community Growth

<a href="https://star-history.dera.page/#fastled/fastled&Date">
 <picture>
   <source media="(prefers-color-scheme: dark)" srcset="https://star-history.dera.page/svg?repos=fastled/fastled&type=Date&theme=dark" />
   <source media="(prefers-color-scheme: light)" srcset="https://star-history.dera.page/svg?repos=fastled/fastled&type=Date" />
   <img alt="Star History Chart" src="https://star-history.dera.page/svg?repos=fastled/fastled&type=Date" />
 </picture>
</a>

## 🎵 Audio Reactive LEDs

**Turn sound into light with a fluent, callback-driven API.** Connect an I2S microphone, register callbacks for beats, bass, percussion, silence — and FastLED handles the rest. Audio is auto-pumped during `FastLED.show()`, so there's no manual update loop.

```cpp
#include "FastLED.h"

#define NUM_LEDS 60
CRGB leds[NUM_LEDS];
fl::shared_ptr<fl::AudioProcessor> audio;

void setup() {
    FastLED.addLeds<WS2812B, 2, GRB>(leds, NUM_LEDS);

    // One line: create mic + auto-pump task
    auto config = fl::AudioConfig::CreateInmp441(/*WS*/ 7, /*SD*/ 8, /*CLK*/ 4, fl::Right);
    audio = FastLED.add(config);

    // React to music
    audio->onBeat([] { fill_solid(leds, NUM_LEDS, CRGB::White); });
    audio->onBass([](float level) {
        fill_solid(leds, NUM_LEDS, CHSV(level * 160, 255, 255));
    });
    audio->onSilenceStart([] { fill_solid(leds, NUM_LEDS, CRGB::Black); });
}

void loop() {
    fadeToBlackBy(leds, NUM_LEDS, 20);
    FastLED.show();  // Audio is auto-pumped here
}
```

> **Platforms**: ESP32 (I2S / PDM) and Teensy. Code compiles on all platforms — callbacks are simply inert where hardware isn't available.

**More examples & full API reference**: [src/fl/audio/README.md](src/fl/audio/README.md)

## 🔌 Using FastLED as a pure ESP-IDF component

FastLED no longer requires the Arduino core. Add it as a normal IDF component and
drive it from `app_main()`:

```cmake
# CMakeLists.txt
set(EXTRA_COMPONENT_DIRS path/to/FastLED)
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(blink)
```

```cpp
// main/main.cpp - no Arduino.h, no .ino
#include <FastLED.h>

static CRGB leds[8];

extern "C" void app_main(void) {
    FastLED.addLeds<WS2812, 2, GRB>(leds, 8);
    fill_solid(leds, 8, CRGB::Red);
    FastLED.show();
}
```

On ESP32 the shared Arduino wrapper (`src/fl/system/arduino.h`) is skipped entirely:
it never includes `Arduino.h` there, so in a build without an Arduino component a
direct `#include <Arduino.h>` fails because the header is absent. `FL_NO_ARDUINO` is
the guard for the other platforms that do use that wrapper. To catch regressions
before a user hits them, `ci/bare_idf_probe.py` compiles every unity translation unit
with all `-DARDUINO*` defines and the Arduino include directories stripped. A working
reference project lives in [`ci/idf_app/`](ci/idf_app/), which CI configures,
compiles, links and asserts a `.bin` for on every push.

**Tested matrix** (each cell links a firmware image; see the `bare_idf` workflow):

| IDF | esp32 | esp32s3 | esp32c3 | esp32c6 | esp32p4 |
|---|---|---|---|---|---|
| 4.4 | ✅ | ✅ | | | |
| 5.1 | ✅ | ✅ | | | |
| 5.5 | ✅ | ✅ | ✅ | ✅ | ✅ |
| 6.0 | ✅ | ✅ | ✅ | ✅ | ✅ |

Notes:

- **ESP8266 is not an ESP-IDF chip.** It runs the Arduino core (or the legacy
  ESP8266 RTOS SDK), so it stays on the Arduino path and is not part of this matrix.
- **IDF 3.x** is not covered: it is end-of-life, defaults to the GNU Make build and
  only ships the RMT4 driver. Its only consumer is the Arduino 1.0.x core, which the
  `esp32dev_idf3.3` job already builds.

## ⏱️ Async Tasks Instead of delay()

**Run several independent animations, sensor reads, and network polls out of one `loop()` — no blocking, no hand-rolled `millis()` bookkeeping.** Each task is a small callback with its own schedule. `fl::task::run()` executes whichever tasks are due and returns. Adding a feature means adding a task, not rethreading the timing of everything already there.

```cpp
#include <FastLED.h>
#include "fl/task/task.h"

#define NUM_LEDS 60
CRGB leds[NUM_LEDS];

void setup() {
    FastLED.addLeds<WS2812, 6>(leds, NUM_LEDS);

    // Two blinkers on independent schedules
    fl::task::every_ms(700).then([] {
        static bool on = false;
        on = !on;
        leds[0] = on ? CRGB::Red : CRGB::Black;
    });

    fl::task::every_ms(400).then([] {
        static bool on = false;
        on = !on;
        leds[1] = on ? CRGB::Blue : CRGB::Black;
    });

    // One task owns the hardware push
    fl::task::at_framerate(60).then([] { FastLED.show(); });
}

void loop() {
    fl::task::run();  // run whatever is due, then return
}
```

> **Platforms**: the scheduler runs everywhere, down to AVR. Coroutines and `await()` — for sequential async like "fetch, wait for the reply, then apply it" — need an RTOS-capable target (ESP32, Teensy 4.x, host/WASM builds).

**More examples & full API reference**: [src/fl/task/README.md](src/fl/task/README.md)

## 🆕 Latest Features

## **FastLED 3.10.4: Runtime Driver Control**

**Dynamically control LED hardware drivers at runtime** through the familiar `FastLED` API. Switch between RMT, SPI, and PARLIO drivers without recompiling - perfect for debugging, optimization, and adapting to runtime conditions.

> **Platform Support**: API is available on all platforms for code compatibility. Full functionality (multi-driver switching) is **ESP32-only**. Non-ESP32 platforms have safe no-op implementations.

```cpp
// Force RMT driver exclusively (disables SPI, PARLIO, and future drivers).
// Typed fl::Bus form — fl::Bus::RTM would be a compile error.
FastLED.setExclusiveDriver(fl::Bus::RMT);

// Or selectively enable/disable
FastLED.setDriverEnabled("SPI", false);    // Disable SPI
FastLED.setDriverEnabled("PARLIO", true);  // Enable PARLIO

// Query driver state
if (FastLED.isDriverEnabled("RMT")) {
    Serial.println("RMT driver is active");
}

// Inspect all registered drivers
auto drivers = FastLED.getDriverInfo();
for (const auto& driver : drivers) {
    FL_WARN(driver.name << ": priority=" << driver.priority
            << " enabled=" << (driver.enabled ? "YES" : "NO"));
}
```

**Key Features**:
- 🎛️ **Runtime switching** - Change drivers on-the-fly without recompiling
- 🔍 **Driver inspection** - Query available drivers, priorities, and states
- 🔮 **Forward-compatible** - `setExclusiveDriver()` automatically handles future drivers
- ⚡ **Immediate effect** - Changes apply on next `FastLED.show()` call
- 🔄 **Automatic fallback** - If a driver fails, automatically tries next priority

**Use Cases**:
- Debug driver-specific issues by isolating to one driver
- Optimize for Wi-Fi performance (RMT handles interrupts better)
- Dynamically switch based on runtime conditions (Wi-Fi status, power modes)
- Test new drivers without code changes

**Documentation**: [ESP32 Runtime Driver Control](#%EF%B8%8F-runtime-driver-control) • [Release Notes](release_notes.md#new-runtime-driver-control-via-fastled-api-esp32) • [Example: AutoResearch.ino](examples/AutoResearch/AutoResearch.ino)

## **FastLED 3.10.3: UCS7604 RGBW Chipset Support (BETA)**

**New 16-bit RGBW LED chipset support** for ARM M0/M0+ platforms (SAMD21/SAMD51). The UCS7604 is a high-resolution 4-channel LED driver with configurable bit depth (8/12/14/16-bit) and dual data rates (800kHz/1.6MHz).

```cpp
FastLED.addLeds<UCS7604, DATA_PIN, GRB>(leds, NUM_LEDS);  // 16-bit mode, 800kHz
```

**⚠️ Beta Status**: Currently ARM M0/M0+ only. Hardware validation ongoing. See [examples/UCS7604_Basic](examples/UCS7604_Basic/UCS7604_Basic.ino) for usage.

## **FastLED 3.10.3: ESP32-P4 RGB LCD Driver (EXPERIMENTAL)**

**Hardware-accelerated parallel LED output for ESP32-P4** using the dedicated RGB LCD peripheral. Drive up to 16 WS2812 LED strips simultaneously with DMA-backed, zero-CPU-overhead transmission.

```cpp
// Enable RGB LCD driver in platformio.ini
build_flags = -DFASTLED_ESP32_LCD_RGB=1

// Use GPIO39-54 (safe range for ESP32-P4)
FastLED.addLeds<WS2812, 39, GRB>(leds[0], NUM_LEDS);
FastLED.addLeds<WS2812, 40, GRB>(leds[1], NUM_LEDS);
// ... up to 16 parallel strips
```

**Key Features**:
- 🚀 **Up to 16 parallel strips** - Hardware-timed output with nanosecond precision
- ⚡ **Zero CPU overhead** - DMA-driven frame buffer transmission
- 🔒 **GPIO safety** - Automatic validation prevents boot failures from strapping pins
- 💾 **PSRAM support** - Automatic frame buffer allocation for large installations
- 🔄 **Async operation** - Non-blocking updates via VSYNC interrupt callbacks

**⚠️ Experimental Status**: Code complete and passes all reviews, but **untested on hardware** (ESP32-P4 boards limited availability). Community testing welcome!

**Documentation**: [RGB LCD Research](src/platforms/esp/32/drivers/lcd_cam/RGB_LCD_RESEARCH.md) • [Migration Guide](src/platforms/esp/32/drivers/lcd_cam/LCD_I80_vs_RGB_MIGRATION_GUIDE.md) • [Release Notes](src/platforms/esp/32/drivers/lcd_cam/LCD_RGB_RELEASE_NOTES.md) • [Example Code](examples/SpecialDrivers/ESP/LCD_RGB/)

## **FastLED 3.10.2: Corkscrew Mapping**

See [examples/FestivalStick/FestivalStick.ino](examples/FestivalStick/FestivalStick.ino)

https://github.com/user-attachments/assets/19af4b54-c189-482b-b13b-2d7f73efa4e0

### **FastLED 3.10.0: Animartrix Out of Beta**
Advanced animation framework for complex LED visualizations and effects.

[![FastLED Animartrix Demo](https://fastled.github.io/assets/fastled_3_10_animartrix.jpg)](https://fastled.github.io/assets/fastled_3_10_animartrix.mp4)

### **FastLED 3.9.16: WaveFx / Multi Layer Compositing**
Multi-layer compositing & time-based animation control for tech-artists.


https://github.com/user-attachments/assets/ff8e0432-3e0d-47cc-a444-82ce27f562af

| **3.9.13** | **3.9.10** | **3.9.8** | **3.9.2** |
|------------|------------|-----------|-----------|
| [**HD107 Turbo**](#new-in-3913-hd107-turbo-40mhz-led-support)<br/>40MHz LED support | [**ESP32 SPI**](#new-in-3910-super-stable-ws2812-spi-driver-for-esp32)<br/>Super stable WS2812 driver | [**Massive Teensy**](#new-in-398---massive-teensy-41--40-ws2812-led-output)<br/>50 parallel pins on 4.1 | [**WS2812 Overclock**](#new-in-392---overclocking-of-ws2812)<br/>Up to 70% speed boost |

| **3.7.7** | **More Features** |
|-----------|-------------------|
| [**RGBW Support**](#new-in-377---rgbw-led-strip-support)<br/>White channel LED strips | [📋 Full Changelog](https://github.com/FastLED/FastLED/releases)<br/>[📺 Demo Videos](https://zackees.github.io/fastled-wasm/) |

[**📺 Live Demos**](https://zackees.github.io/fastled-wasm/) • [**📋 Full Changelog**](https://github.com/FastLED/FastLED/releases)

<details>
<summary>📖 <strong>Detailed Feature Information</strong> (Click to expand)</summary>

## New in 3.10.3: ESP32-P4 RGB LCD Driver (Experimental)

**Hardware-accelerated parallel LED output for ESP32-P4** using the dedicated RGB LCD peripheral.

**What is RGB LCD?**

The RGB LCD peripheral on ESP32-P4 is designed for driving RGB parallel displays but has been repurposed for WS2812 LED control:
- **Parallel data bus**: Up to 16 data lines for simultaneous strip driving
- **Hardware timing**: Pixel clock (PCLK) generates precise timing pulses (1-40 MHz range)
- **DMA-driven**: Frame buffer mode with zero CPU overhead
- **Async callbacks**: VSYNC interrupt-driven synchronization

**Key Specifications**:
- **Max strips**: 16 parallel (GPIO39-54)
- **Encoding**: 4-pixel scheme (8 bytes/bit, 192 bytes/LED)
- **PCLK**: 3.2 MHz optimal for WS2812B
- **Memory**: ~33% higher than LCD_I80 (PSRAM recommended for >240 LEDs)
- **Platform**: ESP32-P4 only (RGB LCD peripheral exclusive to P4)

**Why Experimental?**
- ✅ Code complete and reviewed (passes `/code_review`)
- ✅ Timing calculations validated (WS2812B-compliant)
- ✅ Examples compile successfully
- ⚠️ **Untested on hardware** (ESP32-P4 boards limited availability)

**Documentation**:
- **Research**: [RGB_LCD_RESEARCH.md](src/platforms/esp/32/drivers/lcd_cam/RGB_LCD_RESEARCH.md) - GPIO constraints, timing analysis
- **Migration**: [LCD_I80_vs_RGB_MIGRATION_GUIDE.md](src/platforms/esp/32/drivers/lcd_cam/LCD_I80_vs_RGB_MIGRATION_GUIDE.md) - ESP32-S3 (I80) → ESP32-P4 (RGB)
- **Release Notes**: [LCD_RGB_RELEASE_NOTES.md](src/platforms/esp/32/drivers/lcd_cam/LCD_RGB_RELEASE_NOTES.md) - Feature announcement
- **Examples**: [LCD_RGB.ino](examples/SpecialDrivers/ESP/LCD_RGB/) - Basic 4-strip demo with safety warnings

**Comparison: LCD_I80 (S3) vs LCD_RGB (P4)**:

| Feature | LCD_I80 (S3) | LCD_RGB (P4) |
|---------|--------------|--------------|
| Platform | ESP32-S3 | ESP32-P4 only |
| Peripheral | LCD_CAM (I80 mode) | RGB LCD controller |
| Encoding | 6 bytes/bit | 8 bytes/bit |
| PCLK Range | 1-80 MHz | 1-40 MHz |
| GPIO Constraints | Flexible | GPIO39-54 only |
| Testing | Production-tested | Experimental |

**Community Testing Needed**: If you have ESP32-P4 hardware, please test and report results via GitHub issues!

## New in 3.10.2: Corkscrew Mapping

See [examples/FestivalStick/FestivalStick.ino](examples/FestivalStick/FestivalStick.ino)

https://github.com/user-attachments/assets/19af4b54-c189-482b-b13b-2d7f73efa4e0

## New in 3.10.0: Animartrix out of beta

[![FastLED 3.10 Animartrix](https://fastled.github.io/assets/fastled_3_10_animartrix.jpg)](https://fastled.github.io/assets/fastled_3_10_animartrix.mp4)


## New in 3.9.16: WaveFx / Multi Layer Compositing / Time-based animation control

Video:



https://github.com/user-attachments/assets/ff8e0432-3e0d-47cc-a444-82ce27f562af



#### Major release for tech-artists!

Lots of improvements in this release, read the full [change list here](https://github.com/FastLED/FastLED/releases/tag/3.9.16)

#### Links

  * This demo -> [FxWave2d](https://github.com/FastLED/FastLED/blob/master/examples/FxWave2d/FxWave2d.ino)
    * [Wave Simulation Library](https://github.com/FastLED/FastLED/blob/master/src/fl/math/wave/wave_simulation.h)
  * [FireCylinder](https://github.com/FastLED/FastLED/blob/master/examples/FireCylinder/FireCylinder.ino)
    * Wraps around so that (0,y) ~= (width-1,y)
  * [TimeAlpha](https://github.com/FastLED/FastLED/blob/master/src/fl/math/time_alpha.h)
    * Precision control of animations with time-based alpha transition.



## New in 3.9.13: HD107 "Turbo" 40Mhz LED Support

![image](https://github.com/user-attachments/assets/9684ab7d-2eaa-40df-a00d-0dff18098917)

HD107S strips use the APA102-compatible protocol at up to 40 MHz. Select them
with `HD107S` (or the equivalent `HD107` name):

```cpp
FastLED.addLeds<HD107S, DATA_PIN, CLOCK_PIN, RGB>(leds, NUM_LEDS);
```

## New in 3.9.12: WS2816 "HD" LED support

![image](https://github.com/user-attachments/assets/258ec44c-af82-44b7-ad7b-fac08daa9bcb)

## New in 3.9.10: Super Stable WS2812 SPI driver for ESP32

![image (2)](https://github.com/user-attachments/assets/b3c5801c-66df-40af-a6b8-bbd1520fbb36)

## New in 3.9.9: 16-way Yves I2S parallel driver for the ESP32-S3

![perpetualmaniac_an_led_display_in_a_room_lots_of_refaction_of_t_eb7c170a-7b2c-404a-b114-d33794b4954b](https://github.com/user-attachments/assets/982571fc-9b8d-4e58-93be-5bed76a0c53d)

*Note some users find that newer versions of the ESP32 Arduino core (3.10) don't work very well, but older versions do, see [issue 1903](https://github.com/FastLED/FastLED/issues/1903)

## New in 3.9.8 - Massive Teensy 4.1 & 4.0 WS2812 LED output

  * *Teensy 4.1: 50 parallel pins*
  * *Teensy 4.0: 42 parallel pins*

![New Project](https://github.com/user-attachments/assets/79dc2801-5161-4d5a-90a2-0126403e215f)




## New in 3.9.2 - Overclocking of WS2812
![image](https://github.com/user-attachments/assets/be98fbe6-0ec7-492d-8ed1-b7eb6c627e86)
Update: max overclock has been reported at +70%: https://www.reddit.com/r/FastLED/comments/1gkcb6m/fastled_FASTLED_OVERCLOCK_17/

### New in 3.7.7 - RGBW LED Strip Support

![image (1)](https://github.com/user-attachments/assets/d4892626-3dc6-4d6d-a740-49ddad495fa5)

</details>

## 🌍 Platform Support

### Platform Categories
| **Arduino Family** | **ESP32 Series** | **Teensy** | **ARM** | **Specialty** |
|--------------------|------------------|------------|---------|---------------|
| Uno, Nano, Mega<br/>Due, Giga R1, R4 | ESP32, S2, S3, C3<br/>C6, H2, P4 | 3.0, 3.1, 4.0, 4.1<br/>LC + OctoWS2811 | STM32, NRF52<br/>Apollo3, Silicon Labs | Raspberry Pi<br/>WASM, x86 |

**FastLED supports 50+ platforms!** From sub-$1 ATtiny chips to high-end Teensy 4.1 with 50 parallel outputs.

## 📦 Installation

### Quick Install Options

| **Arduino IDE** | **PlatformIO** | **Package Managers** |
|-----------------|----------------|----------------------|
| Library Manager → Search "FastLED" → Install | `lib_deps = fastled/FastLED` | `pio pkg install --library "fastled/FastLED"` |
| Or install [latest release .zip](https://github.com/FastLED/FastLED/releases/latest/) | Add to `platformio.ini` | Command line installation |

### Template Projects

- **🎯 [Arduino + PlatformIO Starter](https://github.com/FastLED/PlatformIO-Starter)** - Best of both worlds, works with both IDEs
- **🚀 [FastLED Examples](examples)** - 100+ ready-to-run demos  
- **🌐 [Web Compiler](https://zackees.github.io/fastled-wasm/)** - Test in your browser

<details>
<summary><strong>Arduino IDE Setup Instructions</strong> (Click to expand)</summary>

After installing the Arduino IDE, add FastLED through the Library Manager:

![Arduino IDE Library Manager](https://github.com/user-attachments/assets/b1c02cf9-aba6-4f80-851e-78df914e2501)

![FastLED Library Search](https://github.com/user-attachments/assets/508eb700-7dd4-4901-a901-68c56cc4d0e1)

</details>


## 📚 Documentation & Support

| **📖 Documentation** | **💬 Community** | **🐛 Issues** | **📺 Examples** |
|---------------------|------------------|---------------|-----------------|
| [API Reference](https://fastled.github.io/dox/) | [Reddit r/FastLED](https://www.reddit.com/r/FastLED/) | [GitHub Issues](http://fastled.io/issues) | [Live Demos](https://zackees.github.io/fastled-wasm/) |
| [Doxygen Docs](https://fastled.github.io/dox/files.html) | 1000s of users & solutions | Bug reports & feature requests | [GitHub Examples](examples) |
| [**Cookbook**](cookbook/README.md) | [Community Projects](cool_projects.md) | | [100+ Example Sketches](examples) |

The API reference is published by [FastLED/dox](https://github.com/FastLED/dox).
It checks daily for a new stable FastLED release and rebuilds only when that release
changes. The publisher uses the Doxygen configuration and styling assets in this
repository's `docs/` directory from the release tag.

**Need Help?** Visit [r/FastLED](https://reddit.com/r/FastLED) - thousands of knowledgeable users and extensive solution history!

GitHub issues track behavior owned by FastLED. If a problem appears only when
using an adapter library such as FastLED_NeoMatrix, report it to that adapter's
maintainer and include a minimal FastLED-only reproduction when possible.
Messages such as `#pragma message: FastLED version ...` are informational build
output, not warnings or errors.

## Troubleshooting Random Flashes or Wrong Colors

If a steady color produces random pixels, flashes, or resets, first rule out an
electrical problem. Color-dependent failures are often load-dependent: lighting
two channels draws more current than lighting one, so a marginal supply can fail
only for particular RGB values.

1. **Prove the power path.** Power the strip from a regulated 5 V supply sized
   for the LED load; do not route strip current through a development board's
   linear regulator. A regulator marked 5.0 V cannot produce regulated 5 V from
   a 5 V USB input because it needs voltage headroom.
2. **Use a common ground.** Connect the controller ground, LED ground, and
   external-supply ground together with short, low-resistance wiring.
3. **Stabilize the strip input.** Add bulk capacitance across 5 V and ground at
   the strip, keep the data wire short, and place a 33–220 Ω resistor in series
   with data near the controller.
4. **Reduce the test load.** Start with one LED at low brightness and a fixed
   solid color, then increase LED count and brightness. If corruption begins as
   load rises, measure the 5 V rail at the strip while it is lit.
5. **Check logic levels.** When a 3.3 V controller drives a 5 V strip, use a
   74HCT-family level shifter if the strip does not reliably recognize the data
   signal.

Once the same minimal sketch and wiring work on a known-good controller and
power supply, include that A/B result in a FastLED bug report.

## 🎮 Advanced Features

### Performance Leaders: Parallel Output Records

| **Platform** | **Max Parallel Outputs** | **Performance Notes** |
|--------------|---------------------------|----------------------|
| **Teensy 4.1** | 50 parallel strips | Current record holder - [Example](examples/SpecialDrivers/Teensy/ObjectFLED/TeensyMassiveParallel/TeensyMassiveParallel.ino) |
| **Teensy 4.0** | 42 parallel strips | High-performance ARM Cortex-M7 |
| **ESP32DEV** | 16 via I2S + 8 via RMT | See the ESP32 I2S Driver section below. `FastLED.enableAllDrivers()` adds a second I2S bank of 16 if no clocked strip uses it |
| **ESP32-S3** | 16 via LCD + 4 via RMT | See the ESP32 LCD Driver section below |
| **ESP32-P4** | 16 via LCD (RGB or I80) + RMT | [See LCD docs](#-esp32-lcd-driver---new-memory-efficient-parallel-output-using-lcd-peripheral-recommended) - Supports both RGB and I80 modes |

*Note: The new **LCD driver** is recommended over I2S for better Serial debugging support and memory efficiency. ESP32-P4 supports both RGB and I80 LCD modes. Some ESP32 Arduino core versions (3.10+) have compatibility issues with I2S. Older versions work better - see [issue #1903](https://github.com/FastLED/FastLED/issues/1903)*

### Wiring Best Practices for High-Parallel Setups

**Applies to:** Teensy/ESP32/etc. driving WS2812/WS2813/SK6812 (1-wire) and APA102/clocked chips

<details>
<summary><b>📐 Critical Wiring Rules</b> - Eliminate flickering and corruption (Click to expand)</summary>

#### 1. Star/Bus Ground Architecture
- Tie every ground together: controller GND, each strip GND, PSU GNDs, shield/braid
- Use low-impedance connections (soldered/crimped, not tape-only)
- Keep ground paths short
- Verify: <20mV DC drop between controller and strip GNDs under load

**Why:** Data line voltage is measured against controller ground. Weak ground = corrupt bits.

#### 2. Twisted Pair: Data + Ground
- Run each data line twisted with its own ground wire end-to-end
- Use Cat5/6: one pair per output (data on one wire, other wire as return)
- Bond shield to GND at controller side if using shielded cable

**Why:** Minimizes EMI pickup/emissions and preserves signal integrity over distance.

#### 3. Level Shifting to 5V Logic
- 3.3V microcontrollers need level shifting for 5V LED strips
- Use **74HCT245** (8ch), **74HCT541** (8ch), or **74HCT125/126** (4ch) buffers
- Place **33–220Ω series resistors** at buffer output (before twisted pair)
- Keep buffers close to controller

**Why:** Restores full-swing logic and reduces ringing/reflections.

#### Example: 16-Output Teensy Setup
```
Grounds → ground bus → Teensy GND
Level shifters: 2× 74HCT245 (16 channels), powered at 5V
Per channel: Buffer → 33–100Ω → twisted pair → strip DIN/GND
At strip start: 1000µF cap across +5V/GND
Power injection as needed; keep data/power runs separate
```

#### Troubleshooting Tips
- **Signal issues?** Try underclocking: `FASTLED_OVERCLOCK=0.8` in `platformio.ini` build flags
- **Long runs failing?** Insert dummy LED near controller (set to black, offset array index)
- **Intermittent glitches?** Ensure all PSUs share the same AC circuit

#### Quick Do/Don't
- ✅ **Do:** Star/bus ground, twisted pairs, HCT buffers, source resistors, big cap at strip
- ❌ **Don't:** Float grounds, share one ground for many runs, use unbuffered 3.3V for long 5V lines

Following these practices eliminates 90% of "random sparkle/corruption" issues.

</details>

### Exotic Setups (120+ Outputs!)
**Custom shift register boards** can achieve extreme parallel output:
- **ESP32DEV**: [120-output virtual driver](https://github.com/hpwit/I2SClocklessVirtualLedDriver)
- **ESP32-S3**: [120-output S3 driver](https://github.com/hpwit/I2SClockLessLedVirtualDriveresp32s3) 

## 🚀 Platform-Specific Driver Configuration

---

## Teensy Platform

<details>
<summary><b>⚡ ObjectFLED Driver</b> - DEFAULT driver for Teensy 4.x with advanced parallel output</summary>

### Overview
The `ObjectFLED` driver is an advanced parallel output driver specifically optimized for Teensy 4.0 and 4.1 boards when using WS2812 LEDs. It provides **massive parallel output capacity** and is **enabled by default** on Teensy 4.x - no configuration needed!

### Parallel Output Capacity
- **Teensy 4.1**: Up to **50 parallel strips**
- **Teensy 4.0**: Up to **42 parallel strips**
- **Performance**: ~7x more strips than OctoWS2811

### Default Usage
```cpp
#include <FastLED.h>

CRGB leds[NUM_LEDS];
void setup() {
    // ObjectFLED is used automatically on Teensy 4.x
    FastLED.addLeds<WS2812, DATA_PIN, GRB>(leds, NUM_LEDS);
}
```

### Disabling ObjectFLED (Reverting to Legacy Driver)
If you encounter compatibility issues or wish to use the standard clockless driver instead of `ObjectFLED`, you can disable it by defining `FASTLED_NOT_USES_OBJECTFLED` before including the FastLED header:

```cpp
#define FASTLED_NOT_USES_OBJECTFLED
#include <FastLED.h>
```

### Re-enabling ObjectFLED (Explicitly)
While `ObjectFLED` is the default for Teensy 4.0/4.1, you can explicitly enable it (though not strictly necessary) using:

```cpp
#define FASTLED_USES_OBJECTFLED
#include <FastLED.h>
```

</details>

<details>
<summary><b>🎯 WS2812Serial Driver</b> - High-performance serial-based LED control</summary>

### Overview
The `WS2812Serial` driver leverages serial ports for LED data transmission on Teensy boards, providing non-blocking operation and precise timing.

### Configuration
To use this driver, you must define `USE_WS2812SERIAL` before including the FastLED header.

```cpp
#define USE_WS2812SERIAL
#include <FastLED.h>
```

Then, use `WS2812SERIAL` as the chipset type in your `addLeds` call. The data pin is not used for this driver.

```cpp
FastLED.addLeds<WS2812SERIAL, /* DATA_PIN */, GRB>(leds, NUM_LEDS);
```

### Supported Pins & Serial Ports

| Port    | Teensy LC   | Teensy 3.2 | Teensy 3.5 | Teensy 3.6 | Teensy 4.0 | Teensy 4.1 |
| :------ | :---------: | :--------: | :--------: | :--------: | :--------: | :--------: |
| Serial1 | 1, 4, 5, 24 | 1, 5       | 1, 5, 26   | 1, 5, 26   | 1          | 1, 53      |
| Serial2 |             | 10, 31     | 10         | 10         | 8          | 8          |
| Serial3 |             | 8          | 8          | 8          | 14         | 14         |
| Serial4 |             |            | 32         | 32         | 17         | 17         |
| Serial5 |             |            | 33         | 33         | 20, 39     | 20, 47     |
| Serial6 |             |            | 48         |            | 24         | 24         |
| Serial7 |             |            |            |            | 29         | 29         |
| Serial8 |             |            |            |            |            | 35         |

</details>

---

## ESP32 Platform

<details>
<summary><b>🚀 ESP32 LCD Driver</b> - NEW! Memory-efficient parallel output using LCD peripheral (RECOMMENDED)</summary>

### Overview

The **LCD driver** is a high-performance parallel output driver for ESP32 boards with LCD peripheral support. It uses hardware LCD peripherals to drive up to **16 parallel WS28xx LED strips** with automatic chipset timing optimization.

**Two Driver Variants:**
- **I80 Mode**: Uses LCD_CAM/I80 peripheral with 3-word-per-bit encoding (6 bytes per bit)
- **RGB Mode**: Uses RGB LCD controller with 4-pixel-per-bit encoding (8 bytes per bit)

**Key Advantages over I2S:**
- ✅ **More WS282x Chipsets**: Better support for WS2811, WS2816, WS2813, etc.
- ✅ **Better timing accuracy**: Automatic PCLK optimization per chipset
- ✅ **Serial output works**: Unlike I2S, you can use Serial.print() for debugging
- ✅ **Platform-agnostic**: Automatically detects and uses available LCD peripheral

### Supported Platforms
- **ESP32-S3**: LCD_CAM peripheral with I80 interface (3-word encoding) - ✅ Production-tested
- **ESP32-P4**: Both RGB LCD controller (4-pixel encoding) AND I80 interface (3-word encoding) - ⚠️ RGB mode experimental (untested on hardware)
  - **LCD_I80**: Compatible with S3, uses 3-word encoding, flexible GPIO
  - **LCD_RGB**: P4-only, uses 4-pixel encoding, strict GPIO39-54 requirement, 33% more memory
- **Future ESP32 variants**: Any chip with RGB or I80 LCD peripheral support

### Configuration
On ESP32-S3, WS2812-type strips use RMT unless the sketch names the LCD driver. Its name is `fl::Bus::FLEX_IO`:

```cpp
#include <FastLED.h>

#define NUM_LEDS 60

CRGB leds1[NUM_LEDS];
CRGB leds2[NUM_LEDS];

void setup() {
    FastLED.addLeds<WS2812, 2, GRB, fl::Bus::FLEX_IO>(leds1, NUM_LEDS);
    FastLED.addLeds<WS2812, 4, GRB, fl::Bus::FLEX_IO>(leds2, NUM_LEDS);
}

void loop() {
    // Your LED code here
    FastLED.show();
}
```

APA102 and other clocked strips use the LCD peripheral on ESP32-S3 by default.

`FASTLED_ESP32_LCD_DRIVER` has no effect any more. The compiler prints a message that names the replacement.

### Performance
- **Up to 16 parallel strips** (all must use the same chipset)
- **Memory usage**:
  - I80 (S3): 144 KB per 1000 LEDs (6 bytes per bit)
  - RGB (P4): 192 KB per 1000 LEDs (8 bytes per bit)
- **Recommended for new projects** on ESP32-S3/P4

### Examples
- **LCD_I80**: [LCD_I80 Example](examples/SpecialDrivers/ESP/LCD_I80/) - ESP32-S3/P4 with I80 interface
- **LCD_RGB**: [LCD_RGB Example](examples/SpecialDrivers/ESP/LCD_RGB/) - ESP32-P4 RGB LCD controller
- **Documentation**: See [LCD_I80_vs_RGB_MIGRATION_GUIDE.md](src/platforms/esp/32/drivers/lcd_cam/LCD_I80_vs_RGB_MIGRATION_GUIDE.md) for detailed comparison

**Note:** All parallel strips must use the same chipset timing. For per-strip timing control, use the RMT driver.

**LCD_RGB Status**: Code complete and reviewed, but untested on hardware (ESP32-P4 boards limited availability). See [LCD_RGB_RELEASE_NOTES.md](src/platforms/esp/32/drivers/lcd_cam/LCD_RGB_RELEASE_NOTES.md) for details. Community testing welcome!

</details>

<details>
<summary><b>🔧 ESP32-S3 I2S Driver</b> - Replaced by the LCD driver</summary>

This driver no longer exists, and `FASTLED_USES_ESP32S3_I2S` has no effect except a message from the compiler. Remove the define and use the **LCD driver** (above).

</details>

<details>
<summary><b>📡 ESP32 I2S Driver</b> - Parallel output on the original ESP32</summary>

On the original ESP32 (e.g., ESP32-DevKitC), WS2812-type strips use RMT unless the sketch names the parallel I2S driver. Its name is `fl::Bus::FLEX_IO`:

```cpp
#include <FastLED.h>

FastLED.addLeds<WS2812, DATA_PIN, GRB, fl::Bus::FLEX_IO>(leds, NUM_LEDS);
```

`FASTLED_ESP32_I2S` is no longer needed, and the compiler prints a message. `FASTLED_ESP32_I2S_NUM_DMA_BUFFERS` has no effect.

</details>

<details>
<summary><b>⚠️ ESP32 RMT Driver Configuration</b> - Critical performance and compatibility information</summary>

### ⚡ Performance Alert

**Important:** The RMT4 and RMT5 drivers use completely different APIs. FastLED's custom RMT4 driver is specifically optimized for LED control and significantly outperforms Espressif's generic RMT5 wrapper in terms of:
- **Performance**: Lower interrupt overhead and better timing precision
- **Wi-Fi resistance**: Dual-buffer design prevents flickering under Wi-Fi load
- **Efficiency**: Direct hardware control vs. abstraction layer overhead
- **Strip capacity**: RMT4 uses worker pools to support more LED strips; RMT5 lacks worker pools and is limited by hardware channels (particularly restrictive on ESP32-C3 with only 2 TX channels)

FastLED includes two RMT driver implementations:
- **RMT4 driver**: FastLED's custom, highly-optimized driver with direct RMT peripheral control
- **RMT5 driver**: Wrapper around Espressif's `led_strip` component (ESP-IDF 5.0+)

By default, FastLED automatically selects:
- **ESP-IDF 5.0+**: Uses RMT5 driver (for compatibility)
- **ESP-IDF 4.x and earlier**: Uses RMT4 driver

### Forcing RMT4 Driver (Recommended for Performance)

To force the use of FastLED's optimized RMT4 driver, you have two options:

**Option 1: Arduino IDE - Downgrade ESP32 Core**
- Use any ESP32 Arduino Core version below 3.0.
- These versions use ESP-IDF 4.x and below which defaults to RMT4

**Option 2: PlatformIO - Set Build Flag**

For ESP-IDF 5.0+ environments, set `FASTLED_RMT5=0` as a build flag:

```ini
[env:esp32]
platform = espressif32
board = esp32dev
framework = arduino
lib_deps = fastled/FastLED
build_flags =
    -D FASTLED_RMT5=0
```

**📚 PlatformIO Users:** For a complete quick start guide with FastLED and PlatformIO, check out our official starter template: [github.com/fastled/platformio-starter](https://github.com/fastled/platformio-starter)

**⚠️ Critical:** RMT4 and RMT5 drivers cannot coexist in the same sketch. Espressif's ESP-IDF will cause a boot crash if it detects both drivers attempting to initialize. You must choose one or the other at compile time.

**Note:** Using RMT4 is strongly recommended if you experience flickering with Wi-Fi enabled or need maximum LED performance. RMT4 uses ESP-IDF's legacy RMT APIs which are still maintained for backward compatibility in ESP-IDF 5.x, though marked as deprecated.

</details>

<details>
<summary><b>🎛️ Runtime Driver Control</b> - NEW! Dynamically switch and query LED drivers at runtime</summary>

### Overview

ESP32 FastLED now supports **runtime control of hardware LED drivers** through the global `FastLED` object. This allows you to dynamically enable/disable drivers (RMT, SPI, PARLIO) without recompiling, making it easy to debug, optimize, and adapt to runtime conditions.

### Available Drivers

| **Driver** | **`fl::Bus`** | **Priority** | **Best For** | **Availability** |
|------------|---------------|--------------|--------------|------------------|
| **PARLIO** | `FLEX_IO` | 4 | Parallel strips | ESP32-P4, C5, C6, H2 |
| **LCD** | `FLEX_IO` | 4 | Parallel strips | ESP32-S3 |
| **LCD RGB** | `FLEX_IO`, instance 1 | 3 | Parallel WS2812-type strips | ESP32-P4 |
| **I2S** | `FLEX_IO` | 4 | Parallel strips | Original ESP32 |
| **RMT** | `RMT` | 2 | Flexibility, per-strip timing | All except ESP32-C2 |
| **SPI** | `SPI` | 1 | WS2812-type strips only, not APA102 | ESP-IDF 5 and newer |

WS2812-type strips use PARLIO on ESP32-P4, C5, C6 and H2, and RMT on most others. Only the drivers that a sketch uses are built in. The priorities decide only when a sketch registers more than one, for example with `FastLED.enableAllDrivers()`.

### API Methods

All methods are accessed via the global `FastLED` object (ESP32 only):

```cpp
// Enable/disable specific drivers
FastLED.setDriverEnabled("RMT", true);      // Enable RMT driver
FastLED.setDriverEnabled("SPI", false);     // Disable SPI driver

// Enable only one driver (disables all others, including future drivers).
// Typed: fl::Bus::RTM would be a compile error.
FastLED.setExclusiveDriver(fl::Bus::RMT);   // Use only RMT

// Query driver state
bool rmtEnabled = FastLED.isDriverEnabled("RMT");
int driverCount = FastLED.getDriverCount();

// Get detailed info about all drivers
auto drivers = FastLED.getDriverInfo();
for (const auto& driver : drivers) {
    Serial.print(driver.name);              // "RMT", "SPI", "PARLIO"
    Serial.print(": priority=");
    Serial.print(driver.priority);          // Higher = preferred
    Serial.print(" enabled=");
    Serial.println(driver.enabled);         // true/false
}
```

### Use Cases

**1. Debugging Driver Issues**
```cpp
void setup() {
    // Test with only RMT to isolate driver issues
    FastLED.setExclusiveDriver(fl::Bus::RMT);
    FastLED.addLeds<WS2812, PIN, GRB>(leds, NUM_LEDS);
}
```

**2. Optimize for Wi-Fi Performance**
```cpp
void setup() {
    // Disable SPI if it conflicts with Wi-Fi on your board
    FastLED.setDriverEnabled("SPI", false);
    // RMT or PARLIO will be used instead
}
```

**3. Dynamic Switching Based on Conditions**
```cpp
void loop() {
    if (WiFi.status() == WL_CONNECTED) {
        // Use RMT when Wi-Fi is active (more interrupt-tolerant)
        FastLED.setExclusiveDriver(fl::Bus::RMT);
    } else {
        // Use faster SPI when Wi-Fi is off
        FastLED.setExclusiveDriver(fl::Bus::SPI);
    }

    // Your LED code...
    FastLED.show();
}
```

**4. Inspect Available Drivers**
```cpp
void setup() {
    Serial.begin(115200);

    // List all registered drivers
    Serial.println("Available LED drivers:");
    auto drivers = FastLED.getDriverInfo();
    for (const auto& driver : drivers) {
        Serial.printf("  %s: priority=%d enabled=%s\n",
            driver.name.c_str(),
            driver.priority,
            driver.enabled ? "YES" : "NO");
    }
}
```

### Important Notes

- **Changes take effect immediately** on the next `FastLED.show()` call
- **Zero allocations**: All query methods use stack memory and cached results
- **Forward-compatible**: `setExclusiveDriver()` automatically disables future drivers added in newer FastLED versions
- **Automatic fallback**: If the active driver fails, FastLED automatically tries the next priority driver
- **No recompilation needed**: Switch drivers at runtime without changing code or build flags

### Example Sketch

See the complete example in [`examples/AutoResearch/AutoResearch.ino`](examples/AutoResearch/AutoResearch.ino) which demonstrates exclusive driver selection for testing.

</details>

---

## Silicon Labs (MGM240/EFR32MG24) Platform

<details>
<summary><b>🔧 ezWS2812 GPIO Driver</b> - Optimized bit-banging with cycle-accurate timing</summary>

### Overview
The `EZWS2812_GPIO` driver uses optimized GPIO bit-banging with cycle-accurate timing calibrated for 39MHz and 78MHz CPU frequencies. This driver is **always available** and requires no hardware peripherals.

### Performance
- ~400Hz refresh rate
- No hardware peripheral consumption
- Optimized assembly-level timing

### Usage
```cpp
#include <FastLED.h>

CRGB leds[NUM_LEDS];
void setup() {
    // GPIO-based controller on pin 7
    FastLED.addLeds<EZWS2812_GPIO, 7, GRB>(leds, NUM_LEDS);
}
```

</details>

<details>
<summary><b>⚡ ezWS2812 SPI Driver</b> - Hardware-accelerated maximum performance</summary>

### Overview
The `EZWS2812_SPI` driver provides hardware SPI acceleration for maximum performance (~1000Hz refresh rate). This driver **consumes a hardware SPI peripheral** and must be explicitly enabled.

### Why Opt-In Required
Following the same pattern as ObjectFLED for Teensy, the SPI controller must be explicitly enabled to prevent accidentally consuming the SPI peripheral that may be needed for other components (SD cards, displays, sensors).

### Configuration
**Required define before including FastLED:**
```cpp
#define FASTLED_USES_EZWS2812_SPI  // MUST be before #include
#include <FastLED.h>

CRGB leds[NUM_LEDS];
void setup() {
    // SPI-based controller (consumes hardware SPI)
    FastLED.addLeds<EZWS2812_SPI, GRB>(leds, NUM_LEDS);
}
```

### Performance
- ~1000Hz refresh rate (2.5x faster than GPIO)
- Hardware-accelerated
- Consumes one SPI peripheral

</details>

<details>
<summary><b>ℹ️ Important Notes</b> - Compatibility and limitations</summary>

### Supported Boards
- Arduino Nano Matter
- SparkFun Thing Plus Matter
- Seeed Xiao MG24 Sense

### LED Compatibility
The `EZWS2812_GPIO` and `EZWS2812_SPI` controllers are optimized specifically for **WS2812 LEDs only**. For other LED chipsets (SK6812, TM1809, UCS1903, etc.), FastLED automatically uses the generic clockless driver which supports all timing variants but with standard performance.

### Driver Source
These drivers are based on the Silicon Labs ezWS2812 library and provide seamless FastLED API compatibility with enhanced performance for MG24-based boards.

</details>

**Note:** All I2S lanes must share the same chipset/timings. If per-lane timing differs, consider using the RMT driver instead. 

### Supported LED Chipsets

FastLED supports virtually every LED chipset available:

| **Clockless (3-wire)** | **SPI-based (4-wire)** | **Specialty** |
|------------------------|------------------------|---------------|
| **WS281x Family**: WS2811, WS2812 (NeoPixel), WS2812B-V5, WS2812B-Mini-V3, WS2813, WS2814 RGBW, WS2815, WS2818 | **APA102 / DotStars**: Including HD107s (40MHz turbo) | **SmartMatrix Panels** |
| **TM180x Series**: TM1809/4, TM1803 | **High-Speed SPI**: LPD8806, WS2801, SM16716 | **DMX Output** |
| **Other 3-wire**: UCS1903, GW6205, SM16824E | **APA102HD**: Driver-level gamma correction | **P9813 Total Control** |
| | **HD108/NS108**: 16-bit high-definition with gamma | |

**RGBW Support**: WS2814 automatically emits fixed `R,G,B,W` output; explicit `setRgbw()` calls warn and are ignored • **Overclocking**: WS2812 up to 70% speed boost

More details: [Chipset Reference Wiki](https://github.com/FastLED/FastLED/wiki/Chipset-reference)

#### WS2812 Variants Timing Specifications

| **Variant** | **T0H (ns)** | **T1H (ns)** | **Total (ns)** | **FastLED Class** | **Notes** |
|-------------|--------------|--------------|----------------|-------------------|-----------|
| WS2812 (standard) | 250 | 875 | 1250 | `WS2812` | Original timing, most widely compatible |
| WS2812B-V5 | 220 | 580 | 1160 | `WS2812BV5` | Newer variant with tighter timing tolerances |
| WS2812B-Mini-V3 | 220 | 580 | 1160 | `WS2812BMiniV3` | Compact 3535 package, same timing as V5 |
| WS2813 | 320 | 640 | 1280 | `WS2813` | Backup data line for improved reliability |
| WS2814 | 320 | 640 | 1280 | `WS2814` | RGBW; 300 us reset; DIN2 is an auxiliary data input |
| WS2818 | 300 | 600 | 1200 | `WS2818` | RGB; 300 us reset; BIN is the backup data input |

Usage example:
```cpp
// For WS2812B-V5 or WS2812B-Mini-V3 strips
FastLED.addLeds<WS2812BV5, DATA_PIN, GRB>(leds, NUM_LEDS);
FastLED.addLeds<WS2812BMiniV3, DATA_PIN, GRB>(leds, NUM_LEDS);

// WS2814 automatically enables RGBW output in R,G,B,W byte order.
FastLED.addLeds<WS2814, DATA_PIN, RGB>(leds, NUM_LEDS);

// WS2818 is an RGB chipset; GRB is the common strip color order.
FastLED.addLeds<WS2818, DATA_PIN, GRB>(leds, NUM_LEDS);
```

WS2814's DIN2 pin is an auxiliary input used by the chipset's backup-data
scheme, not a second FastLED output. Wire it according to the strip or module
datasheet; no second data-pin template argument is required.

Power WS2814 LEDs from a suitable external 5 V supply, connect the supply and
microcontroller grounds together, and translate 3.3 V data to 5 V with a
5 V HCT/AHCT buffer such as a 74AHCT125.

WS2818's BI/BIN pin is the backup input, not a second FastLED output. Follow
the strip or module datasheet for its backup-data and power wiring, share a
common ground with the microcontroller, and use the logic level specified by
that hardware.

### APA102 High Definition Mode
```cpp
#define LED_TYPE APA102HD  // Enables hardware gamma correction
void setup() {
  FastLED.addLeds<LED_TYPE, DATA_PIN, CLOCK_PIN, RGB>(leds, NUM_LEDS);
}
```

![APA102HD Comparison](https://github.com/user-attachments/assets/999e68ce-454f-4f15-9590-a8d2e8d47a22)

Read more: [APA102 HD Documentation](APA102.md) • [Rust Implementation](https://docs.rs/apa102-spi/latest/apa102_spi/)

### HD108 16-bit High Definition Mode
```cpp
#define LED_TYPE HD108  // 16-bit per channel with built-in gamma correction
void setup() {
  FastLED.addLeds<LED_TYPE, DATA_PIN, CLOCK_PIN, RGB>(leds, NUM_LEDS);
}
```

**HD108/NS108 Features:**
- **16-bit per channel** (65,536 levels) vs APA102's 8-bit (256 levels)
- **Built-in gamma correction** (gamma 2.8) for smooth perceptual brightness transitions
- **Higher PWM frequency** (27 kHz) reduces visible flicker compared to APA102's ~20 kHz
- **40 MHz max clock** (25 MHz default for stability on long strips)
- **5-bit brightness control** (0-31) per LED for current limiting
- **Manufacturer**: Newstar LED (NS108 = HD108, same chip)
- **No SD (standard definition) option** - All HD108s use gamma correction built-in

**Comparison with APA102:**

| Feature | APA102 | HD108 |
|---------|--------|-------|
| Bytes per LED | 4 | 8 |
| Color depth | 8-bit | 16-bit |
| Start frame | 32 bits | 64 bits |
| Header format | 1 byte | 2 bytes |
| Max clock | 6-24 MHz | 25-40 MHz |
| PWM frequency | ~20 kHz | 27 kHz |

Read more: See detailed protocol documentation in [src/chipsets.h:1040-1183](src/chipsets.h)

## 🛠️ Development & Contributing

[![clone and compile](https://github.com/FastLED/FastLED/actions/workflows/build_clone_and_compile.yml/badge.svg?branch=master&event=workflow_dispatch)](https://github.com/FastLED/FastLED/actions/workflows/build_clone_and_compile.yml)

**Ready to contribute?** FastLED welcomes code contributions, platform testing, documentation improvements, and community support.

<details>
<summary>🔧 <strong>Development Setup & Contributing Guide</strong> (Click to expand)</summary>

### Quick Development Setup
Zero pain setup - can be done from command line in seconds with `uv` or `python`:

![FastLED Development Setup](https://github.com/user-attachments/assets/f409120e-be6f-4158-81b5-d4bf935833b2)

**Steps:**
1. Fork the repository on GitHub
2. Clone your fork locally: `git clone https://github.com/yourusername/FastLED.git`
3. Test compilation: `bash compile <platform>` (e.g., `bash compile uno` compiles Blink by default)
4. Make your changes and test
5. Push to your fork and create a pull request

**See our detailed [Contributing Guide](CONTRIBUTING.md) for more information.**

### Testing Other Devices
Use the `compile` script to test on 20+ platforms:
- Teensy series, ESP32 variants, Arduino family, ARM boards, and more
- Automated testing ensures compatibility across all supported platforms

### How to Help

| **📋 How to Help** | **🔗 Resources** |
|-------------------|------------------|
| **Code contributions**: Bug fixes, new features, optimizations | [Contributing Guide](CONTRIBUTING.md) |  
| **Platform support**: Help test on new/existing platforms | [Platform Testing](compile) |
| **Documentation**: Improve examples, fix typos, add tutorials | [Documentation](https://fastled.github.io/dox/) |
| **Community**: Answer questions on Reddit, report issues | [r/FastLED](https://reddit.com/r/FastLED) |

**Platform Porting**: Information on porting FastLED to new platforms: [PORTING.md](PORTING.md)

### About FastLED

**What's in the name?** Originally "FastSPI_LED" focused on high-speed SPI, but evolved to support all LED types and became "FastLED" - everything fast, for LEDs.

**Official Site**: [fastled.io](http://fastled.io) - documentation, issues, and news

</details>

---

## Daniel Garcia, Founder of FastLED

In Memory of Daniel Garcia
Daniel Garcia, the brilliant founder of FastLED, tragically passed away in September 2019 in the Conception dive boat fire alongside his partner, Yulia. This heartbreaking loss was felt deeply by the maker and developer community, where Daniel's contributions had left an indelible mark.

Daniel was more than just a talented programmer; he was a passionate innovator who transformed the way creators interacted with LED technology. His work on FastLED brought high-performance LED control to countless projects, empowering developers to craft breathtaking installations.

In his personal life, Daniel was known for his kindness and creativity. His pride in FastLED and the vibrant community it fostered was a testament to his dedication to open-source development and his commitment to helping others bring light into the world.

While Daniel is no longer with us, his legacy continues through the FastLED library and the countless makers who use it. The community he built serves as a living tribute to his ingenuity, generosity, and the joy he found in sharing his work with the world.

## About the Current Contributor

Zach Vorhies, the current main contributor to FastLED, briefly worked with Dan in 2014 in San Francisco and was an avid user of the FastLED library for over 13 years. After Daniel Garcia’s untimely passing, Zach stepped up to ensure FastLED’s continued growth and development.

Zach has this to say about FastLED:

*"The true power of FastLED lies in its ability to transform programmers into LED artists. Free space becomes their canvas; bending light is their medium. FastLED is a collective effort by programmers who want to manifest the world that science fiction writers promised us. -- To contribute code to FastLED is to leave behind a piece of something immortal."*


---

**💫 In memory of Daniel Garcia and the vision that transforms programmers into LED artists**

*To stay updated on the latest feature releases, please click the `Watch` button in the upper right*
"" 
