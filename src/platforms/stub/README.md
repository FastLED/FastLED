# FastLED Platform: stub

Native (no‑hardware) platform used for tests and host builds; may delegate to WASM clockless for browser builds or a generic stub.

## Files (quick pass)
- `fastled_stub.h`: Aggregator enabling stub clockless and SPI; defines `HAS_HARDWARE_PIN_SUPPORT` for compatibility.
- `clockless_stub.h`: Selects the WASM clockless backend when `FL_IS_WASM` is set; otherwise, when `FASTLED_STUB_IMPL` is set, it includes `clockless_channel_stub.h` (`clockless_stub_generic.h` is no longer included).

## Subdirectories
- `generic/`: Generic stub sysdefs (`led_sysdefs_generic.hpp`).

## Behavior
- Used by C++ unit tests and host builds to provide a hardware‑free implementation. When compiled to WASM, this path can route to the WASM clockless backend for browser visualization.

## Unit test usage

- The stub platform is the default for C++ unit tests. It provides no‑hardware implementations for pin, SPI, and clockless paths so rendering logic can be validated on hosts.
- Tests that verify export behavior use the `shared/active_strip_data` facilities to snapshot frame/strip data without physical LEDs.
- When targeting browser demos, the stub can route to the WASM clockless backend under `emscripten` to visualize frames without hardware.

## Optional feature defines

- **`FASTLED_STUB_IMPL`**: Enable stubbed platform behavior. Default set in `led_sysdefs_stub_generic.h` when targeting stub builds.
- **`FASTLED_NO_ARDUINO_STUBS`**: Disable FastLED's Arduino stub implementations (functions like `millis()`, `micros()`, `delay()`, `pinMode()`, etc. and macros like `digitalPinToBitMask`, `HIGH`, `LOW`, etc.). Use this when integrating with Arduino mock frameworks like ArduinoFake to avoid symbol conflicts. When defined, you must provide these functions/symbols from another library.
- **`FASTLED_HAS_MILLIS`**: Default `1`.
- **`FASTLED_ALLOW_INTERRUPTS`**: Default `1`.
- **`FASTLED_USE_PROGMEM`**: Default `0`.
- **`FASTLED_ALL_PINS_HARDWARE_SPI`**: Defined in `fastspi_stub_generic.h` for compatibility.
- **`FASTLED_USE_PTHREAD_YIELD`**: Optional. When defined, `yield()` in `time_stub.cpp.hpp` calls `sched_yield()`.

Define before including `FastLED.h` to override.

### Using with ArduinoFake

When using ArduinoFake or similar Arduino mock frameworks for testing:

Pass `-DFASTLED_NO_ARDUINO_STUBS` as a build flag, so that FastLED's own translation units see it too. Then include ArduinoFake before FastLED:

```cpp
#include <ArduinoFake.h>
#include <FastLED.h>
```

This prevents conflicts between FastLED's stub implementations and ArduinoFake's mock implementations.
