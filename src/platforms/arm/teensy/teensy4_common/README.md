# FastLED Platform: Teensy 4.x (i.MX RT1062)

Teensy 4.0/4.1 (IMXRT1062) support.

## Files
- `fastled_arm_mxrt1062.h`: Aggregator; includes pin/SPI/clockless and helpers.
- `fastpin_arm_mxrt1062.h`: Pin helpers.
- `fastspi_arm_mxrt1062.h`: SPI backend.
- `clockless_arm_mxrt1062.h`: backward-compatible `ClocklessController_BitBang` alias onto the ObjectFLED slim bridge.
- `block_clockless_arm_mxrt1062.h`: multi-lane slim bridge over `ChannelEngineObjectFLED`; lane pin order lives in `block_lane_pins.h`.
- `block_lane_pins.h`: lane-to-pin order for the block clockless controller.
- `octows2811_controller.h`: OctoWS2811 integration (`USE_OCTOWS2811`), intentionally unbridged: the PJRC library owns its own DMA and framebuffers.
- `clockless.h`: legacy `addLeds<>()` clockless controller, a `fl::SlimBridgeController` over `ChannelEngineObjectFLED`.
- `clockless_objectfled.h`: rectangular-frame sizing helpers used by `ChannelEngineObjectFLED`.
- `led_sysdefs_arm_mxrt1062.h`: System defines for RT1062.
- `spi_hw_4_mxrt1062.cpp.hpp`: Quad-SPI (4-lane) LPSPI driver.
- `spi_hw_2_mxrt1062.cpp.hpp`: Dual-SPI (2-lane) LPSPI driver.

## Legacy `addLeds<>()` routing

