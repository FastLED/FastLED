# WCH CH32

Compile-only platform skeleton for the CH32V003 (RV32EC, 48 MHz, 16 KB flash,
2 KB SRAM, no hardware multiply). Nothing here has run on silicon yet. Tracking
issue: <https://github.com/FastLED/FastLED/issues/3755>.

## What works

- Detection: `FL_IS_WCH`, `FL_IS_WCH_CH32V00X`, `FL_IS_WCH_CH32V003`.
- `FastPin<>` for PA1, PA2, PC0-PC7 and PD0-PD7, by OpenWCH pin number or by
  name (`FastPin<PC4>`).
- `fl::pinMode`, `fl::digitalWrite`, `fl::analogRead` and `fl::analogWrite`, through
  the Arduino core.

## What does not

- **No clockless driver.** `addLeds<WS2812, ...>` and every other clockless
  chipset stops with a compile-time error. A driver needs its waveform checked on
  a scope first.
- **Clocked chipsets (APA102 and similar) are untested.** They compile and link
  through the generic software SPI. No hardware SPI driver exists.
- `fl::delayNanoseconds` uses the generic, uncalibrated loop. It runs longer than
  asked, so do not time a protocol with it.
- `fl::setPwmFrequency` returns -4. The Arduino core has one PWM frequency for all
  pins, so a per-pin setting cannot be kept.
- Other WCH parts (CH32V002/V004/V005/V006/V007, V10x, V20x, V30x, X035, L103) are not
  detected and stop at "This platform isn't recognized by FastLED".

## Building

Most bundled examples use a clockless chipset, `Blink` included, so they stop at the
error above. Put a pin-only sketch in a directory of its own, for example
`/tmp/WchToggle/WchToggle.ino`:

```cpp
#include <FastLED.h>

void setup() { FastPin<PC4>::setOutput(); }
void loop() {
    FastPin<PC4>::toggle();
    delay(500);
}
```

```bash
bash compile ch32v003 --examples /tmp/WchToggle
```

This uses fbuild, which supplies the OpenWCH Arduino core and
xPack `riscv-none-elf-gcc` 14 with `-march=rv32ec_zicsr -mabi=ilp32e`.

The Arduino core alone uses about 8.9 KB of flash and 1.2 KB of SRAM, so the part
is in the `tiny` memory tier (`FL_PLATFORM_HAS_TINY_MEMORY=1`).

## Pins to avoid

- PD1 is SWIO, the only programming and debug line. A sketch that drives it can
  lock the programmer out until the part is erased at power-up.
- PD7 is NRST unless the option bytes say otherwise.
- The 8- and 16-pin packages bond out fewer pads than the table lists.

## Registers

All register access goes through the vendor `<ch32v00x.h>` (`GPIO_TypeDef`,
`RCC`). The part has a DMA controller, SPI1, TIM1 and TIM2 for a later driver, but
no code here uses them.
