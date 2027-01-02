# RMT RX Driver - Receive Mode for ESP32 RMT Peripheral

## Overview

This driver provides RMT (Remote Control) receive functionality for ESP32 platforms. It enables capturing and decoding timing signals from external sources, particularly useful for validating LED strip output by reading back transmitted signals.

**Primary Use Case**: Hardware-in-the-loop validation of SPI/RMT TX LED output

## IDF 4 vs IDF 5 split

The directory is split to match the TX-side `drivers/rmt/rmt_4` vs `drivers/rmt/rmt_5` pattern (issue #3465):

- `rmt_rx_5/rmt_rx_channel_5.cpp.hpp` — IDF 5.x and newer (all chips with RMT). Uses `driver/rmt_rx.h`, encoder callbacks, optional DMA, and the RmtMemoryManager for TX/RX coordination.
- `rmt_rx_4/rmt_rx_channel_4.cpp.hpp` — IDF 4.x (`FASTLED_RMT5=0`). Uses the legacy `driver/rmt.h` plus the IDF-managed FreeRTOS ring buffer (`rmt_get_ringbuf_handle` + `xRingbufferReceive`). No DMA, no custom ISR.

The two impls are mutually exclusive at compile time via the same `FASTLED_RMT5` gate the TX drivers use, so exactly one definition of `RmtRxChannel::create(int)` links per build.

## Architecture

```
GPIO Pin → RMT RX Peripheral → Symbol Buffer → Decoder → Byte Array
```

The driver provides:

1. **RmtRxChannel** - RX channel with integrated decoder
   - Hardware configuration and lifecycle management
   - Non-blocking receive operations with `wait()`
   - ISR-based completion notification
   - Built-in symbol-to-byte decoding via `decode()` method
   - Timing threshold detection for protocol-specific decoding (WS2812B, etc.)

## Quick Start

### Basic Usage

```cpp
#include <FastLED.h>
#include "platforms/esp/32/drivers/rmt_rx/rmt_rx_channel.h"

void captureOnce() {
    auto rx = fl::RmtRxChannel::create(18);  // GPIO 18

    fl::RxConfig config;
    config.hz = 40000000;        // 40 MHz (also the default)
    config.buffer_size = 1024;   // symbols
    if (!rx->begin(config)) {
        FL_WARN("RX channel init failed");
        return;
    }

    // ... transmit ...

    if (rx->wait(50) == fl::RxWaitResult::SUCCESS) {
        const fl::ChipsetTiming4Phase timing = fl::make4PhaseTiming(
            fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>(), 150);

        fl::u8 bytes[30];
        auto result = rx->decode(timing, bytes);
        if (result.ok()) {
            FL_DBG("Decoded " << result.value() << " bytes");
        }
    }
}
```

The same receiver is available without the ESP32 header as
`fl::RxDevice::create<fl::RxDeviceType::RMT>(pin)` (`fl/channels/rx.h`).

### Loopback on one pin

Set `config.io_loop_back = true` and create the receiver on the TX pin. Call
`begin()` before `FastLED.show()`, then `wait()` and `decode()` as above.

## Hardware Requirements

### Wiring for Loopback Testing

```
ESP32 DevKit
┌─────────────┐
│ GPIO 5 (TX) ├──┬── Jumper Wire ──┐
│             │  │                  │
│ GPIO18 (RX) ├──┘                  │
│             │                     │
│ GND         ├──── LED Strip GND   │
└─────────────┘                     │
                                    │
LED Strip (WS2812B)                 │
┌─────────────┐                     │
│ DIN         ├─────────────────────┘
│ GND         ├──── ESP32 GND
│ +5V         ├──── External Power
└─────────────┘
```

**Minimal Setup** (TX→RX only):
- Jumper wire from GPIO 5 → GPIO 18
- No LED strip needed for basic testing

**Full Setup** (with LED strip):
- TX pin → LED strip DIN
- Loopback wire from TX pin → RX pin
- LED strip GND → ESP32 GND
- LED strip +5V → External power supply

### GPIO Pin Selection

**Constraints**:
- RX pin must support input mode
- Avoid strapping pins (GPIO 0, 2, 12, 15 on ESP32)
- Avoid flash pins (GPIO 6-11 on ESP32, varies by model)

**Recommended Pins**:
- ESP32: GPIO 16-19, 21-23, 25-27, 32-33
- ESP32-S3: GPIO 1-21, 35-48 (avoid USB pins 19-20)
- ESP32-C3: GPIO 2-10, 18-21

## API Reference

### RmtRxChannel Class

`fl::RmtRxChannel` implements `fl::RxDevice`.

- **`static fl::shared_ptr<RmtRxChannel> create(int pin)`**
- **`bool begin(const RxConfig& config)`** - Configure the channel and start receiving
- **`bool finished() const`** - Whether the capture is complete
- **`RxWaitResult wait(u32 timeout_ms)`** - `SUCCESS`, `TIMEOUT` or `BUFFER_OVERFLOW`
- **`u32 getResolutionHz() const`**
- **`fl::result<u32, DecodeError> decode(const ChipsetTiming4Phase& timing, fl::span<u8> out)`** - Returns the number of bytes decoded
- **`size_t getRawEdgeTimes(fl::span<EdgeTime> out, size_t offset = 0)`**

### RxConfig Fields

`buffer_size`, `hz` (default 40 MHz), `signal_range_min_ns` (default 100),
`signal_range_max_ns` (default 100000), `skip_signals`, `start_low`,
`io_loop_back`, `use_dma`, `stream_timing`.

### RMT Symbol Format

```cpp
typedef struct {
    uint32_t duration0 : 15;  // Duration of level0 (in ticks)
    uint32_t level0    : 1;   // Level of first half (0 or 1)
    uint32_t duration1 : 15;  // Duration of level1 (in ticks)
    uint32_t level1    : 1;   // Level of second half (0 or 1)
} rmt_symbol_word_t;
```

**Example** (WS2812B bit 0 at 40MHz):
```
Bit 0: T0H=400ns, T0L=850ns
Symbol: {duration0=16, level0=1, duration1=34, level1=0}
         16 ticks × 25ns = 400ns high
         34 ticks × 25ns = 850ns low
```

## Buffer Sizing

### Calculating Buffer Size

For LED protocols transmitting 24 bits (3 bytes) per pixel:

```
Symbols per LED = 24 bits × 1 symbol/bit = 24 symbols
Symbols for N LEDs = N × 24 symbols
Add 20% margin for reset pulses and overhead

Example (10 LEDs):
  Minimum: 10 × 24 = 240 symbols
  Recommended: 240 × 1.2 = 288 symbols
  Rounded up: 300 symbols
```

### Memory Usage

```cpp
sizeof(rmt_symbol_word_t) = 4 bytes

Buffer memory = buffer_size × 4 bytes

Examples:
  256 symbols = 1 KB
  512 symbols = 2 KB
  1024 symbols = 4 KB
```

## Timing Configuration

### Resolution Selection

**40MHz (default)** - 25ns per tick
- Matches TX encoder default
- Sufficient for WS2812B (400ns/800ns transitions)
- Maximum duration per half-symbol: 32767 ticks × 25ns = 819.175μs

**10MHz** - 100ns per tick
- Lower precision, longer maximum duration
- Maximum duration: 32767 ticks × 100ns = 3.2767ms
- Useful for slow protocols (e.g., IR remote control)

**80MHz** - 12.5ns per tick
- Higher precision for tight timing tolerances
- Maximum duration: 32767 ticks × 12.5ns = 409.588μs
- May not support long reset pulses

### Signal Range Parameters

```cpp
fl::RxConfig config;
config.signal_range_min_ns = 100;       // glitch filter
config.signal_range_max_ns = 100000;    // idle threshold
```

- **signal_range_min_ns**: Pulses shorter than this are ignored (noise filtering)
- **signal_range_max_ns**: Pulses longer than this terminate reception

## Platform Support

RMT RX exists on chips with RMT (not ESP32-C2). DMA capture (`config.use_dma`)
is used only where the chip has RMT DMA (`SOC_RMT_SUPPORT_DMA`, for example
ESP32-S3), with ESP-IDF 5 or newer and `FL_RMT5_USE_DMA` not set to 0.
Otherwise the driver captures without DMA.

## Error Handling

### Common Errors and Solutions

**Error: "Failed to create RX channel"**
- **Cause**: Invalid GPIO pin or RMT peripheral unavailable
- **Solution**: Check pin selection and verify RMT not already in use

**Error: Receive never completes (`wait()` returns `TIMEOUT`)**
- **Cause**: No signal on RX pin, or signal outside range
- **Solution**: Verify wiring, check TX is transmitting, adjust signal_range_*

**Error: Buffer overflow (symbols truncated)**
- **Cause**: Buffer too small for transmission
- **Solution**: Increase buffer size (see Buffer Sizing section)

## Debug Logging

Add the build flags `-DFL_LOG_LEVEL=2` and `-DFASTLED_RX_LOG_ENABLED=1` to see the driver's debug messages. Both are off by default: the log level compiles out `FL_DBG`, and the RX driver has its own switch.

## Implementation Notes

### ISR Safety

The receive callback runs in ISR context:
- Uses `IRAM_ATTR` to ensure code is in IRAM
- Updates only volatile flags (no complex operations)
- No heap allocation or blocking calls

### Thread Safety

The `RmtRxChannel` class is **not thread-safe**:
- Do not call methods from multiple threads
- Do not call methods from ISR context (except the internal callback)
- Use external synchronization if needed

### Resource Cleanup

The destructor releases the RMT channel when the last `fl::shared_ptr` goes away.

## Related Documentation

- `examples/AutoResearch/AutoResearch.ino` - Loopback validation sketch
- `src/platforms/esp/32/drivers/rmt/rmt_5/README.md` - RMT TX documentation
- ESP-IDF RMT documentation: https://docs.espressif.com/projects/esp-idf/en/latest/api-reference/peripherals/rmt.html

## License

FastLED library - MIT License
