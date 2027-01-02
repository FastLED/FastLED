# FastLED Platform: ESP32 (Xtensa/RISC‑V)

ESP32 family support with multiple clockless backends.

## Aggregator & sysdefs
- `core/fastled_esp32.h`: Includes the pin, SPI and clockless headers that the chip supports (`feature_flags/enabled.h`).
- `core/led_sysdefs_esp32.h`: ESP32 system defines (architecture flags, millis support, interrupt policy).
- `core/esp_log_control.h`: Lightweight logging control (avoid heavy vfprintf dependency).

## Backends
- RMT:
  - `drivers/rmt/clockless_rmt_esp32.h`: Common entry; dispatches to IDF4/IDF5 layers.
  - `drivers/rmt/rmt_4/`: IDF4 RMT implementation.
  - `drivers/rmt/rmt_5/`: IDF5 RMT implementation.
- PARLIO (parallel, ESP32-P4/C6/H2/C5, IDF5): `drivers/parlio/`.
- I2S / LCD_CAM parallel (many strips, same timing):
  - `drivers/i2s_spi/`, `drivers/i2s/`: original ESP32, over I2S.
  - `drivers/lcd_spi/`: ESP32-S3, over LCD_CAM.
  - `drivers/lcd_cam/`: ESP32-P4 LCD_RGB.
- Clockless over SPI (IDF5): `drivers/spi/`.

## Pins, SPI, timing
- `core/fastpin_esp32.h`: Pin helpers for direct GPIO.
- `core/fastspi_esp32.h`: SPI backend dispatch.
- `core/clock_cycles.h`: Timing helpers.

## Behavior & selection
- `addLeds` links the default driver of the chip. For clockless strips that is RMT on ESP32, S2, S3 and C3, and PARLIO on ESP32-P4, C6, H2 and C5 (`platforms/esp/clockless.h`). ESP32-C2 has no RMT support here and falls back to clockless over SPI.
- Name another driver with the last template argument, e.g. `fl::Bus::FLEX_IO`.
- `ESP_IDF_VERSION` (from `platforms/esp/esp_version.h`) determines RMT4 vs RMT5.
- I2S requires identical timing across all strips; RMT handles per‑channel timing.

## Parallel output on ESP32 and ESP32-S3

WS2812-type strips use RMT on these chips by default. `fl::Bus::FLEX_IO` sends up to 16 strips in parallel, over I2S on the original ESP32 and over LCD_CAM on ESP32-S3:

```cpp
FastLED.addLeds<WS2812, PIN, GRB, fl::Bus::FLEX_IO>(leds, NUM_LEDS);
```

- Driver files: `drivers/i2s_spi/` and `drivers/i2s/` (ESP32), `drivers/lcd_spi/` (ESP32-S3).
- The old build flags `FASTLED_ESP32_I2S`, `FASTLED_USES_ESP32S3_I2S` and `FASTLED_ESP32_LCD_DRIVER` have no effect; the compiler prints a message. `FASTLED_ESP32_I2S_NUM_DMA_BUFFERS` and `FASTLED_I2S_MAX_CONTROLLERS` have no effect.

## Optional feature defines

- **`FASTLED_USE_PROGMEM`**: Control PROGMEM usage on ESP32. Default `0` in `led_sysdefs_esp32.h`.
- **`FASTLED_ALLOW_INTERRUPTS`**: Allow interrupts during show. Default `1` in `led_sysdefs_esp32.h`.
- **`FASTLED_ESP32_RAW_PIN_ORDER`**: Pin-order override hook defined in `led_sysdefs_esp32.h` (left undefined by default so the platform headers can choose). Set if you need raw GPIO numbering.

- **Backend selection**
  - **`FASTLED_ESP32_USE_CLOCKLESS_SPI`**: Use clockless-over-SPI instead of RMT for the default `addLeds` controller (IDF5+). It has no effect on chips whose default is PARLIO. See `platforms/esp/clockless.h` and `drivers/spi/idf5_clockless_spi_esp32.h`.
  - RMT availability comes from `FASTLED_ESP32_HAS_RMT` in `platforms/esp/32/feature_flags/enabled.h`.

