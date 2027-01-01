# RP2xxx Common Code

This directory contains shared code for all Raspberry Pi RP2xxx platforms (RP2040, RP2350, and future variants). All code in this directory is platform-independent and works across the entire RP2xxx family.

## Files Overview

### PIO-Based Clockless LED Driver

#### `clockless_rp_pio.h`
**Purpose**: Legacy `addLeds<>()` clockless controller. Since #4589 it is a `fl::SlimBridgeController` over `ChannelEngineRpPio` (`BusTraits<Bus::FLEX_IO, 0>`), so legacy and Channel API strips share one PIO/DMA owner.

**Key Features**:
- Hardware-timed waveforms using PIO state machines (via the channel engine)
- DMA-based data transfer for efficient CPU usage
- `FASTLED_RP2040_CLOCKLESS_PIO 0` routes through `fl::SlimBridgeController` onto the blocking bit-bang engine `ChannelEngineRpBitBang` (`Bus::BIT_BANG`), with interrupts off for each frame
- `FASTLED_RP2040_CLOCKLESS_PIO_AUTO 1` maps WS2812 `addLeds<>()` onto the same slim bridge / `ChannelEngineRpPio`. Consecutive pins with matching length and timing share one multi-lane state machine, and independent strips run concurrently (#4620)
- Supports all common clockless LED protocols with configurable timing

**Usage**: Platform-specific wrappers include this file:
- `rp2040/clockless_arm_rp2040.h` includes `../rpcommon/clockless_rp_pio.h`
- `rp2350/clockless_arm_rp2350.h` includes `../rpcommon/clockless_rp_pio.h`

---

### PIO Programming Infrastructure

#### `pio_asm.h`
**Purpose**: `PIO_INSTR_*`, `PIO_*_SRC_*`, `PIO_*_DST_*`, `PIO_DELAY()` and `PIO_SIDESET()` macros for encoding PIO instructions programmatically.

**Platform Independence**: PIO instruction encoding is shared by the RP2040 and RP2350.

---

#### `pio_gen.h`
**Purpose**: Builds and loads the clockless PIO program at runtime

**Key Functions**:
```cpp
// Returns the program offset, or -1 if the PIO has no room. Arguments are PIO cycles.
static inline int add_clockless_pio_program(PIO pio, int T1, int T2, int T3);
static inline void remove_clockless_pio_program(PIO pio, uint offset);
static inline pio_sm_config clockless_pio_program_get_default_config(uint offset);
```

The four-instruction program drives the pin high for T1, drives the data bit for T2, then low for T3. In FastLED terms: T1 = T0H, T2 = T1H - T0H, T3 = bit period - T1H. Each period is limited to `CLOCKLESS_PIO_MAX_TIME_PERIOD` (32) cycles.

---

### Parallel Hardware SPI Drivers

These drivers use PIO and DMA to control multiple SPI-based LED strips (APA102, SK9822, etc.) simultaneously.

#### `spi_hw_2_rp.cpp.hpp`, `spi_hw_4_rp.cpp.hpp`, `spi_hw_8_rp.cpp.hpp`
**Purpose**: Dual-, quad- and octal-lane SPI output: one shared clock and 2, 4 or 8 data lanes.

**Pin Configuration**: You choose the pins in `SpiHwN::Config` (`clock_pin`, `data0_pin`, ...). Data pins must be consecutive GPIO numbers starting at `data0_pin`.

**Resource Usage** (per active bus):
- 1 PIO state machine
- 1 DMA channel
- 1 clock pin plus the data pins

Two logical buses are registered for each width.

---

### System Definitions

#### Public SPI API routing

RP2040's legacy `SPIOutput` template is intentionally software-only. The
public `FastLED.addLeds<APA102...>()` and `FastLED.addLeds<SK9822...>()` paths
are routed through the Channel API by `FASTLED_SPI_USES_CHANNEL_API` and use
`ChannelEngineRpSpi` with the fixed-function PL022 SPI0/SPI1 drivers. This is
the supported public hardware-SPI path for one LED stream.

The PIO+DMA `SpiHw2`, `SpiHw4`, and `SpiHw8` implementations are reserved for
`MultiLaneDevice`, which owns the per-lane buffers and performs bit
transposition before transmission. They are not interchangeable with the
single-channel `SpiChannelEngineAdapter`.

#### `led_sysdefs_rp_common.h`
**Purpose**: Common system definitions shared across all RP2xxx platforms

**Defines** (highlights):
- `FASTLED_FORCE_SOFTWARE_SPI` (the legacy `SPIOutput` template only; see above)
- `FAST_SPI_INTERRUPTS_WRITE_PINS` = 1
- `FASTLED_ALLOW_INTERRUPTS` = 1, which also defines `FASTLED_ACCURATE_CLOCK`
- `FASTLED_USE_PROGMEM` = 0

**Usage**: Included by platform-specific `led_sysdefs_arm_rpXXXX.h` files:
```cpp
// In rp2040/led_sysdefs_arm_rp2040.h (abridged)
#include "../rpcommon/led_sysdefs_rp_common.h"
#ifndef F_CPU
  #ifdef VARIANT_MCK
    #define F_CPU VARIANT_MCK
  #else
    #define F_CPU 125000000  // RP2040 default
  #endif
#endif
// rp2350 is the same with a 150000000 default
```

---

## Why Common Code?

### Benefits of Shared Implementation

1. **Single Source of Truth**: Bug fixes and improvements automatically benefit all RP platforms
2. **Easier Maintenance**: Update PIO logic once, works everywhere
3. **Future-Proof**: New RP variants (RP2040B, RP3000, etc.) get full support immediately
4. **Consistency**: Identical behavior across platforms reduces testing burden
5. **Reduced Duplication**: ~3KB of PIO code shared vs duplicated = significant savings

### Platform-Specific Adaptations

The common code uses these macros to adapt to platform differences:

```cpp
// PIO instance count (defined by pico-sdk)
NUM_PIOS  // 2 on RP2040, 3 on RP2350

// Platform detection
PICO_RP2040   // Defined for RP2040
PICO_RP2350   // Defined for RP2350

// CPU frequency (defined in platform-specific headers)
F_CPU  // 125000000 (RP2040) or 150000000 (RP2350)
```

---

## PIO Resource Allocation

### PIO Instance Usage

Each RP2xxx chip has multiple PIO instances, each containing 4 state machines:

**RP2040** (2 PIOs × 4 state machines = 8 total):
```
pio0: [sm0] [sm1] [sm2] [sm3]
pio1: [sm0] [sm1] [sm2] [sm3]
```

**RP2350** (3 PIOs × 4 state machines = 12 total):
```
pio0: [sm0] [sm1] [sm2] [sm3]
pio1: [sm0] [sm1] [sm2] [sm3]
pio2: [sm0] [sm1] [sm2] [sm3]  ← Additional PIO instance
```

### FastLED Resource Usage

**Clockless LEDs** (1 strip):
- 1 PIO state machine
- 1 DMA channel
- 1 GPIO pin (data output)

**Parallel SPI (2, 4 or 8 strips)**:
- 1 PIO state machine
- 1 DMA channel
- 1 clock pin plus 2, 4 or 8 consecutive data pins

---

## Technical Details

### PIO Program Loading and DMA

The PIO TX peripheral (`rp_pio_tx_peripheral.cpp.hpp`) loads the program, claims a state machine and a DMA channel, and streams the encoded words to the TX FIFO. The DMA transfer size is 8, 16 or 32 bits depending on the lane unit. Read that file rather than copying a snippet.

---

## Performance Characteristics

### Clockless LED Performance (WS2812)

| LEDs | Data Size | Transfer Time | CPU Usage |
|------|-----------|---------------|-----------|
| 100  | 300 bytes | ~3.0 ms       | < 1% CPU  |
| 500  | 1500 bytes| ~15 ms        | < 1% CPU  |
| 1000 | 3000 bytes| ~30 ms        | < 1% CPU  |

**Notes**:
- Transfer happens in background via DMA
- CPU free during transfer (except initial setup)
- Timing: 30 µs per LED (WS2812 protocol limitation)

### Parallel SPI Performance (APA102)

Lanes are clocked simultaneously, so frame time depends on the longest strip and the SPI clock, not on the number of lanes. As arithmetic, 100 APA102 LEDs are a little over 400 bytes per lane, roughly 0.33 ms at 10 MHz.

---

## Debugging Tips

### PIO Program Issues

If LEDs aren't working correctly:

1. **Check timing calculations**: Verify T1, T2, T3 values match LED datasheet
2. **Monitor PIO state machine**: Use `pio_sm_get_pc()` to check if program is running
3. **Verify GPIO configuration**: Ensure pin is set as output and connected to correct PIO
4. **Check F_CPU accuracy**: Wrong F_CPU causes incorrect timing

### DMA Issues

If data isn't transferring:

1. **Check DMA channel status**: Use `dma_channel_is_busy()` to verify transfer in progress
2. **Verify buffer alignment**: Some platforms require aligned buffers
3. **Check transfer count**: Ensure count matches actual data size
4. **Monitor FIFO**: Check if PIO TX FIFO is full/empty as expected

### Common Mistakes

```cpp
// ❌ WRONG: Direct PIO register access without claiming SM
pio_sm_set_enabled(pio0, 0, true);  // May conflict with other code

// ✅ CORRECT: Claim state machine first
uint sm = pio_claim_unused_sm(pio0, true);
pio_sm_set_enabled(pio0, sm, true);

// ❌ WRONG: Incorrect F_CPU
#define F_CPU 125000000  // But actually running at 133 MHz = timing errors!

// ✅ CORRECT: Match F_CPU to actual clock speed
#define F_CPU 133000000  // Correct for 133 MHz overclock
```

---

## Adding New LED Protocols

New clockless protocols need only a timing definition (T1, T2, T3 in nanoseconds, see `fl/chipsets/led_timing.h`); the PIO engine converts it. No changes to this directory are needed.

---

## Contributing

When modifying common code:

1. **Test on multiple platforms**: Changes must work on both RP2040 and RP2350
2. **Avoid platform-specific logic**: Use `NUM_PIOS` and `F_CPU` for adaptation
3. **Document timing assumptions**: Comment PIO cycle counts and timing requirements
4. **Verify resource usage**: Ensure PIO/DMA/pin usage is clearly documented

---

## References

- [RP2040 PIO Datasheet Section](https://datasheets.raspberrypi.com/rp2040/rp2040-datasheet.pdf#pio)
- [RP2350 PIO Enhancements](https://datasheets.raspberrypi.com/rp2350/rp2350-datasheet.pdf#pio)
- [Pico SDK PIO Examples](https://github.com/raspberrypi/pico-examples)
- [WS2812 Timing Specification](https://cdn-shop.adafruit.com/datasheets/WS2812.pdf)
- [APA102 Timing Specification](https://cdn-shop.adafruit.com/product-files/2343/APA102C.pdf)
