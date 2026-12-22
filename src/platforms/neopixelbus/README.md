# FastLED Platform: neopixelbus

NeoPixelBus integration providing a FastLED‑compatible clockless controller implemented on top of the NeoPixelBus library.

## Files (quick pass)
- `clockless.h`: Adapter layer. Provides `NeoPixelBusClocklessController` and `NeoPixelBusLikeClocklessT` templates that translate FastLED pixel data to NeoPixelBus (`Begin/Show`, method selection per platform, color feature mapping), wired into `fl::ClocklessControllerImpl` when `FASTLED_USE_NEOPIXEL_BUS=1` is defined before `FastLED.h`. Includes an RGBW variant (`NeoPixelBusRGBWController`).

## Method and color selection
- Method auto‑selection: `NeoPixelBusMethodSelector<DATA_PIN, TIMING>::DefaultMethod` selects 800 kHz or 400 kHz methods from the chipset timing period (on ESP32, dynamic `NeoEsp32RmtN800KbpsMethod` / `NeoEsp32RmtN400KbpsMethod` allocating a distinct RMT channel per controller up to `NeoBusChannel_COUNT`), and rejects unsupported bit rates at compile time.
- Color feature mapping: FastLED's `PixelController<RGB_ORDER>` already orders pixel bytes into wire order, so `NeoPixelBusColorFeature<RGB_ORDER>` uses identity wire pass-through (`NeoRgbFeature`, and `NeoRgbwFeature` for RGBW) to avoid permuting RGB order twice.

## Behavior and constraints
- Recreates the bus if pixel count changes (to match FastLED buffer size).
- `CanShow()` checked before sending; avoids overlapping updates.
- RGBW variant extracts a basic white channel (min(R,G,B)) before sending.

## Notes
- Good option when you want NeoPixelBus’s platform backends or advanced features, while keeping FastLED’s API on top.

## Defaults per platform

Method selection examples (subject to NeoPixelBus version/platform):

- ESP32: `NeoEsp32Rmt0800KbpsMethod` for GRB @ 800 Kbps (WS2812‑class)
- ESP8266: `NeoEsp8266BitBang800KbpsMethod` or UART‑based variants depending on pin
- AVR: `NeoAvr800KbpsMethod`

RGB order mapping:

- FastLED `RGB` → NeoPixelBus `NeoRgbFeature`
- FastLED `GRB` → NeoPixelBus `NeoGrbFeature`
- FastLED `RGBW` (emulated white) → NeoPixelBus `NeoGrbwFeature` path in the RGBW controller

Note: Actual defaults may change with NeoPixelBus releases; `NeoPixelBusMethodSelector<DATA_PIN>::DefaultMethod` is the source of truth at compile time.

## Optional feature defines

- **`FASTLED_USE_NEOPIXEL_BUS`**: Default `0` (unless building docs). When `1`, enables the NeoPixelBus adapter; requires `NeoPixelBus.h`. If the header is missing, the adapter disables itself with an error.

Supported include orders:
- **Replace the default clockless driver:** `#define FASTLED_USE_NEOPIXEL_BUS 1` before `#include <FastLED.h>` (with or without a prior `#include <NeoPixelBus.h>` or subsequent `#include "platforms/neopixelbus/clockless.h"`). `fl::ClocklessControllerImpl` dispatches chipset controllers (`WS2812`, `NEOPIXEL`, etc.) to `fl::NeoPixelBusClocklessController`.
- **Use explicitly alongside FastLED's default driver:** `#include <FastLED.h>` without `FASTLED_USE_NEOPIXEL_BUS`, then `#define FASTLED_USE_NEOPIXEL_BUS 1` and `#include "platforms/neopixelbus/clockless.h"`, and instantiate `fl::NeoPixelBusClocklessController` or `fl::NeoPixelBusRGBWController` directly.
