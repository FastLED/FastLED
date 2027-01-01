# FastLED Platform: adafruit

Adafruit_NeoPixel integration providing a FastLED‑compatible clockless controller implemented on top of Adafruit’s driver.

## Files (quick pass)
- `clockless.h`: Adapter layer. Exposes the `AdafruitWS2812Controller<DATA_PIN, RGB_ORDER>` template that marshals FastLED pixel data to an `Adafruit_NeoPixel` instance. Timing is managed by the Adafruit library.

## Usage and detection
- Opt in with `FASTLED_USE_ADAFRUIT_NEOPIXEL`, undefined by default. Set it as a build flag (`-DFASTLED_USE_ADAFRUIT_NEOPIXEL`): it switches the `WS2812`/`NEOPIXEL` controller to the adapter, and the driver is compiled in FastLED's own translation unit, which does not see a `#define` written in the sketch.
- Also put an unconditional `#include <Adafruit_NeoPixel.h>` in the sketch. The header can be visible without the library being linked (the Teensy core bundles it), and fbuild only links libraries that the sketch includes unconditionally. Without the include the build can fail with undefined references to `Adafruit_NeoPixel`.
- With the flag set and `Adafruit_NeoPixel.h` available, the real driver (`clockless_real.hpp`) is used. Otherwise `clockless.cpp.hpp` builds `clockless_fake.hpp`, a driver that only warns at runtime.
- Color order: FastLED’s `PixelController` applies RGB ordering; the adapter always feeds RGB into Adafruit’s API.
- Timings: the controller has no `T1/T2/T3` template parameters; Adafruit’s driver handles signal generation and timing per platform.

## Notes
- This path is useful when Adafruit’s platform backends (e.g., some boards/cores) are preferred or more stable for your setup.
- Performance characteristics and memory usage follow Adafruit_NeoPixel; expect different throughput vs native FastLED clockless drivers.

## Optional feature defines

- **`FASTLED_USE_ADAFRUIT_NEOPIXEL`**: Default undefined. When defined, enables the Adafruit adapter; requires the Adafruit_NeoPixel library.

Pass it as a build flag; defining it only in the sketch selects the adapter type but links the warning-only driver.

## Compatibility and color order

Supported color orders: FastLED’s `PixelController` handles byte reordering before passing data to Adafruit_NeoPixel. Typical orders like GRB/RGB/BRG are supported transparently.

Constraints vs native FastLED timing:

- Timing is wholly delegated to Adafruit_NeoPixel. The controller has no `T1/T2/T3` template parameters; use Adafruit’s platform timings.
- Throughput and CPU usage may differ from FastLED’s native clockless or RMT/I2S backends. If you need multi‑strip parallelism or strict ISR windows, consider native drivers instead.
