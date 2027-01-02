# FastLED Platform: apollo3

Ambiq Apollo3 platform support.

## Files (quick pass)
- `fastled_apollo3.h`: Aggregator; includes `fastpin_apollo3.h`, `fastspi_apollo3.h`, `clockless_apollo3.h`.
- `fastpin_apollo3.h`: Pin helpers using Ambiq fastgpio; `FastPin<0>` through `FastPin<32>`, with pin number equal to pad number. Defines `HAS_HARDWARE_PIN_SUPPORT` unless `FASTLED_FORCE_SOFTWARE_PINS` is set.
- `fastspi_apollo3.h`: Bit‑banged SPI via fastgpio (all pins usable). Provides `APOLLO3HardwareSPIOutput` with `writeBytes`, `writePixels`, and bit‑level toggling.
- `clockless_apollo3.h`: Clockless WS281x controller using SysTick for timing on Apollo3 Blue; sets `FL_CLOCKLESS_CONTROLLER_DEFINED`.

## Supported boards and toolchains

Known‑good Arduino cores/boards:

- SparkFun Apollo3 (Artemis) core and boards: Edge, Thing Plus, ATP, Artemis Nano, LoRa Thing Plus (expLoRaBLE)
- Ambiq SDK‑based environments via the SparkFun core

Toolchain notes:

- `fastpin_apollo3.h` toggles pins through the core's `am_hal_gpio_fastgpio_*` APIs, so the core must provide them.

Timing caveats:

- `clockless_apollo3.h` relies on SysTick for delay loops; large interrupt windows can corrupt WS281x signaling. Prefer short ISRs during frame output.
- For best stability, keep the BLE stack idle during `show()` and avoid heavy serial printing.
