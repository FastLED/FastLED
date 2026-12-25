# ESP32 SPI Driver for FastLED

This directory contains the ESP32-specific implementation of FastLED's SPI channel driver for LED control.

## Quick Reference

**Main Documentation**: See `src/platforms/README_SPI_ADVANCED.md` for comprehensive SPI system architecture.

## ESP32 Platform SPI Peripheral Availability

| Platform | SPI0 | SPI1 | SPI2 | SPI3 | Available for LEDs | FastLED Status |
|----------|------|------|------|------|-------------------|----------------|
| **ESP32 (classic)** | Flash cache | Flash | ✅ General | ✅ General | **2 hosts** (SPI2+SPI3) | ✅ **Enabled** |
| **ESP32-S2** | Flash cache | Flash | ✅ General | ✅ General | **2 hosts** (SPI2+SPI3) | ✅ **Enabled** |
| **ESP32-S3** | Flash cache | Flash | ✅ General | ✅ General | **2 hosts** (SPI2+SPI3) | ✅ **Enabled** |
| **ESP32-C3** | Flash cache | Flash | ✅ General | ❌ N/A | **1 host** (SPI2) | ✅ **Enabled** (limited) |
| **ESP32-C6** | Flash cache | Flash | ✅ General | ❌ N/A | **1 host** (SPI2) | ✅ **Enabled** (lowest priority, limited length) |
| **ESP32-H2** | Flash cache | Flash | ✅ General | ❌ N/A | **1 host** (SPI2) | ❌ **Disabled** (RMT5 used) |
| **ESP32-P4** | Flash cache | Flash | ✅ General | ✅ General | **2 hosts** (SPI2+SPI3) | ✅ **Enabled** + Octal |

### Key Facts

1. **SPI0/SPI1 are ALWAYS reserved** for flash/PSRAM operations on all ESP32 variants
2. **SPI2/SPI3** are general-purpose SPI hosts available for peripherals like LEDs
3. **ESP-IDF explicitly prohibits** using SPI0/SPI1 via `spi_bus_initialize()` API

### ESP32-H2 - Why No SPI Engine?

**Answer**: The chip **does have SPI2 available**, but FastLED intentionally doesn't use it:

**Reasons:**
- **Limited scalability**: Only 1 SPI host (vs 2-3 on other ESP32 chips)
- **Better alternative**: RMT5 provides superior performance with nanosecond-precise timing
- **Preserves resources**: Leaves SPI2 available for other user peripherals
- **Simplified architecture**: RMT5-only chips use a single, optimized code path

### ESP32-C6: one DMA transfer per strip

