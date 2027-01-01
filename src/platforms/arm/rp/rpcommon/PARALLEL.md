# Automatic Parallel Output for RP2040/RP2350

## Overview

The automatic parallel output driver enables **seamless parallel LED control** on RP2040/RP2350 platforms using the standard FastLED API. Legacy `addLeds<>()` strips are routed through `fl::SlimBridgeController` onto the shared `ChannelEngineRpPio`, which:

- ✅ Works with standard `FastLED.addLeds()` calls
- ✅ Automatically detects consecutive GPIO pins
- ✅ Groups them for efficient parallel output (batches of 2, 4, or 8 pins)
- ✅ Runs non-consecutive (independent) strips concurrently on their own lanes (#4620)
- ✅ Uses the same `ChannelEngineRpPio` owner as the default path and the Channel API

`FASTLED_RP2040_CLOCKLESS_PIO_AUTO` maps WS2812 `addLeds<>()` onto the same slim bridge as the default path. Consecutive pins with matching LED count and timing are batched into one multi-lane state machine. The old `RectangularDrawBuffer` group manager and CPU transpose step have been removed.

With `FASTLED_RP2040_CLOCKLESS_PIO=0`, clockless strips instead go through `fl::SlimBridgeController` onto the blocking bit-bang engine `ChannelEngineRpBitBang` (`Bus::BIT_BANG`). Interrupts are disabled for each frame.

## Quick Start

### Enable the Driver

Define `FASTLED_RP2040_CLOCKLESS_PIO_AUTO` before including FastLED.h:

```cpp
#define FASTLED_RP2040_CLOCKLESS_PIO_AUTO 1
#include <FastLED.h>

#define NUM_LEDS 100

// Standard FastLED arrays
CRGB leds1[NUM_LEDS];
CRGB leds2[NUM_LEDS];
CRGB leds3[NUM_LEDS];
CRGB leds4[NUM_LEDS];

void setup() {
    // Just use standard addLeds() - automatic parallel grouping!
    FastLED.addLeds<WS2812, 2, GRB>(leds1, NUM_LEDS);  // GPIO 2
    FastLED.addLeds<WS2812, 3, GRB>(leds2, NUM_LEDS);  // GPIO 3 (grouped with 2)
    FastLED.addLeds<WS2812, 4, GRB>(leds3, NUM_LEDS);  // GPIO 4 (grouped with 2-3)
    FastLED.addLeds<WS2812, 5, GRB>(leds4, NUM_LEDS);  // GPIO 5 (grouped with 2-4)
}

void loop() {
    // Update LEDs
    fill_rainbow(leds1, NUM_LEDS, millis() / 10);
    // Standard FastLED.show() - all 4 strips output in parallel!
    FastLED.show();
}
```

## How It Works

### Automatic Pin Grouping

When `FastLED.show()` is called, the engine walks the strips **in the order they were added** and batches adjacent ones:

1. The next strip joins the batch only if its pin is exactly one higher than the previous one and it has the same timing and byte count
2. A run is cut to the largest of 8, 4, 2 or 1 lanes; the remaining strips start the next batch
3. Each batch is one PIO state machine and DMA job. Up to 4 jobs run at once; further jobs wait for a free slot

Add strips in ascending pin order so that they can be batched.

### Parallel Group Sizes

| Consecutive Pins | Batches |
|------------------|---------|
| 2 | 2 lanes |
| 3 | 2 + 1 |
| 4 | 4 lanes |
| 5 | 4 + 1 |
| 6 | 4 + 2 |
| 8 | 8 lanes |

Non-consecutive pins become independent lanes that still run concurrently (#4620).

### Example: Mixed Groups

```cpp
// Pins: 2, 3, 4, 5, 10, 11, 15
FastLED.addLeds<WS2812, 2, GRB>(...);  // ┐
FastLED.addLeds<WS2812, 3, GRB>(...);  // ├─ Group 1: 4-lane parallel (GPIO 2-5)
FastLED.addLeds<WS2812, 4, GRB>(...);  // │
FastLED.addLeds<WS2812, 5, GRB>(...);  // ┘
FastLED.addLeds<WS2812, 10, GRB>(...); // ┬─ Group 2: 2-lane parallel (GPIO 10-11)
FastLED.addLeds<WS2812, 11, GRB>(...); // ┘
FastLED.addLeds<WS2812, 15, GRB>(...); // ── Group 3: Single lane (GPIO 15 alone)
```

**Resources Used:**
- Group 1 (4-pin): 1 PIO state machine + 1 DMA channel
- Group 2 (2-pin): 1 PIO state machine + 1 DMA channel
- Group 3 (1-pin): Uses the same PIO/DMA engine in single-lane mode

## Hardware Requirements

### Pin Consecutiveness (Critical!)

**RP2040/RP2350 PIO hardware requires consecutive GPIO pins for parallel output.**

This is a hardware limitation of the PIO `out pins, N` instruction.

✅ **Valid Configurations:**
```
GPIO 2-3   (2 pins)
GPIO 2-5   (4 pins)
GPIO 10-17 (8 pins)
GPIO 0-7   (8 pins)
```

❌ **Invalid Configurations:**
```
GPIO 2, 4, 6, 8  (non-consecutive - independent lanes, run concurrently)
GPIO 1, 3, 5     (non-consecutive - independent lanes, run concurrently)
```

### GPIO Pin Availability

- **RP2040**: 30 GPIO pins (GPIO 0-29)
- **RP2350**: 48 GPIO pins (GPIO 0-47, some reserved)

**Avoid using:**
- GPIO 19-20 (USB UART on some boards)
- GPIO 23-25 (SPI flash on Pico)
- Pins used for I2C, SPI, UART if needed

**Recommended consecutive ranges:**
- GPIO 2-9 (8 consecutive pins)
- GPIO 10-17 (8 consecutive pins)
- GPIO 20-27 (8 consecutive pins, avoid if using USB UART)

## Performance

### Lane Packing

`ChannelEngineRpPio` packs lane data for its multi-lane state machine internally. The legacy CPU transpose (`parallel_transpose.h`) no longer exists.

### Frame Rate

WS2812B sends one LED in about 30 µs, so a 100-LED batch takes about 3 ms plus the reset gap, however many lanes it has. Frame rate is limited by the longest job, not by the total LED count, as long as the jobs run concurrently.

### Memory Usage

Pixel buffers are owned by the channel engine: roughly one encoded buffer per multi-lane batch. There is no separate `RectangularDrawBuffer` or transpose buffer any more.

**Memory location:**
- RP2040: Main SRAM (264 KB)
- RP2350: Main SRAM (520 KB)
- No PSRAM support (unlike ESP32-S3)

### Resource Usage

**Per batch:**
- 1 PIO state machine (2 PIOs × 4 SMs on RP2040, 3 × 4 on RP2350)
- 1 DMA channel
- a short PIO program

**Example: pins 2-5, 10-11 and 15:** three batches, each with its own state machine and DMA channel.

## Usage

```cpp
#define FASTLED_RP2040_CLOCKLESS_PIO_AUTO 1
#include <FastLED.h>

CRGB leds1[100], leds2[100], leds3[100], leds4[100];

void setup() {
    FastLED.addLeds<WS2812, 2, GRB>(leds1, 100);
    FastLED.addLeds<WS2812, 3, GRB>(leds2, 100);
    FastLED.addLeds<WS2812, 4, GRB>(leds3, 100);
    FastLED.addLeds<WS2812, 5, GRB>(leds4, 100);
}

void loop() {
    FastLED.show();  // Standard API!
}
```

**Benefits:**
- ✅ Standard FastLED API (no custom classes)
- ✅ Works with all FastLED features (brightness, color correction, etc.)
- ✅ Automatic grouping detection
- ✅ Graceful fallback for non-consecutive pins

## Limitations

### Hardware Constraints

1. **Consecutive pins required** for parallel output
   - Hardware limitation of PIO `out pins, N` instruction
   - Non-consecutive pins run as independent concurrent lanes

2. **Maximum 12 DMA channels** (shared with other peripherals)
   - Each parallel group uses 1 DMA channel
   - Jobs beyond the 4 concurrent slots wait their turn

3. **PIO state machines** (8 on RP2040, 12 on RP2350)
   - Each parallel group uses 1 SM
   - Shared with other PIO-based features (SPI, I2C, etc.)

### Software Constraints

1. **Variable strip lengths supported**, but strips with different byte counts are not batched together (no padding)

2. **RGBW mode fully supported** ✅
   - RGBW uses 4 bytes per LED vs 3 for RGB
   - Buffer sizes increase accordingly (4 bytes vs 3 bytes per LED)
   - RGB and RGBW strips are not batched together (see RGBW section below)

3. **Unbatched strips** use the same timing-safe PIO/DMA engine in
   single-lane mode, so mixed consecutive/non-consecutive layouts remain fully
   functional.

## Troubleshooting

### "Failed to claim PIO state machine"

**Cause:** All PIO state machines are in use.

**Solutions:**
- Reduce number of parallel groups (use fewer consecutive pins)
- Disable other PIO-based features (e.g., parallel SPI)
- Batch more strips onto consecutive pins

### "Failed to claim DMA channel"

**Cause:** All 12 DMA channels are in use.

**Solutions:**
- Reduce number of parallel groups
- Disable other DMA-based features
- Batch more strips onto consecutive pins

### Strips flicker or show wrong colors

**Possible causes:**
1. **Power supply issues** (most common)
   - Ensure adequate current capacity (60 mA per LED max)
   - Use external 5V power supply for >50 LEDs
   - Add bypass capacitors (100-1000 µF)

2. **GPIO pin conflict**
   - Check that pins aren't used by other peripherals
   - Avoid GPIO 19-20 (USB UART) if using Serial

3. **Timing issues**
   - WS2812B requires precise timing (handled by PIO)
   - Ensure no interrupt-heavy code in loop()

## Advanced Usage

### Dynamic Strip Addition

Strips can be added at runtime:

```cpp
void setup() {
    // Initial strips
    FastLED.addLeds<WS2812, 2, GRB>(leds1, 100);
    FastLED.addLeds<WS2812, 3, GRB>(leds2, 100);
}

void addMoreStrips() {
    // Add more strips later (regrouped on next show())
    FastLED.addLeds<WS2812, 4, GRB>(leds3, 100);
    FastLED.addLeds<WS2812, 5, GRB>(leds4, 100);
    // Next FastLED.show() will detect 4-pin group
}
```

**Note:** Pin grouping is re-evaluated when the strip configuration changes.

### RGBW Support

The RP2040/RP2350 automatic parallel driver fully supports RGBW (4-channel) LED strips like SK6812.

#### Basic RGBW Usage

```cpp
#define FASTLED_RP2040_CLOCKLESS_PIO_AUTO 1
#include <FastLED.h>

#define NUM_LEDS 100
CRGB leds[NUM_LEDS];

void setup() {
    // Add RGBW strip (SK6812 or similar)
    FastLED.addLeds<WS2812, 2, GRB>(leds, NUM_LEDS).setRgbw(RgbwDefault());
}

void loop() {
    // Set colors normally - white channel calculated automatically
    fill_solid(leds, NUM_LEDS, CRGB::White);
    FastLED.show();
}
```

#### Parallel RGBW Strips

Multiple RGBW strips work with automatic parallel grouping:

```cpp
CRGB leds1[100], leds2[100], leds3[100], leds4[100];

void setup() {
    // All 4 strips will output in parallel (GPIO 2-5)
    FastLED.addLeds<WS2812, 2, GRB>(leds1, 100).setRgbw(RgbwDefault());
    FastLED.addLeds<WS2812, 3, GRB>(leds2, 100).setRgbw(RgbwDefault());
    FastLED.addLeds<WS2812, 4, GRB>(leds3, 100).setRgbw(RgbwDefault());
    FastLED.addLeds<WS2812, 5, GRB>(leds4, 100).setRgbw(RgbwDefault());
}
```

#### Mixed RGB and RGBW Strips

You can use RGB and RGBW strips in the same sketch, but they are sent as separate jobs because their byte counts differ (3 vs 4 bytes per LED).

#### RGBW Performance

RGBW sends about 33% more data than RGB. At about 1.25 µs per bit, 100 LEDs take about 4 ms for RGBW and 3 ms for RGB.

## Technical Details

### Data Flow

1. **User calls FastLED.show()**
2. Each `addLeds<>()` controller is a `fl::SlimBridgeController` that enqueues a channel onto `ChannelEngineRpPio`
3. The engine batches adjacently added strips on consecutive pins with matching length and timing
4. Output starts via PIO + DMA, and independent batches run concurrently

### Architecture Diagram

```
┌──────────────────────────────────────────────────────────────────┐
│ User Code: FastLED.addLeds<WS2812, PIN, GRB>()                  │
└──────────────────┬───────────────────────────────────────────────┘
                   │
                   ▼
┌──────────────────────────────────────────────────────────────────┐
│ fl::SlimBridgeController (one per addLeds() call)               │
└──────────────────┬───────────────────────────────────────────────┘
                   │
                   ▼
┌──────────────────────────────────────────────────────────────────┐
│ ChannelEngineRpPio (shared with Channel API)                    │
│ - Batches consecutive pins w/ matching length + timing          │
│ - One multi-lane SM + DMA per batch; batches run concurrently   │
└─────────────────────────────────────────────────────────────────┘
```

## Examples

See `examples/SpecialDrivers/RP/Parallel_IO/Parallel_IO.ino` for a complete working example.

## License

This driver is part of FastLED and is licensed under the MIT License.

## Contributing

Found a bug? Have a suggestion? Please open an issue or pull request on GitHub:
https://github.com/FastLED/FastLED

## Version History

- **v1.0.0** (2025-01): Initial release
  - Automatic consecutive pin detection
  - 2/4/8-lane parallel output
  - Integration with standard FastLED API
  - RectangularDrawBuffer for multi-strip management
- **#4635**: Auto path moved onto the slim bridge / `ChannelEngineRpPio`; `RP2040ParallelGroup`, `RectangularDrawBuffer` and `parallel_transpose.h` removed