- **SPI tuning (clocked LEDs)**
  - **Hardware SPI is now enabled by default** on ESP32 via GPIO matrix routing. Any GPIO can be used for `DATA_PIN` and `CLOCK_PIN`.
  - **`FASTLED_ALL_PINS_HARDWARE_SPI`**: **DEPRECATED**. Hardware SPI is now the unconditional default. This define is accepted for backwards compatibility but no longer required.
  - **`FASTLED_FORCE_SOFTWARE_SPI`**: Force software bit-banging SPI instead of hardware SPI. The SPI bus manager will still handle device registration and conflict detection, but all data transmission uses software bit-banging. Use only if hardware SPI causes issues.
  - **`FASTLED_ESP32_SPI_BUS`**: Override the SPI host of the default ESP-IDF SPI backend (`SPI2_HOST` or `SPI3_HOST`). Default `SPI2_HOST` (see `core/fastspi_esp32_idf.h`).
  - For independent per-controller selection with the ESP-IDF backend, pass
    `fl::Esp32SpiBus::HOST2` or `fl::Esp32SpiBus::HOST3` as the final argument:
    `FastLED.addLeds<APA102, DATA, CLOCK, RGB, DATA_RATE_MHZ(20)>(leds, count, fl::Esp32SpiBus::HOST3);`.
    An explicit host uses the native SPI adapter; on ESP32-S3, this bypasses
    the default LCD_CAM SPI driver so two strips can use HOST2 and HOST3
    independently. An omitted override remains `AUTO` and uses the platform
    default SPI driver.
  - **`FASTLED_ESP32_SPI_BULK_TRANSFER`**: When `1`, batches pixels into blocks to reduce transfer overhead and improve throughput at the cost of RAM. Default `0`.
  - **`FASTLED_ESP32_SPI_BULK_TRANSFER_SIZE`**: Bulk block size (CRGBs) when bulk mode is enabled. Default `64`.

- **RMT (IDF4 path in `rmt_4/`)**
  - **`FASTLED_RMT_MEM_WORDS_PER_CHANNEL`**: Override RMT words per channel. Defaults to `SOC_RMT_MEM_WORDS_PER_CHANNEL` on newer IDF or `64` on older.
  - **`FASTLED_RMT_MEM_BLOCKS`**: Number of RMT memory blocks per channel to use. Default `2`. Higher values reduce refill interrupts but consume more shared memory and reduce usable channels per group.
  - **`FASTLED_RMT_MAX_CHANNELS`**: Max TX channels to use. Defaults to SoC capability (e.g., `SOC_RMT_TX_CANDIDATES_PER_GROUP`) or chip-specific constants. Reduce to reserve channels for other RMT users.
  - **`FASTLED_RMT4_TRANSMISSION_TIMEOUT_MS`**: Maximum time in milliseconds to wait for RMT transmission to complete before considering it stuck. Default `2000` (2 seconds). Set to `0` to disable timeout detection.
  - **`FASTLED_ESP32_FLASH_LOCK`**: When set to `1`, blocks flash operations during show to avoid timing disruptions. Default `0`. Note: Currently only supported on IDF 3.x; IDF 4.x+ support is pending.
  - **`FASTLED_INTERRUPT_RETRY_COUNT`**: Global retry count when timing is disrupted (also used by the blockless path). Default `2` in `fastled_config.h`.
  - **`FASTLED_DEBUG_COUNT_FRAME_RETRIES`**: When defined, enable counters/logging of frame retries due to timing issues (used in blockless/clockless drivers).