`ChannelEngineSpi` (clockless strips such as WS2812 over SPI) sends at most one
16 KB DMA transfer per strip on the C6. That is 2048 LED data bytes: 682 RGB,
512 RGBW or 409 RGBWW LEDs. A longer strip goes to RMT if that driver is enabled.
Otherwise the strip is not shown and a warning names the limit. PARLIO is not
used for this yet, because it may leave gaps in long strips too (#5803).

**Reason (#2304):** the C6 cannot queue SPI transfers ahead, so the next one
starts only after FastLED has seen the last one end and encoded more data. In
that gap the data line stays LOW, and a WS2812B-V5 resets after 280 us. Measured
on a C6 with 1000 WS2812B-V5 LEDs, 50 frames per case:

| Case | Gap at LED 682, min / median / max |
|---|---|
| Wi-Fi off | 1321 / 1503 / 1523 us (598 us minimum in an earlier run) |
| SoftAP on | 616 / 2122 / at least 3000 us |
| Sketch busy for 30 ms after `show()` | at least 3000 us in all 41 usable frames |

3000 us is the longest gap the test can measure.

With 600 LEDs there was no gap.

### ESP32-S3 and C3: strips over one DMA transfer prefer RMT

These chips queue two transfers ahead, but the line still pauses at each 16 KB
boundary. Measured on an S3, 50 frames per case, longest LOW in us:

| Case | min / median / max |
|---|---|
| 1000 LEDs, Wi-Fi off | 87 / 92 / 102 |
| 1000 LEDs, Wi-Fi scanning | 92 / 146 / 434 |
| 1500 LEDs, sketch busy for 50 ms, second boundary | at least 3000 in all frames |

With Wi-Fi off, two other builds of the same code gave 37 to 48 and 118 to
136 us. An original WS2812 resets after 50 us, a WS2812B-V5 after 280 us. So a longer
strip goes to RMT if the sketch enabled it (`FastLED.enable<fl::Bus::RMT>()`).
If not, SPI still sends it and a warning (log level 2) names the limit. The C3
was not measured; it queues transfers the same way.

Other chips are not limited and have not been measured.
Clocked strips such as APA102 use a different driver and have no reset gap.

## File Overview

| File | Purpose |
|------|---------|
| `channel_engine_spi.cpp` | Main SPI channel driver implementation (900+ lines) |
| `channel_engine_spi.h` | Generic SPI channel interface (480 lines) |
| `spi_hw_1_esp32.cpp` | Single-lane SPI hardware driver |
| `spi_esp32_init.cpp` | ESP32 SPI initialization and configuration |
| `spi_platform_esp32.cpp` | Platform-specific SPI utilities |
| `spi_device_proxy.h` | Template proxy for routing SPI calls |
| `idf5_clockless_spi_esp32.h` | ESP-IDF 5.x SPI configuration |

## Architecture

### Native clocked SPI streaming (#3179)

The explicit native-host path for APA102/SK9822 runs through
`SpiChannelEngineAdapter` and `SPISingleESP32`. It is separate from
`ChannelEngineSpi`, which generates clockless WS2812 waveforms over SPI.

```cpp
FastLED.addLeds<APA102, 1, 3, RGB, DATA_RATE_MHZ(6)>(
    leds, numLeds, fl::Esp32SpiBus::HOST2);
FastLED.show();
FastLED.wait();
```

Native clocked transfers choose their memory strategy automatically. Frames
of at most 512 bytes use the existing whole-frame copy and one asynchronous
transaction, avoiding stream descriptors and ownership allocation for small
strips. Larger frames use a fixed 512-byte internal DMA staging buffer.
The SDK queues the large frame's transaction descriptors in task context; each
completion ISR refills that same storage before the next DMA starts. The
adapter retains the encoded channel until all SDK results have been drained,
then advances to the next channel without blocking `show()` for the wire time.

Only staging storage has a constant bound. The encoded source remains live,
and descriptors and SDK queue storage scale with `ceil(frameBytes / 512)`;
the existing 64-KiB encoded-frame limit still applies. SDK queue capacity keeps
its high-water allocation for reuse. Include those allocations when comparing
total SRAM, rather than equating the staging reduction with total heap savings.

Refill uses a non-IRAM SPI interrupt, which the SDK masks while flash/PSRAM
cache is unavailable. An externally initialized bus has unknown interrupt
flags and retains the block path. Targets with cached internal DMA memory
also retain the block path until cache synchronization is supported. Other
platform backends and the direct `acquireDMABuffer()`/`transmit()` interface
keep their existing behavior.

The full-frame hardware probe uses the canonical AutoResearch sketch:

```bash
bash autoresearch esp32s3 --spi-streaming --upload-port <port> --timeout 120s
```

Add `--spi-direct` to capture `ESP32SPIOutput` instead. That class is used only
when the channel API is off (`FASTLED_SPI_USES_CHANNEL_API=0`) or a controller
class is used directly, so the plain command does not reach it.

It compares 1000-pixel APA102 and SK9822 frames against a separate SPI3
receiver, including start/end framing and changing data across chunk boundaries.
SPI2 drives GPIO 1/3; SPI3 samples those pads through the input matrix, with
GPIO 4 controlling the receiver's chip select. This probe needs no external
SPI loopback jumpers. It reports source/ELF hashes, frame times, heap stability,
and scoped heap watermarks; the receiver's allocation is outside the measured
transfer windows.

```
User API (explicit native-host FastLED.addLeds<APA102, DATA, CLK>)
  ↓
SpiChannelEngineAdapter
  ↓
SPISingleESP32 (SPI2/SPI3)
  ↓
ESP32 SPI Peripheral (hardware DMA)
```

## Supported LED Chipsets

SPI-based LED chipsets that work with this driver:

- **APA102** (4-wire: Clock + Data)
- **SK9822** (APA102 compatible)
- **LPD8806** (3-wire SPI)
- **WS2801** (3-wire SPI)
- **P9813** (4-wire SPI)

## Multi-Lane Support

### Single-Lane SPI (Standard)
- Uses MOSI (data) + CLK (clock)
- 1 LED strip per SPI host
- Platforms: All ESP32 variants

### Dual-Lane SPI (2 parallel strips)
- Uses MOSI + MISO (2 data lines) + CLK
- 2 LED strips transmit simultaneously
- Platforms: All ESP32 variants with SPI driver enabled

### Quad-Lane SPI (4 parallel strips)
- Uses MOSI + MISO + WP + HD (4 data lines) + CLK
- 4 LED strips transmit simultaneously
- Platforms: ESP32, ESP32-S2, ESP32-S3 only
- **NOT supported**: ESP32-C3, ESP32-C6, ESP32-H2 (hardware limitation)

## SPI Host Acquisition Priority

**Code**: `channel_engine_spi.cpp:525-538`

```cpp
spi_host_device_t hosts[] = {
#ifdef SPI2_HOST
    SPI2_HOST,  // Priority 1: HSPI/SPI2
#endif
#ifdef SPI3_HOST
    SPI3_HOST,  // Priority 2: VSPI/SPI3
#endif
#ifdef SPI1_HOST
    SPI1_HOST,  // Priority 3: Flash SPI (avoid, last resort)
#endif
};
```

**Note**: SPI1 is included with lowest priority but is typically reserved for flash. In practice, ESP32 variants use SPI2 and SPI3 for LED control.

## Configuration

### Clock Speed

Dynamically calculated from chipset T1/T2/T3 timing via `calculateSpiTiming()`.
For WS2812: ~6.67 MHz (8 SPI bits per 1250ns LED bit period).

### Wave8 Encoding

- **Bit expansion**: 8x (each LED bit → 8 SPI bits = 1 SPI byte)
- **Encoding**: Wave8 LUT built from chipset timing at channel creation
- **Bit patterns** (MSB first, for WS2812):
  - LED bit `0` → `11000000` (2 HIGH bits = short pulse ~300ns)
  - LED bit `1` → `11111000` (5 HIGH bits = long pulse ~750ns)
- **Timing**: SPI clock = `1e9 / quantum_ns` where quantum = GCD of T1, T2, T3
- **Implementation**: See `wave8_encoder_spi.h` (LUT builder) and `encodeChunk()` in `channel_engine_spi.cpp.hpp`

## Performance

**ESP32 @ 240 MHz, 40 MHz SPI clock, 100 LEDs**

| Configuration | Time | CPU Usage | Speedup |
|---------------|------|-----------|---------|
| Software bit-bang | 2.0 ms | 100% | 1x baseline |
| Single-lane SPI | 2.0 ms | 0% | ~1x (DMA) |
| Dual-lane SPI (2 strips) | 1.0 ms | 0% | 2x |
| Quad-lane SPI (4 strips) | 0.5 ms | 0% | 4x |

**Key Advantage**: DMA-driven transmission = **0% CPU usage** during LED updates

## Debugging

Enable debug output:

```cpp
#define FASTLED_DEBUG 1
#include <FastLED.h>
```

Debug messages include:
- SPI host acquisition
- Bus initialization
- DMA buffer allocation
- Transmission timing

## Known Limitations

1. **ESP32-H2**: SPI driver disabled. **ESP32-C6**: one DMA transfer per strip (see both explanations above)
2. **PARLIO on ESP32-C6**: Clock gating bug in ESP-IDF ≤ v5.4.1 (may be fixed in future releases)
3. **SPI1 usage**: Generally avoided due to flash conflict
4. **Quad-SPI on RISC-V**: ESP32-C3/C6/H2 support dual-lane max (hardware limitation)

## Related Documentation

- **Main SPI Documentation**: `src/platforms/README_SPI_ADVANCED.md` (comprehensive guide)
- **Channel Bus Manager**: `src/platforms/esp/32/drivers/channel_bus_manager_esp32.cpp`
- **Platform Detection**: `src/platforms/esp/is_esp.h`
- **Feature Flags**: `src/platforms/esp/32/feature_flags/enabled.h`

## References

- [ESP-IDF SPI Master Driver Documentation](https://docs.espressif.com/projects/esp-idf/en/stable/esp32/api-reference/peripherals/spi_master.html)
- [ESP32 Technical Reference Manual](https://www.espressif.com/sites/default/files/documentation/esp32_technical_reference_manual_en.pdf)
- [ESP32-C6 Technical Reference Manual](https://cdn.sparkfun.com/assets/2/0/b/d/8/ESP32-C6_Technical_Reference_Manual.pdf)
