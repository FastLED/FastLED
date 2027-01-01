# FastLED Platform: esp

ESP platform support covering ESP8266 and ESP32 (Xtensa and RISC‑V variants), with multiple output backends (RMT, I2S‑parallel, and clockless SPI for WS2812‑class LEDs).

## Top‑level files (quick pass)
- `compile_test.hpp`: Compile‑time assertions for ESP8266/ESP32 flags (PROGMEM usage, interrupts policy, F_CPU, architecture guards, millis availability, driver feature checks).
- `esp_assert.h`: Lightweight `FASTLED_ASSERT` macro that prints via `fl::sstream` without pulling heavy logging.
- `esp_version.h`: IDF version detection/fallback macros for toolchains lacking `esp_idf_version.h`.
- `int.h`: ESP‑friendly integer/pointer typedefs in `fl::`.
- `_build.cpp.hpp`: Unity-build include list for this directory.

## Subdirectories
- `32/` (ESP32 family)
  - `core/fastled_esp32.h`: Aggregator; selects one of the clockless drivers based on IDF features/macros.
  - Clockless drivers:
    - `drivers/rmt/clockless_rmt_esp32.h`: RMT backend; dispatches to `drivers/rmt/rmt_4/` (IDF4) or `drivers/rmt/rmt_5/` (IDF5) implementations.
    - `drivers/i2s/` (ESP32) and `drivers/lcd_spi/` (ESP32-S3): parallel backends, up to 16 strips (same timings).
    - `drivers/parlio/`: PARLIO parallel backend (ESP32-P4/C6/H2/C5).
    - `drivers/spi/idf5_clockless_spi_esp32.h`: Clockless over SPI (ESP-IDF 5 and newer).
  - RMT5 driver: `drivers/rmt/rmt_5/channel_driver_rmt.h` and helpers.
  - Console I/O: `io_esp_idf.hpp`.
  - Pin/SPI headers: `core/fastpin_esp32.h`, `core/fastspi_esp32.h`.

- `8266/` (ESP8266 family)
  - `clockless_esp8266.h`: Single‑lane clockless controller using cycle counter with interrupt handling and frame retry handling.
  - `clockless_block_esp8266.h`: Multi‑lane “blockless” controller (transpose + timed output across lanes).
  - `fastpin_esp8266.h`: Direct GPIO access helpers and pin mappings for ESP8266 variants and NodeMCU/D1 mappings.
  - `fastspi_esp8266_hspi.h`: Register-level HSPI (SPI1) driver for the hardware SPI pair (channel API `Bus::SPI`).

## Backend selection quick guide

`addLeds` uses the default driver of the chip. To pick another one:

- RMT (recommended for most projects): name `fl::Bus::RMT` in `addLeds`.
  - IDF 4.x uses `drivers/rmt/rmt_4/`, IDF 5.x uses `drivers/rmt/rmt_5/` automatically via `ESP_IDF_VERSION`.
  - Best choice when strips have differing timings or when you want per‑channel independence.
- I2S / LCD_CAM parallel (ESP32 and ESP32-S3; many strips, same timing): name `fl::Bus::FLEX_IO` in `addLeds`. On ESP32-P4/C6/H2/C5 the same name selects PARLIO.
  - Drives up to 16 strips in parallel with identical WS281x timings (8 on ESP32-H2 and ESP32-C5, whose PARLIO has 8 data lines). All strips must share the same protocol/timing.
  - Good for LED matrices/walls when memory for DMA buffers is available.
- Clockless over SPI (WS2812‑class only, ESP-IDF 5 and newer): name `fl::Bus::SPI` in `addLeds`.
  - Uses SPI to approximate WS2812 timings; lower CPU overhead than bit‑bang, but limited to WS2812‑compatible LEDs.

IDF version notes:

- `esp_version.h` provides a robust `ESP_IDF_VERSION` macro shim so you can write portable conditionals.
- RMT API differs substantially between IDF 4 and 5; the dispatcher inside `drivers/rmt/clockless_rmt_esp32.h` selects the correct layer.

Typical pitfalls:

- Long ISRs (Wi‑Fi, BLE, heavy logging) can introduce jitter. Prefer RMT or I2S if your application has significant background activity.
- I2S requires uniform timings across lanes. If you mix device types (e.g., WS2812B and SK6812), prefer RMT.
- For high throughput, reduce logging (see `32/core/esp_log_control.h`) and call `FastLED.show()` from a task on a core with fewer interrupts.

## Behavior and constraints
- ESP32 default for WS2812-type strips: `ClocklessController` in `clockless.h` takes the first driver that applies.
  1. PARLIO on P4, C5, C6 and H2, if `FASTLED_ESP32_HAS_PARLIO` is 1.
  2. RMT, if `FASTLED_ESP32_HAS_RMT` is 1 and `FASTLED_ESP32_USE_CLOCKLESS_SPI` is not defined.
  3. SPI, if `FASTLED_ESP32_HAS_CLOCKLESS_SPI` is 1.
  4. The blocking controller.

  The `FASTLED_ESP32_HAS_*` macros default to what the chip and the ESP-IDF version support. PARLIO and SPI need ESP-IDF 5 or newer.
- ESP8266 path uses cycle‑counter‑based timing; NMIs and interrupt durations can force frame retries or early aborts to maintain signal quality.
