## FastLED Platforms Directory

Table of Contents
- [What lives here](#what-lives-here)
- [Popular boards → where to look](#popular-boards--where-to-look)
- [Platform header organization pattern](#platform-header-organization-pattern)
- [Controller types in FastLED](#controller-types-in-fastled)
  - [Clockless (one-wire NRZ)](#1-clockless-onewire-nrz)
  - [SPI (clocked)](#2-spi-clocked)
- [Picking the right path](#picking-the-right-path)
- [Backend selection cheat sheet](#backend-selection-cheat-sheet)
- [Troubleshooting and tips](#troubleshooting-and-tips)
- [Common feature defines](#common-feature-defines)
- [How to implement a clockless controller](#how-to-implement-a-clockless-controller)
  - [T1/T2/T3 vs T0H/T0L/T1H/T1L](#t1t2t3-vs-t0ht0lt1ht1l)
  - [Multilane output](#multilane-output)
- [How to implement a SPI controller](#how-to-implement-a-spi-controller)
  - [Hardware SPI vs software SPI](#hardware-spi-vs-software-spi)
  - [Common SPI LED chipsets](#common-spi-led-chipsets)
- [PROGMEM](#progmem)

The `src/platforms/` directory contains platform backends and integrations that FastLED targets. Each subfolder provides pin helpers, timing implementations, and controllers tailored to specific microcontrollers or host environments.

### What lives here

- [adafruit](./adafruit/README.md) – Adapter that lets you use Adafruit_NeoPixel via the FastLED API
- [apollo3](./apollo3/README.md) – Ambiq Apollo3 (SparkFun Artemis family)
- [arm](./arm/README.md) – ARM families (Teensy, SAMD21/SAMD51, RP2040, STM32/GIGA, nRF5x, Renesas UNO R4)
- [avr](./avr/README.md) – AVR (Arduino UNO, Nano Every, ATtiny/ATmega variants)
- [esp](./esp/README.md) – ESP8266 and ESP32 families
- [neopixelbus](./neopixelbus/README.md) – Adapter to drive NeoPixelBus through the FastLED API
- [posix](./posix/README.md) – POSIX networking helpers for host builds
- [shared](./shared/README.md) – Platform‑agnostic components ([ActiveStripData](./shared/README.md), [JSON UI](./shared/ui/json/readme.md))
- [stub](./stub/README.md) – Native, no‑hardware target used by unit tests/host builds
- [wasm](./wasm/README.md) – WebAssembly/browser target and JS bridges
- [win](./win/README.md) – Windows‑specific networking helpers

### Popular boards → where to look

- Arduino UNO (ATmega328P) → [avr](./avr/README.md)
- Arduino Nano Every (ATmega4809) → [avr](./avr/README.md)
- ATtiny85/other ATtiny (supported subsets) → [avr](./avr/README.md)
- Teensy 3.x (MK20) → [arm/k20](./arm/k20/README.md)
- Teensy 3.6 (K66) → [arm/k66](./arm/k66/README.md)
- Teensy LC (KL26) → [arm/kl26](./arm/kl26/README.md)
- Teensy 4.x (i.MX RT1062) → [arm/mxrt1062](./arm/mxrt1062/README.md)
- Arduino Zero / SAMD21 → [arm/d21](./arm/d21/README.md)
- Feather/Itsy M4, Wio Terminal / SAMD51 → [arm/d51](./arm/d51/README.md)
- Arduino GIGA R1 (STM32H747) → [arm/giga](./arm/giga/README.md)
- STM32 (e.g., F1 series) → [arm/stm32](./arm/stm32/README.md)
- Raspberry Pi Pico (RP2xxx) → [arm/rp](./arm/rp/README.md)
- Nordic nRF51/nRF52 → [arm/nrf51](./arm/nrf51/README.md), [arm/nrf52](./arm/nrf52/README.md)
- Arduino UNO R4 (Renesas RA4M1) → [arm/renesas](./arm/renesas/README.md)
- ESP8266 → [esp/8266](./esp/8266/README.md)
- ESP32 family (ESP32, S2, S3, C3, C6) → [esp/32](./esp/32/README.md)
- Ambiq Apollo3 (Artemis) → [apollo3](./apollo3/README.md)

If you are targeting a desktop/browser host for demos or tests:
- Native host tests → [stub](./stub/README.md) (with [shared](./shared/README.md) for data/UI)
- Browser/WASM builds → [wasm](./wasm/README.md)

### Platform header organization pattern

FastLED has evolved its platform directory to contain **dispatch headers** that follow a **coarse-to-fine delegation pattern**. These dispatch headers live at the root of `src/platforms/` (e.g., `int.h`, `io_arduino.h`, `quad_spi_platform.h`) and route the compiler to the appropriate platform-specific implementations. This keeps platform routing clean and maintainable.

**Architecture**: Headers at `platforms/header.h` perform **coarse platform detection** (ESP32, AVR, ARM families) and delegate to platform-specific subdirectories for **fine-grained detection** (ESP32-S3, ATmega328P, SAMD51, etc.).

#### Pattern structure

From `platforms/int.h` (abridged):

```cpp
// platforms/int.h - Coarse detection
#if defined(FL_IS_ESP8266)
    #include "platforms/esp/int_8266.h"
#elif defined(FL_IS_ESP32)
    // The ESP header does any fine-grained variant detection itself
    #include "platforms/esp/int.h"
#elif defined(FL_IS_WCH)
    #include "platforms/wch/int.h"
// ... other families ...
#endif
```

#### Why this pattern?

1. **Coarse headers stay simple**: Only check for broad platform families (`FL_IS_ESP32`, `FL_IS_AVR`, `FL_IS_ARM`)
2. **Fine-grained logic isolated**: Variant-specific detection (`ESP32S3`, `CONFIG_IDF_TARGET_ESP32C6`) lives in platform subdirectories
3. **Easy to maintain**: Adding new variants only requires changes in platform-specific headers
4. **Follows existing patterns**: See `platforms/int.h`, `platforms/audio.h` for reference implementations

### SPI Hardware Manager Pattern

Platforms with `SpiHwN` drivers register them from one lazily called function, `fl::platforms::initSpiHardware()`.

#### Architecture Overview

**Single Entry Point**: one `initSpiHardware()` per platform, in a manager file:
- ESP32: `platforms/esp/32/drivers/spi_hw_manager_esp32.cpp.hpp`
- STM32: `platforms/arm/stm32/drivers/spi_hw_manager_stm32.cpp.hpp`
- Teensy 4.x: `platforms/arm/teensy/teensy4_common/spi_hw_manager_mxrt1062.cpp.hpp`
- RP2040/RP2350: `platforms/arm/rp/rpcommon/spi_hw_manager_rp.cpp.hpp`
- SAMD21: `platforms/arm/d21/spi_hw_manager_samd21.cpp.hpp`
- SAMD51: `platforms/arm/d51/spi_hw_manager_samd51.cpp.hpp`
- nRF52: `platforms/arm/nrf52/spi_hw_manager_nrf52.cpp.hpp`
- Stub: `platforms/stub/spi_hw_manager_stub.cpp.hpp`

**Dispatch Headers**: `platforms/init_spi_hw.h` routes by platform:
```cpp
// platforms/init_spi_hw.h (abridged)
#if defined(FASTLED_TESTING) || defined(FASTLED_STUB_IMPL)
    #include "platforms/stub/init_spi_hw.h"
#elif defined(ESP32)
    #include "platforms/esp/init_spi_hw.h"
#elif defined(FL_IS_ARM)
    #include "platforms/arm/init_spi_hw.h"
#else
    #include "platforms/shared/init_spi_hw.h"  // no-op
#endif
```

#### Manager Implementation Pattern

Each platform manager follows this structure (abridged from ESP32):

```cpp
namespace fl {
namespace detail {

static void addSpiHw1IfPossible() {
    fl::shared_ptr<SpiHw1> ctrl2 = getController2();  // SPI2 host
    if (ctrl2) {
        SpiHw1::registerInstance(ctrl2);
    }
}

}  // namespace detail

namespace platforms {

void initSpiHardware() {
    static bool sInitialized = false;
    if (sInitialized) {
        return;
    }
    sInitialized = true;

    detail::addSpiHw1IfPossible();
}

}  // namespace platforms
}  // namespace fl
```

#### Key Points

- **Lazy initialization**: Hardware is only registered on first access to `SpiHwN::getAll()`
- **No static constructors**: Avoids initialization order issues and startup overhead
- **Registration order is priority**: `registerInstance()` takes no priority argument; managers register the widest controllers first
- **Feature flag driven**: for example `FL_STM32_HAS_SPI_HW_2` / `_4` / `_8`

#### Platform Capability Matrix

What each manager registers (the `SpiHwN` interfaces only; clockless and other channel drivers are separate):

| Platform | SpiHw1 | SpiHw2 | SpiHw4 | SpiHw8 | SpiHw16 |
|----------|--------|--------|--------|--------|---------|
| ESP32 family | ✅ | ❌ | ❌ | ❌ | ❌ |
| STM32 F2/F4/F7/H7/L4 (not Mbed) | ❌ | ✅ | registered, not implemented | registered, not implemented | ❌ |
| Teensy 4.x | ❌ | ✅ (not validated on hardware) | registered, pin setup incomplete | ❌ | ❌ |
| RP2040/RP2350 | ❌ | ✅ | ✅ | ✅ | ❌ |
| SAMD21 | ❌ | ✅ | ❌ | ❌ | ❌ |
| SAMD51 | ❌ | ❌ | ❌ | ❌ | ❌ |
| nRF52 | ❌ | ✅ | nRF52840/52833 only | ❌ | ❌ |

On ESP32, multi-lane SPI output moved to the channel drivers (see [esp/32](./esp/32/README.md)).

#### Adding a New Platform

See [shared/SPI_MANAGER_PATTERN.md](./shared/SPI_MANAGER_PATTERN.md) for a detailed implementation guide and template code for adding SPI hardware support to a new platform

### Controller types in FastLED

FastLED provides two primary controller categories. Choose based on your LED chipset and platform capabilities.

#### 1) Clockless (one‑wire NRZ)

- For WS2811/WS2812/WS2812B/SK6812 and similar “NeoPixel”‑class LEDs
- Encodes bits as precisely timed high/low pulses (T0H/T1H/T0L/T1L)
- Implemented with tight CPU timing loops, SysTick, or hardware assist (e.g., [ESP32 RMT or PARLIO](./esp/32/README.md))
- Available as single‑lane and, on some platforms, multi‑lane “block clockless” drivers
- Sensitive to long interrupts; keep ISRs short during `show()`

Special cases:
- ESP32 offers multiple backends for clockless output (see [esp/32](./esp/32/README.md)):
  - RMT (default on ESP32, S2, S3 and C3; per‑channel timing)
  - PARLIO (default on ESP32‑P4, C6, H2 and C5)
  - I2S (ESP32) or LCD_CAM (ESP32‑S3) parallel via `fl::Bus::FLEX_IO` (many strips with identical timing)
  - Clockless over SPI (WS2812‑class only)

#### 2) SPI (clocked)

- For chipsets with data+clock lines (APA102/DotStar, SK9822, LPD8806, WS2801)
- Uses hardware SPI peripherals to shift pixels with explicit clocking
- Generally tolerant of interrupts and scales to higher data rates more easily
- Requires an SPI‑capable LED chipset (not for WS2812‑class, except the ESP32 “clockless over SPI” path above)

### Picking the right path

- WS2812/SK6812 → Clockless controllers (ESP32: the chip default, RMT or PARLIO; `fl::Bus::FLEX_IO` for many identical strips)
- APA102/SK9822/DotStar → SPI controllers for stability and speed
- Prefer [neopixelbus](./neopixelbus/README.md) or [adafruit](./adafruit/README.md) adapters if you rely on those ecosystems but want to keep FastLED’s API
RP2040 (PIO clockless) needs no special defines; use standard WS2812 addLeds call.

### Backend selection cheat sheet

- [ESP32](./esp/32/README.md) clockless: RMT or PARLIO by default (chip dependent), I2S/LCD_CAM parallel (many identical strips), or SPI‑WS2812 path (WS2812‑only)
  - See the ESP32 README for parallel output on ESP32 and ESP32‑S3, and for RMT4 vs RMT5 selection.
- Teensy 3.x/4.x: clockless (single or block multi‑lane), plus OctoWS2811/SmartMatrix integrations (see [arm/k20](./arm/k20/README.md), [arm/mxrt1062](./arm/mxrt1062/README.md))
- [AVR](./avr/README.md): clockless WS2812 and SPI chipsets; small devices benefit from fewer interrupts during `show()`

### Troubleshooting and tips

- First‑pixel flicker or color glitches often indicate interrupt interference. Reduce background ISRs (Wi‑Fi/BLE/logging) during `FastLED.show()` or select a hardware‑assisted backend.
- Power and level shifting matter: WS281x typically need 5V data at sufficient current; ensure a common ground between controller and LEDs.
- On ARM families, PROGMEM is typically disabled (`FASTLED_USE_PROGMEM=0`); on AVR it is enabled.
- For very large installations, consider parallel outputs (OctoWS2811 on Teensy, `fl::Bus::FLEX_IO` on ESP32) and DMA‑friendly patterns.

### How to implement a clockless controller

Clockless controllers generate the one‑wire NRZ waveforms used by WS281x‑class LEDs by toggling a GPIO with precise timings. FastLED’s clockless base controllers accept three timing parameters per bit: T1, T2, T3.

#### T1/T2/T3 vs T0H/T0L/T1H/T1L

The timing model is:

- At T=0: line goes high to start a bit
- At T=T1: drop low to transmit a 0‑bit (T0H just ended)
- At T=T1+T2: drop low to transmit a 1‑bit (T1H just ended)
- At T=T1+T2+T3: bit cycle ends; next bit can start

Mapping to datasheet values:

- T1 = T0H
- T2 = T1H − T0H
- T3 = duration − T1H

Where duration is the longer of the two bit periods: `max(T0H + T0L, T1H + T1L)`.

Example (WS2812B, T0H=400, T0L=850, T1H=850, T1L=400 ns): T1=400, T2=450, T3=400.

For interactive conversion use `uv run ci/tools/led_timing_conversions.py`.

Notes:
- Some platforms express timings in CPU cycles rather than nanoseconds; FastLED provides converters/macros to derive cycle counts.
- See the platform‑specific `ClocklessController` implementation for the required units and conversion helpers.

#### Multilane output

“Multilane” or “block clockless” controllers send several strips in parallel by transposing pixel data into per‑bit planes and toggling multiple pins simultaneously.

- Benefits: High aggregate throughput; useful for matrices and large installations.
- Constraints: All lanes must share the same timing and frame cadence; ISR windows apply across all lanes during output.

Supported in this codebase:

- Teensy 3.x (K20): [clockless_block_arm_k20.h](./arm/k20/README.md)
- Teensy 3.6 (K66): [clockless_block_arm_k66.h](./arm/k66/README.md)
- Teensy 4.x (i.MX RT1062): [block_clockless_arm_mxrt1062.h](./arm/teensy/teensy4_common/README.md)
- Arduino Due (SAM3X): [clockless_block_arm_sam.h](./arm/sam/README.md)
- ESP8266: [clockless_block_esp8266.h](./esp/8266/README.md)
- ESP32: parallel channel drivers (PARLIO, I2S, LCD_CAM; see [esp/32](./esp/32/README.md)) provide many‑lane output

Typically single‑lane only in this codebase:

- AVR family
- RP2040/RP2350 by default; `FASTLED_RP2040_CLOCKLESS_PIO_AUTO 1` batches consecutive pins (see [arm/rp](./arm/rp/README.md))
- nRF51/nRF52
- STM32/GIGA (clockless single‑lane in this tree)

For Teensy, also consider OctoWS2811 for DMA‑driven parallel output.

### How to implement a SPI controller

SPI‑driven LEDs use a clocked data line plus a clock line. Implementation is generally simpler and more ISR‑tolerant than clockless.

#### Hardware SPI vs software SPI

- Hardware SPI: Uses the MCU’s SPI peripheral; best performance and CPU efficiency; works with DMA on some platforms.
- Software SPI (bit‑bang): Uses GPIO toggling when a hardware SPI peripheral or pins aren’t available; slower and more CPU‑intensive but universally portable.

FastLED’s SPIOutput abstracts both; platform headers select efficient implementations where available.

#### Common SPI LED chipsets

- APA102 / “DotStar” (and HD variants): Data + clock + per‑pixel global brightness; tolerant of interrupts. See [APA102 controller](../fl/chipsets/apa102.h) definitions.
- SK9822: Protocol compatible with APA102 with minor differences; supported.
- WS2801, LPD8806, LPD6803, P9813, SM16716: Older or niche SPI‑style protocols; supported via specific controllers.

When choosing SPI speed, consult chipset and wiring limits (signal integrity on long runs). Long APA102 runs may require reduced clock rates.

### PROGMEM

Some platforms store constant tables and palettes in flash (program) memory rather than RAM. FastLED abstracts PROGMEM usage via macros; support varies by platform.

- AVR: Full PROGMEM support; default `FASTLED_USE_PROGMEM=1`. Flash is separate from RAM; use `pgm_read_` accessors for reads.
- ESP8266: PROGMEM supported; see [progmem_esp8266.h](./esp/8266/progmem_esp8266.h). Provides `FL_PROGMEM`, `FL_PGM_READ_*`, and `FL_ALIGN_PROGMEM` (4‑byte alignment) helpers.
- ESP32, ARM (Teensy, SAMD21/51, RP2040, STM32/GIGA, nRF): Typically treat constants as directly addressable; FastLED defaults to `FASTLED_USE_PROGMEM=0` on these families to avoid unnecessary indirection.

Aligned reads for PROGMEM:

- On platforms that require alignment (e.g., ESP8266), use 4‑byte alignment for multibyte table entries to avoid unaligned access traps. FastLED exposes `FL_ALIGN_PROGMEM` for this purpose.

Platforms without PROGMEM (or where it’s a no‑op in this codebase):

- Most ARM families (SAMD, STM32, nRF, RP2040) and ESP32 use memory‑mapped flash; PROGMEM macros are disabled here via `FASTLED_USE_PROGMEM=0`.

Check each platform’s `led_sysdefs_*` header for the recommended PROGMEM and interrupt policy.

### Common feature defines

These are commonly available across multiple platforms. Pass them as build defines (e.g., `build_flags` in `platformio.ini`), and define them prior to including `FastLED.h`.

- `FASTLED_USE_PROGMEM` — Control PROGMEM usage (enabled on AVR, typically disabled elsewhere)
- `FASTLED_ALLOW_INTERRUPTS` — Allow interrupts during `show()` (platform defaults vary)
- `FASTLED_INTERRUPT_RETRY_COUNT` — Global retry count when timing is disrupted
- `FASTLED_DEBUG_COUNT_FRAME_RETRIES` — Enable counters/logging of frame retries due to timing issues

For platform‑specific feature defines (e.g., ESP32 RMT/I2S knobs, RP2040 PIO selection, Teensy/STM32 options), see the README in that platform’s directory:

- [ESP32](./esp/32/README.md)
- [AVR](./avr/README.md)
- [ARM families](./arm/README.md) (SAMD, RP2040, STM32/GIGA, nRF, Teensy, Renesas)
- [ESP8266](./esp/8266/README.md)
- [WASM](./wasm/README.md)
- Adapters: [Adafruit](./adafruit/README.md), [NeoPixelBus](./neopixelbus/README.md)