- **RMT (IDF5 path in `rmt_5/`)**
  - Uses the ESP-IDF v5 RMT TX driver (`ChannelEngineRMT`). On chips with RMT DMA (ESP32-S3) the first TX channel takes the single DMA slot, which costs a fixed 4 KB DMA-capable internal-RAM block.
  - **`FL_RMT5_DMA_AUTO`**: When `1` (default), the driver only takes the DMA channel when the encoded frame is longer than `FL_RMT5_DMA_MIN_SYMBOLS`. Short strips stay on the double-buffered on-chip RMT path and spend no DMA heap. Set `0` to always use DMA when the hardware supports it.
  - **`FL_RMT5_DMA_MIN_SYMBOLS`**: Encoded RMT symbols at or below which a strip counts as short and skips DMA. Default `1024` (one DMA block, about 42 WS2812 RGB LEDs).
  - **`FL_RMT5_USE_DMA`**: Set `0` to force non-DMA for every TX (and RX) channel regardless of strip length. Default `1`.

- **Logging / binary size**
  - **`FASTLED_ESP32_ENABLE_LOGGING`**: Controls inclusion/level of `esp_log` macros via `esp_log_control.h`. Default: enabled only when `SKETCH_HAS_LARGE_MEMORY` is true; otherwise disabled to avoid pulling in heavy printf/vfprintf.
  - **`FASTLED_ESP32_MINIMAL_ERROR_HANDLING`**: When defined and logging is disabled, overrides `ESP_ERROR_CHECK` to abort without logging to keep binary size low.

- **Clock source override**
  - **`F_CPU_RMT_CLOCK_MANUALLY_DEFINED`**: If defined, sets `F_CPU_RMT` explicitly for SoCs where APB clock detection is problematic (e.g., some C6/H2 variants). Otherwise `F_CPU_RMT` derives from `APB_CLK_FREQ`.

- **Arduino startup (Arduino-ESP32 3.3.2–3.3.12)**
  - On these cores (Arduino builds with `CONFIG_AUTOSTART_ARDUINO`, global Serial instances, and not native-USB-on-boot with `ARDUINO_USB_MODE=0`; see `esp32_lazy_serial0_gate.h`), FastLED provides its own copy of the core's `app_main()`/`loopTask()` (`cores/esp32/main.cpp`). The copy leaves Serial0 out of sketches that never use Serial. It creates the loop task with the same stack size, priority and core as the stock code, and it runs even if the sketch never calls `addLeds()`/`show()`.
  - **`FL_ESP32_STOCK_ARDUINO_MAIN`**: Set to `1` to keep the core's stock startup. A `#define` before `#include "FastLED.h"` works without a build flag, so it can be used from the Arduino IDE. It must appear in every file outside FastLED that includes `FastLED.h`, which means every sketch `.ino`/`.cpp` and any other library's source that includes it. A file that includes `FastLED.h` without the define still emits FastLED's weak `app_main`. FastLED's own library objects never emit it, so the define behaves the same whether a build links libraries as objects (Arduino IDE) or as archives (fbuild). Alternatively, pass `-DFL_ESP32_STOCK_ARDUINO_MAIN=1` for the whole build. Use it to check whether FastLED is involved when a sketch misbehaves only after it includes FastLED. For FastLED#5365 (HTTPS requests failing on core 3.3.12), an ESP32-C6 A/B test of stock startup against FastLED's startup showed no difference.

Unless otherwise noted, all defines should be placed before including `FastLED.h` in your sketch.

## `fl::Spi` on ESP32

The only SPI hardware registered for `fl::Spi` on ESP32 is single-lane (`SpiHw1`,
on SPI2 and, where the chip has it, SPI3; see
`drivers/spi_hw_manager_esp32.cpp.hpp`). Pass exactly one data pin: with two or
more, `spi.ok()` returns false.

To drive several clocked strips (APA102, SK9822) in parallel, use the Channel
API with `fl::Bus::FLEX_IO` (I2S on ESP32, LCD_CAM on ESP32-S3, PARLIO on
ESP32-P4/C6/H2/C5). See `src/fl/channels/README.md`.

## `show()`, `wait()`, and FreeRTOS tasks

