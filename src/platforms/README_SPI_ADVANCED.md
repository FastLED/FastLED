# FastLED Advanced SPI System

Multi-lane (parallel) SPI for clocked LED strips: one shared clock line, one data line per strip.

## Table of Contents

1. [What `addLeds<>()` Does Today](#what-addleds-does-today)
2. [Layers](#layers)
3. [SPI Bus Manager](#spi-bus-manager)
4. [Multi-Lane SPI](#multi-lane-spi)
5. [Bit-Interleaving](#bit-interleaving)
6. [Padding for Different Strip Lengths](#padding-for-different-strip-lengths)
7. [Platform Support](#platform-support)
8. [Using SpiHw Directly](#using-spihw-directly)
9. [Testing](#testing)
10. [References](#references)

---

## What `addLeds<>()` Does Today

**Do not assume that several `addLeds<APA102, DATA, CLOCK>()` calls sharing a clock pin will be merged into Dual or Quad SPI.**

- On ESP32, Teensy 4.x and RP2040/RP2350, `FASTLED_SPI_USES_CHANNEL_API` defaults to `1`, so the public `addLeds<>()` SPI paths go through the Channel API (see `src/fl/channels/`), not the bus manager described below.
- The `SPIDeviceProxy` classes (`platforms/*/spi_device_proxy.h`) register with `SPIBusManager` for code that uses the legacy `SPIOutput` template on those proxy platforms.
- On ESP32 the bus manager cannot promote to multi-lane at all: only `SpiHw1` is registered there.

---

## Layers

```
Device proxy (SPIDeviceProxy)      buffers one strip's bytes
        |
SPIBusManager (singleton)          groups devices by clock pin
        |
SPITransposer                      interleaves the lanes
        |
SpiHw2 / SpiHw4 / SpiHw8 / SpiHw16 platform hardware, registered per platform
```

---

## SPI Bus Manager

**Location:** `src/platforms/shared/spi_manager.h` (`fl::getSPIBusManager()`).

Main calls: `registerDevice(clock_pin, data_pin, requested_speed_hz, controller)`, `unregisterDevice(handle)`, `initialize()`, `transmit(handle, data, length)`, `finalizeTransmission(handle)`, `waitComplete(handle)`, `isDeviceEnabled(handle)`, `reset()`.

- Up to `MAX_BUSES` (8) distinct clock pins.
- One device on a clock pin: single-lane passthrough.
- 2 to 16 devices on a clock pin: the manager tries to promote to Dual, Quad, Octal or 16-lane SPI, depending on what the platform registered.
- If promotion fails, the first device stays enabled and the others on that clock pin are disabled with a warning.
- `FASTLED_FORCE_SOFTWARE_SPI` makes the manager use software SPI.

---

## Multi-Lane SPI

All strips share a clock and have separate data lines. Each clock cycle moves one bit on every lane, so 4 lanes send 4 bytes in the time one lane sends 1.

```
CLK ──┬──> Strip 1 clock
      ├──> Strip 2 clock
      └──> ...
D0 ────> Strip 1 data
D1 ────> Strip 2 data
...
```

Which GPIOs may be used is platform-specific. RP2040/RP2350 need consecutive data pins; Teensy 4.x uses fixed LPSPI pins.

---

## Bit-Interleaving

**Location:** `SPITransposer` in `src/fl/math/transposition.h` (also included by `src/platforms/shared/spi_transposer.h`).

The transposer turns per-lane buffers into one buffer in the order the hardware shifts it out. The output size is the longest lane times the lane count.

**Quad, one input byte per lane** (`transpose_4lane_inline`): lanes `0xAB, 0x12, 0xEF, 0x78` produce `0xC5 0xAD 0x4D 0x57`. In each output byte the low nibble holds one bit from lanes 0..3 (lane 0 in bit 0), and the high nibble holds the next lower bit; the first byte carries source bits 7 and 6.

**Dual** (`transpose_2lane_inline`): lanes `0xAB, 0x12` produce `0x91 0x71`. The first byte carries source bits 7..4 as alternating lane 0 / lane 1 bits, starting with lane 0 bit 7 in bit 0; the second carries bits 3..0.

---

## Padding for Different Strip Lengths

`SPITransposer` accepts a `padding_frame` per lane (`SPITransposer::LaneData{payload, padding_frame}`). Shorter lanes are padded **at the beginning** with that repeating pattern, so all lanes end together.

Chipset controllers expose black frames through `getPaddingLEDFrame()` (APA102, SK9822 via APA102, LPD880x, WS2801, P9813).

The bus manager currently passes an empty padding frame.

---

## Platform Support

What each platform registers:

| Platform | SpiHw1 | SpiHw2 | SpiHw4 | SpiHw8 | SpiHw16 |
|----------|--------|--------|--------|--------|---------|
| ESP32 family | yes | no | no | no | no |
| STM32 F2/F4/F7/H7/L4 (not Mbed) | no | registered, but [caller data is not sent](#using-spihw-directly) | `begin()` not implemented | `begin()` not implemented | no |
| Teensy 4.x | no | yes (not validated on hardware) | yes (pin setup incomplete) | no | no |
| RP2040/RP2350 | no | registered, but [caller data is not sent](#using-spihw-directly) | same | same | no |
| SAMD21 | no | yes | no | no | no |
| SAMD51 | no | no | no | no | no |
| nRF52 | no | yes | 52840/52833 | no | no |

For adding a platform see [`shared/SPI_MANAGER_PATTERN.md`](./shared/SPI_MANAGER_PATTERN.md).

---

## Using SpiHw Directly

```cpp
#include <FastLED.h>
#include "platforms/shared/spi_hw_4.h"

bool sendQuad(size_t bytes_per_lane) {
    const auto& controllers = fl::SpiHw4::getAll();
    if (controllers.empty()) {
        return false;  // no quad hardware on this platform
    }
    auto hw = controllers[0];

    fl::SpiHw4::Config config;
    config.bus_num = 0;  // must match the controller's bus
    config.clock_speed_hz = 4000000;
    config.clock_pin = 2;
    config.data0_pin = 3;
    config.data1_pin = 4;
    config.data2_pin = 5;
    config.data3_pin = 6;
    if (!hw->begin(config)) {
        return false;
    }

    fl::DMABuffer buffer = hw->acquireDMABuffer(bytes_per_lane);
    if (!buffer.ok()) {
        hw->end();  // release the pins and DMA
        return false;
    }
    fl::span<fl::u8> out = buffer.data();  // bytes_per_lane * 4, interleaved
    // ... fill `out`, for example with fl::SPITransposer::transpose4() ...

    bool sent = hw->transmit() && hw->waitComplete();
    hw->end();
    return sent;
}
```

The pin numbers are placeholders; use pins your board supports.

**This does not work on RP2040/RP2350 yet.** There `acquireDMABuffer()` returns a
buffer that `transmit()` never reads, so the bytes you write to `out` are not
sent (`spi_hw_4_rp.cpp.hpp`; the 2- and 8-lane RP drivers and the STM32 drivers
return their buffer the same way).

---

## Testing

Host tests use mock drivers in `src/platforms/stub/` (`spi_1_stub.h` to `spi_16_stub.h`).

```bash
bash test spi_manager
```

Related tests: `tests/unit/platforms/shared/spi_manager.cpp` and `tests/unit/fl/channels/spi.cpp`.

---

## References

- `src/platforms/shared/spi_manager.h` - bus manager
- `src/platforms/shared/spi_hw_*.h` - hardware interfaces
- `src/platforms/shared/spi_types.h` - `DMABuffer`, `SPIError`, `TransmitMode`
- `src/fl/math/transposition.h` - `SPITransposer`
- `src/platforms/esp/32/drivers/spi/spi_device_proxy.h` - ESP32 device proxy
- `src/platforms/arm/mxrt1062/spi_device_proxy.h` - Teensy 4.x device proxy
- `src/platforms/arm/teensy/teensy4_common/spi_hw_2_mxrt1062.cpp.hpp`, `spi_hw_4_mxrt1062.cpp.hpp`
- `src/platforms/init_spi_hw.h` - platform dispatch
- `src/platforms/shared/spi_bitbang/README.md` - software multi-lane SPI