All legacy Teensy 4 `addLeds<>()` clockless paths (single-lane, BitBang alias and
block/multi-lane) now go through `ChannelManager` via the ObjectFLED slim bridge
(#4588). The one exception is `COctoWS2811Controller`, which stays a direct wrapper
around the third-party OctoWS2811 library. Hardware validation is tracked in #4623.

## Multi-Strip LED Control

The ObjectFLED driver provides high-performance multi-strip LED control using DMA-driven bit transposition on Teensy 4.0/4.1.

### Features
- **Up to 42 parallel strips** (Teensy 4.1) or 16 strips (Teensy 4.0)
- **Automatic chipset timing** - WS2812, SK6812, WS2811, WS2813, WS2815 support
- **DMA-driven** - Minimal CPU overhead during transmission

### Usage
Use the Channel API for new projects. See `fl/channels/channel.h` for documentation.

### Performance
- 100 LEDs: ~3ms transmission time
- 200 LEDs: ~6ms transmission time
- Achieves 60fps easily with 500+ LEDs per instance

## LPSPI Multi-Lane SPI Support

Teensy 4.x features the **LPSPI (Low Power Serial Peripheral Interface)** peripheral, which natively supports multi-lane (dual/quad) SPI operation for parallel LED strip control.

### Current Implementation Status

FastLED has dual-lane and quad-lane LPSPI drivers for Teensy 4.x. Neither multi-lane mode is validated on hardware:

- **Dual-SPI (2 lanes)**: implemented, including `CFGR1.OUTCFG` setup; hardware testing required
- **Quad-SPI (4 lanes)**: pin configuration incomplete (see below)

The drivers (`spi_hw_2_mxrt1062.cpp.hpp` and `spi_hw_4_mxrt1062.cpp.hpp`) set `TCR.WIDTH` for 1, 2 or 4 bit transfers.

`FastLED.addLeds<APA102, ...>()` does not use these drivers: on Teensy 4.x clocked chipsets go through the Channel API (`FASTLED_SPI_USES_CHANNEL_API`). Reach the multi-lane LPSPI hardware through `fl::Spi`, shown below.

#### Hardware Limitation: Quad-Mode Pin Availability

Standard Teensy 4.0/4.1 boards **do not expose** the PCS2 and PCS3 pins required for quad-mode (4-lane) operation:

| Signal | Standard Name | Quad-Mode Usage | Teensy 4.0/4.1 Availability |
|--------|---------------|-----------------|----------------------------|
| SCK | Serial Clock | Clock (always) | ✅ Exposed (pin 13) |
| SDO | Serial Data Out | D0 (data lane 0) | ✅ Exposed (pin 11) |
| SDI | Serial Data In | D1 (data lane 1) | ✅ Exposed (pin 12) |
| PCS2 | Chip Select 2 | D2 (data lane 2) | ❌ Not exposed |
| PCS3 | Chip Select 3 | D3 (data lane 3) | ❌ Not exposed |

**Quad-mode requires** one of the following:
- Custom PCB designs that break out PCS2/PCS3 pins
- Breakout adapters exposing the full iMXRT1062 pin set
- Advanced soldering directly to processor pads

### LPSPI Bus Mapping

The iMXRT1062 has four LPSPI peripherals, of which Teensy exposes three:

| Teensy SPI Bus | Hardware Peripheral | Memory Address | Default Pins (Teensy 4.0/4.1) |
|---------------|---------------------|----------------|-------------------------------|
| `SPI` (bus 0) | **LPSPI4** | 0x403A0000 | SCK=13, MOSI=11, MISO=12 |
| `SPI1` (bus 1) | **LPSPI3** | 0x403B0000 | SCK=27, MOSI=26, MISO=1 |
| `SPI2` (bus 2) | **LPSPI1** | 0x40394000 | SCK=45, MOSI=43, MISO=42 |

Each LPSPI peripheral supports:
- **Single-lane (1-bit)**: Standard SPI mode
- **Dual-lane (2-bit)**: 2× throughput using D0 and D1
- **Quad-lane (4-bit)**: 4× throughput using D0, D1, D2, and D3

### Dual-SPI Usage (⚠️ TESTING REQUIRED)

Not validated on hardware. `fl::Spi` with two data pins uses `SpiHw2`. The pins are fixed per bus; for bus 0 (`SPI`) they are clock 13, D0 11 and D1 12. `write()` sends raw bytes, so the buffers must already contain the chipset framing (start and end frames).

```cpp
#include <FastLED.h>
#include "fl/channels/spi.h"

const int DATA_PINS[] = {11, 12};  // D0 (MOSI), D1 (MISO)

const int NUM_LEDS = 100;
const int END_BYTES = (NUM_LEDS / 32 + 1) * 4;
const int FRAME_BYTES = 4 + NUM_LEDS * 4 + END_BYTES;  // 420
fl::u8 lane0[FRAME_BYTES];
fl::u8 lane1[FRAME_BYTES];         // all lanes must be the same size

// Write one complete APA102 frame: start frame, LEDs, end frame.
void buildFrame(fl::u8* out, CRGB color) {
    for (int i = 0; i < 4; i++) *out++ = 0x00;
    for (int i = 0; i < NUM_LEDS; i++) {
        *out++ = 0xE0 | 31;        // full 5-bit brightness
        *out++ = color.b;
        *out++ = color.g;
        *out++ = color.r;
    }
    for (int i = 0; i < END_BYTES; i++) *out++ = 0xFF;
}

void setup() {
    buildFrame(lane0, CRGB(32, 0, 0));
    buildFrame(lane1, CRGB(0, 0, 32));
}

void loop() {
    static fl::Spi spi(13, DATA_PINS);
    if (!spi.ok()) {
        return;
    }
    spi.write(fl::span<const fl::u8>(lane0), fl::span<const fl::u8>(lane1));
    spi.wait();
}
```

### Quad-SPI Implementation Requirements

To enable full quad-mode support, the following steps are required:

1. **Pin Mapping Research** - Identify which processor pins provide PCS2/PCS3 functions
2. **IOMUXC Configuration** - Implement direct register manipulation to configure D2/D3 pins:
   - `IOMUXC_SW_MUX_CTL` registers (alternate function selection)
   - `IOMUXC_SW_PAD_CTL` registers (electrical properties)
   - `SELECT_INPUT` registers (signal routing)
3. **Integration** - Add pin configuration calls to `spi_hw_4_mxrt1062.cpp.hpp`
4. **Custom Hardware** - Design PCB or breakout to expose PCS2/PCS3 pins
5. **Testing** - Validate with logic analyzer and real LED strips

**Status**: Hardware constraints make this a **low priority** feature (requires custom PCBs, not accessible to most users).

### Technical References

- **Advanced SPI System**: See `src/platforms/README_SPI_ADVANCED.md` for multi-lane SPI architecture
- **NXP Reference Manual**: [i.MX RT1060 Reference Manual (Chapter 29: LPSPI)](https://www.pjrc.com/teensy/IMXRT1060RM_rev2.pdf)
- **Teensy Core Library**: Arduino/hardware/teensy/avr/cores/teensy4/ (SPI.cpp, imxrt.h)

See the capability matrix in [`src/platforms/readme.md`](../../../readme.md) for multi-lane SPI on other platforms.

## Notes
- Very high CPU frequency; clockless output is generated by the ObjectFLED DMA engine (FlexIO/DMA timing), so bit timing does not depend on CPU cycle counting or interrupt latency.
- OctoWS2811 and SmartMatrix can offload large parallel outputs; ensure pin mappings and DMA settings match board wiring.
- For multi-strip LED projects on Teensy 4.x, see the Channel API documentation.