Normal animation code should not add a fixed delay solely to make
`FastLED.show()` work. The channel manager waits for the previous frame before
it reuses driver-owned data for the next one, and the default ESP32 RMT path
includes the minimum inter-frame latch fix from
[PR #965](https://github.com/FastLED/FastLED/pull/965). A delay does not need to
grow with LED count.

`FastLED.delay(ms)` is an animation helper: it repeatedly calls `show()` while
the interval elapses and yields between calls. Do not use it as a transmission-
completion primitive in a FreeRTOS task.

If a task must know that RMT, I2S, SPI, or another asynchronous backend has
finished on the wire, use the explicit completion API:

```cpp
FastLED.show();
if (!FastLED.wait(1000)) {
    // A driver did not complete within one second.
}
```

The wait cooperatively runs system work, so lower-priority and network tasks can
continue. An application may still use `vTaskDelay()`, `fl::delay()`, or its own
timer to set the animation frame rate; that is task scheduling, not an LED
protocol requirement.

Exact trait-based reset timing for the selectable IDF4 RMT and ESP32-S3 I2S
channel backends is tracked in
[issue #3932](https://github.com/FastLED/FastLED/issues/3932). If a problem is
specific to one of those backends, an arbitrary application delay may hide the
symptom, but fixing the backend timing is the correct solution.

## RMT backends (IDF4 vs IDF5) and how to select

Two RMT implementations exist and are selected by IDF version unless you override it:

- RMT4 (ESP‑IDF v4): legacy FastLED RMT driver in `rmt_4/`
- RMT5 (ESP‑IDF v5+): built on the ESP‑IDF v5 RMT TX driver, in `rmt_5/`

Selection rules:
- Default: `ESP_IDF_VERSION` decides. On IDF < 5, RMT5 is disabled; on IDF ≥ 5, RMT5 is enabled.
- `-D FASTLED_RMT5=0` selects RMT4. **It is only supported on ESP‑IDF 4.x.**

### RMT4 on IDF 5.x is not supported

Forcing `-D FASTLED_RMT5=0` on ESP‑IDF 5.x or newer is rejected at compile time
with a single diagnostic from `FastLED.h`. The legacy TX and RX engines do not
build against IDF 5 headers: `RMTMEM` is no longer exposed publicly, and both
engines predate the current `IChannelDriver` / `RmtRxChannel` contracts.

Earlier releases suggested adding `-D ESP32_ARDUINO_NO_RGB_BUILTIN=1` to get past
the guard. That define silences the guard but does not make the backend compile,
so it is no longer recommended for this purpose. Use the RMT5 backend, which is
already the IDF 5.x default — simply drop `-D FASTLED_RMT5=0`. If you need RMT4,
build against ESP‑IDF 4.x. Tracking issue: FastLED#3936.

Important compatibility note:
- The RMT4 and RMT5 drivers cannot co‑exist in the same sketch/binary. Mixing both (e.g., using IDF v5 `led_strip` alongside FastLED’s RMT4) will trigger an Espressif runtime abort at startup.

Behavioral differences and practical guidance:
- RMT4 (IDF4)
  - Uses ISR-driven double-buffering for LED transmission; a refill that arrives too late ends the frame and is reported as an error.
  - Supports time-multiplexing for >8 LED strips via channel sharing.
  - Enable `FASTLED_ESP32_FLASH_LOCK` to reduce flicker during WiFi activity (IDF 3.x only).

- RMT5 (IDF5)
  - Asynchronous, DMA‑backed LED driver. Your sketch can continue running while a frame is transmitted.
  - Recommended on modern IDF when you want concurrent work during frame output.

- I2S (parallel)
  - Also DMA‑driven; while frame data is being transferred to the peripheral, your loop can continue doing work.

Quick `platformio.ini` examples

- Select RMT4 (legacy path) — requires an ESP‑IDF 4.x platform; rejected at
  compile time on IDF 5.x and newer:
  ```ini
  [env:esp32dev_rmt4]
  ; IDF 4.4 — the release FastLED's esp32dev_idf44 CI job builds against
  platform = espressif32@4.4.0
  board = esp32dev
  framework = arduino
  build_flags =
    -D FASTLED_RMT5=0
  ```
