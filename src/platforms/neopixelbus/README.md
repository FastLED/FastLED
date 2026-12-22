# FastLED Platform: neopixelbus

NeoPixelBus integration providing a FastLED‑compatible clockless controller implemented on top of the NeoPixelBus library.

## Files (quick pass)
- `clockless.h`: Adapter layer. Provides `NeoPixelBusClocklessController` and `NeoPixelBusLikeClocklessT` templates that translate FastLED pixel data to NeoPixelBus (`Begin/Show`, method selection per platform, color feature mapping), wired into `fl::ClocklessControllerImpl` when `FASTLED_USE_NEOPIXEL_BUS=1` is defined before `FastLED.h`. Includes an RGBW variant (`NeoPixelBusRGBWController`).

## Method and color selection
- Method auto‑selection: `NeoPixelBusMethodSelector<DATA_PIN, TIMING>::DefaultMethod` selects 800 kHz (`1100–1400 ns` bit period) or 400 kHz (`2200–2800 ns` bit period) methods from `TIMING`, and rejects out-of-band timings (such as `TIMING_UCS1912` or 1600 kHz chipsets) at compile time.
  - On ESP32 with ESP-IDF 4.x, selects dynamic `NeoEsp32RmtN800KbpsMethod` / `NeoEsp32RmtN400KbpsMethod`, allocating a distinct RMT channel per controller up to `NeoBusChannel_COUNT`.
  - On ESP32 with ESP-IDF 5.x (and ESP32-C6/H2), selects `NeoEsp32BitBang800KbpsMethod` / `NeoEsp32BitBang400KbpsMethod` to avoid linking NeoPixelBus's deprecated legacy `driver/rmt.h` alongside IDF 5.x `driver_ng` (which otherwise aborts at boot via `check_rmt_legacy_driver_conflict`).
- Color feature mapping: FastLED's `PixelController<RGB_ORDER>` already orders pixel bytes into wire order, so `NeoPixelBusColorFeature<RGB_ORDER>` uses identity wire pass-through (`NeoRgbFeature`, and `NeoRgbwFeature` when `getRgbw().active()` or using `NeoPixelBusRGBWController`) to avoid permuting RGB order twice.

## Behavior and constraints
- Recreates the bus if pixel count changes (to match FastLED buffer size).
- `CanShow()` checked before sending; avoids overlapping updates.
- Supports both 3-channel RGB strips and 4-channel RGBW strips (`WS2814` / `setRgbw()` via `NeoRgbwFeature`, plus `NeoPixelBusRGBWController`).
- On ESP32 with ESP-IDF 4.x, each initialized controller reserves one lifetime `NeoBusChannel` slot up to `NeoBusChannel_COUNT` (released on destruction).

## Defaults per platform

Method selection examples (subject to NeoPixelBus version/platform):

- ESP32 (IDF 4.x): `NeoEsp32RmtN800KbpsMethod` / `NeoEsp32RmtN400KbpsMethod` (dynamic channel allocation)
- ESP32 (IDF 5.x / C6 / H2): `NeoEsp32BitBang800KbpsMethod` / `NeoEsp32BitBang400KbpsMethod`
- ESP8266: `NeoEsp8266Uart1800KbpsMethod` / `NeoEsp8266Uart1400KbpsMethod`
- AVR: `NeoAvr800KbpsMethod` / `NeoAvr400KbpsMethod`
- ARM: `NeoArm800KbpsMethod` / `NeoArm400KbpsMethod`

RGB order mapping:

- All FastLED `RGB_ORDER` values (`RGB`, `GRB`, `BRG`, etc.) → `NeoRgbFeature` (identity pass-through; FastLED performs the channel permutation once in `PixelController<RGB_ORDER>`)
- RGBW (`setRgbw()` / `WS2814` / `NeoPixelBusRGBWController`) → `NeoRgbwFeature` (identity 4-byte wire pass-through)

Note: Actual defaults may change with NeoPixelBus releases; `NeoPixelBusMethodSelector<DATA_PIN, TIMING>::DefaultMethod` is the source of truth at compile time.

## Optional feature defines

- **`FASTLED_USE_NEOPIXEL_BUS`**: Default `0` (unless building docs). When `1`, enables the NeoPixelBus adapter; requires `NeoPixelBus.h`. If the header is missing, the adapter disables itself with an error.

Supported include orders:
- **Replace the default clockless driver:** `#define FASTLED_USE_NEOPIXEL_BUS 1` before `#include <FastLED.h>` (with or without a prior `#include <NeoPixelBus.h>` or subsequent `#include "platforms/neopixelbus/clockless.h"`). `fl::ClocklessControllerImpl` dispatches chipset controllers (`WS2812`, `NEOPIXEL`, etc.) to `fl::NeoPixelBusClocklessController`.
- **Use explicitly alongside FastLED's default driver:** `#include <FastLED.h>` without `FASTLED_USE_NEOPIXEL_BUS`, then `#define FASTLED_USE_NEOPIXEL_BUS 1` and `#include "platforms/neopixelbus/clockless.h"`, and instantiate `fl::NeoPixelBusClocklessController` or `fl::NeoPixelBusRGBWController` directly.
