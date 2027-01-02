# PARLIO driver for ESP32-C6, H2, C5 and P4

PARLIO (Parallel IO) sends up to 16 strips at once from DMA memory. It is the
default driver on these chips, both for clockless strips (WS2812, SK6812) and
for clocked ones (APA102, SK9822, WS2801).

| Chip | Data lines | Checked on hardware |
|---|---:|---|
| ESP32-C6 | 16 | yes, with `bash autoresearch esp32c6 --parlio --wire-check` |
| ESP32-P4 | 16 | clockless strips, with `bash autoresearch esp32p4 --parlio --wire-check` |
| ESP32-H2, ESP32-C5 | 8 | no |

Other ESP32 chips have no PARLIO unit that FastLED can use.

## Usage

Nothing to configure:

```cpp
#include <FastLED.h>

CRGB leds[4][256];

void setup() {
    FastLED.addLeds<WS2812, 1, GRB>(leds[0], 256);
    FastLED.addLeds<WS2812, 2, GRB>(leds[1], 256);
    FastLED.addLeds<WS2812, 3, GRB>(leds[2], 256);
    FastLED.addLeds<WS2812, 4, GRB>(leds[3], 256);
}
```

Strips with the same timing go out together. Strips with another timing, and
each clocked strip, take turns on the one PARLIO unit.

### Using another driver

| Wanted | How |
|---|---|
| One strip on RMT | `FastLED.addLeds<WS2812, PIN, GRB, fl::Bus::RMT>(leds, n)` |
| All clockless `addLeds` strips on RMT | build flag `-DFL_ESP32_LEGACY_CLOCKLESS_USE_RMT=1` |
| APA102 on native SPI | pass `fl::Esp32SpiBus::HOST2` to `addLeds` |

A driver that no strip names is not linked. `bash compile esp32c6` fails if the
default Blink or Apa102 links RMT or SPI (`ci/util/linked_drivers.py`).

## Waveform

Clockless bits are drawn with 8 samples each. For WS2812B-V5 the sample clock is
8 MHz, 125 ns per sample. Some timings use 3 samples per bit instead.

Clocked strips use two lines, clock and data. Each bit takes two samples: clock
LOW, then HIGH, with the same data. The LEDs read the data on the rising edge,
half a clock period after it changed. A data byte takes 4 bytes of DMA memory.

## Buffer Management

A frame is encoded into DMA memory before it is sent. With the 8-sample
encoding that WS2812B-V5 uses, each data byte takes 8 bytes per bus line:

```
buffer_size = LEDs per strip x 3 (RGB) or 4 (RGBW) x 8 x bus width + padding
```

The bus is 1, 2, 4, 8 or 16 lines wide: the number of strips, rounded up.

One DMA transfer carries at most 65,534 bytes. A frame that fits is sent as one
transfer, without a pause inside it:

| Strips | RGB LEDs per strip in one transfer |
|---:|---:|
| 1 | 2,720 |
| 2 | 1,360 |
| 3-4 | 679 |
| 5-8 | 339 |
| 9-16 | 169 |

Strips that do not fit one transfer together are sent in groups, one after
another (not on an ESP32-P4). The same happens when no DMA block of the needed
size is free. The driver sorts the strips by length, picks the groups with the
shortest total time, reuses one buffer for all of them, and logs once how many
groups there are:

| Strips | Sent as | Time on the wire |
|---|---|---:|
| 9 x 200 | 1 + 8 | 2x |
| 4 x 1,000 | 2 + 2 | 2x |
| 7 x 100 and 1 x 1,000 | 7, then 1 | 1.1x |

Within a group, short strips are filled up with black LEDs. Put strips of the
same length on the bus to waste neither time nor memory.

Only one strip that is too long on its own is sent in pieces, from three smaller
buffers, with a warning logged once. On an ESP32-P4, or with
`FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL` set, up to 8 strips (16 on a P4) can also be
sent that way. The line stays LOW between two pieces. Measured on an ESP32-C6:
up to 42.9 us with a Wi-Fi client moving data (#5803). A strip whose
configured reset time is below 50 us, such as `TIMING_TM1812_RGBWW_800KHZ`
(24 us), must fit one transfer. Otherwise the driver reports an error before
sending any part of that group (#5860). A configured reset time of 0 means "not
specified" and is not checked. `addLeds<TM1812>` is not checked this
way, because it configures a longer reset time than the chip has. Keep such a
strip within one transfer, or it can latch during a pause.
If a piece is not ready in time, the frame ends with an error.

### Clocked strips

A clocked frame that fits one transfer uses one buffer. A longer one, or one for
which no block is free, goes out in pieces. APA102, SK9822 and their relatives
wait while the clock rests. WS2801 and WS2803 latch after about 500 us, so for
them, and for any other clocked chip, a late piece ends the frame with an error.

## Memory Usage

DMA memory for WS2812B-V5 RGB strips:

| Frame | DMA memory |
|---|---:|
| 1 x 300 LEDs | 7 KB |
| 1 x 1,000 LEDs | 24 KB |
| 1 x 2,720 LEDs | 65 KB |
| 8 x 300 LEDs | 58 KB |
| 1 strip in pieces | 23 KB |

The one-transfer buffer has to be one contiguous block. To cap it, set
`FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL`; longer frames are then sent in pieces.
If the block cannot be allocated, the strips are split into smaller groups first.
If the pieces do not fit in memory either, they are made smaller, down to 2 ms
each. If that does not help, the strip is not sent and the driver
logs an out-of-memory warning once.

## Build Flags

| Flag | Effect |
|---|---|
| `FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL` | caps the one-transfer buffer, see above |
| `FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES` | caps all buffers together, in internal RAM |
| `FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM` | the same cap on a board whose PSRAM can be used for DMA; the driver tries this one first |
| `FL_PARLIO_EAGER_QUEUE=0` | queue one piece at a time |

## Troubleshooting

Default builds leave the warnings out. Build with `-DFL_LOG_LEVEL=2` to see them.

- **Nothing lights up, and the log says "out of DMA memory":** use shorter or
  fewer strips, or set `FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL`.
- **A long strip flickers:** look for the warning that it is sent in pieces, and
  shorten it to the length in the table above.
- **The LEDs show wrong colors:** try another color order in `addLeds`.

## Testing

```
ParlioEngine (High-level logic)
      │
      └──► IParlioPeripheral (Virtual interface)
                  │
          ┌───────┴────────┐
          │                │
   ParlioPeripheralESP  ParlioPeripheralMock
   (Real hardware)      (Unit testing)
```

- Host: `tests/unit/platforms/esp/32/drivers/parlio/parlio_driver.cpp`, run with
  `bash test parlio_driver`. The mock records every transfer and can force
  failed allocations, failed transfers and late pieces.
- ESP32-C6: `bash autoresearch esp32c6 --parlio --wire-check` samples the pins
  and compares every bit in the sampled part of a frame. It fails if a frame of
  one transfer is LOW for more than 10 us.

## Credits

The original algorithm comes from TroyHacks' PARLIO driver for WLED
(https://github.com/troyhacks/WLED/blob/P4_experimental/wled00/parlio.cpp).
