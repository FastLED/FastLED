# Multi-Width Software SPI: ISR and Blocking Implementations

Software-based parallel SPI drivers for ESP32 platforms with two implementation strategies:
- **ISR-based** (async, non-blocking via interrupts)
- **Main thread blocking** (inline bit-banging, lower overhead)

Both implementations use identical bit-banging logic - only the execution context differs.

## Generic single-line SPI pin policies

The generic template writer and its `BitbangPin` policy also live in this
folder. Derived static `hi()`/`lo()` methods alone do not override an optimized
hardware policy. See [the current limitation and explicit policy workaround](../../../../docs/SOFTWARE_SPI_PIN_POLICIES.md)
before customizing those internal pin types. Runtime SPI engines use separate
providers and are not covered by that workaround.

## 📐 Architecture Overview

### Two Implementation Strategies

FastLED provides two software SPI implementations using the same bit-banging logic:

1. **ISR-based SPI** (`spi_isr_*.h`): Async execution via timer interrupts
   - Non-blocking operation (main thread remains responsive)
   - Uses timer ISR to drive bit-banging at ~1.6MHz
   - Good for complex applications with multiple concurrent tasks

2. **Blocking SPI** (`spi_block_*.h`): Inline execution on main thread
   - Simpler API (no ISR setup/teardown)
   - Lower overhead (no interrupt context switching)
   - Better timing precision (no interrupt jitter)
   - Good for straightforward LED updates

### Core Design Principle

Both implementations share the **same bit-banging logic** and **256-entry LUT design**. Only the execution context differs (ISR vs main thread), making the implementation highly maintainable and consistent.

```
┌─────────────────────────────────────────────────────────────────┐
│          Shared Bit-Banging Logic (256-entry LUT)               │
│  - GPIO SET/CLEAR mask lookup                                   │
│  - Platform-agnostic (ESP32 & host)                             │
│  - Zero volatile reads, write-only                              │
└────────────────┬───────────────────────────┬────────────────────┘
                 │                           │
     ┌───────────▼────────────┐    ┌────────▼─────────────┐
     │   ISR Implementation   │    │ Blocking Implementation│
     │  - Timer-driven ISR    │    │  - Main thread inline  │
     │  - Async/non-blocking  │    │  - Synchronous/blocking│
     │  - ~1.6MHz ISR tick    │    │  - No ISR overhead     │
     └───────────┬────────────┘    └────────┬───────────────┘
                 │                           │
     ┌───────────▼────────────────────────┐ │
     │   ISR Width Wrappers               │ │
     │  - SpiIsr1  (1-way)                │ │
     │  - SpiIsr2  (2-way)                │ │
     │  - SpiIsr4  (4-way)                │ │
     │  - SpiIsr8  (8-way) ✨             │ │
     └────────────────────────────────────┘ │
                                            │
              ┌─────────────────────────────▼────────────┐
              │   Blocking Width Wrappers                │
              │  - SpiBlock1  (1-way) ✅                 │
              │  - SpiBlock2  (2-way) ✅                 │
              │  - SpiBlock4  (4-way) ✅                 │
              │  - SpiBlock8  (8-way) ✨ NEW!           │
              └──────────────────────────────────────────┘
```

## 📊 Width Variants & Implementation Matrix

### ISR-Based Implementations (Async, Non-Blocking)

| Width | Data Pins | Clock | Class Name | Header File |
|-------|-----------|-------|------------|-------------|
| 1-way | 1 (D0) | 1 | `SpiIsr1` | `spi_isr_1.h` |
| 2-way | 2 (D0-D1) | 1 | `SpiIsr2` | `spi_isr_2.h` |
| 4-way | 4 (D0-D3) | 1 | `SpiIsr4` | `spi_isr_4.h` |
| 8-way | 8 (D0-D7) | 1 | `SpiIsr8` | `spi_isr_8.h` |
| 16-way | 16 | 1 | `SpiIsr16` | `spi_isr_16.h` |
| 32-way | 32 | 1 | `SpiIsr32` | `spi_isr_32.h` |

### Blocking Implementations (Inline, Main Thread)

| Width | Data Pins | Clock | Class Name | Header File |
|-------|-----------|-------|------------|-------------|
| 1-way | 1 (D0) | 1 | `SpiBlock1` | `spi_block_1.h` |
| 2-way | 2 (D0-D1) | 1 | `SpiBlock2` | `spi_block_2.h` |
| 4-way | 4 (D0-D3) | 1 | `SpiBlock4` | `spi_block_4.h` |
| 8-way | 8 (D0-D7) | 1 | `SpiBlock8` ✨ | `spi_block_8.h` ✨ |
| 16-way (only D0-D7 carry data) | 16 | 1 | `SpiBlock16` | `spi_block_16.h` |
| 32-way (unusable on single-bank targets) | 32 | 1 | `SpiBlock32` | `spi_block_32.h` |

`SpiBlock16` sends one byte per step, so lanes 8-15 are always driven low.
`SpiBlock32::setPinMapping()` always returns `false` on single-bank targets, since
32 data pins leave no pin for the clock. See [Pin mapping rules](#pin-mapping-rules).

### When to Use Each Width

- **1-way (Single-SPI)**: Ideal for simple applications, baseline testing, or when GPIO pins are scarce.
- **2-way (Dual-SPI)**: Matches hardware Dual-SPI topology on ESP32-C2/C3/C6/H2 platforms.
- **4-way (Quad-SPI)**: Matches hardware Quad-SPI topology on ESP32/S2/S3/P4 platforms. Balances parallelism with pin usage.
- **8-way (Octo-SPI)**: Maximum throughput, drives 8 LED strips simultaneously.

### ISR vs Blocking: When to Use Each

**Choose ISR-based SPI when:**
- ✅ You need non-blocking LED updates
- ✅ Main thread must remain responsive during transmission
- ✅ Complex application with multiple concurrent tasks
- ✅ Async operation is preferred

**Choose Blocking SPI when:**
- ✅ Simple LED update patterns
- ✅ Lower overhead needed (no ISR context switching)
- ✅ Blocking during LED update is acceptable
- ✅ Better timing precision required (no interrupt jitter)
- ✅ Simpler code/API preferred

## 🔑 Key Files

### ISR Implementation
- **`spi_isr_engine.h`** - C interface for ISR driver (formerly `fl_parallel_spi_isr_rv.h`)
- **`spi_isr_engine.cpp.hpp`** - RISC-V optimized ISR implementation
- **`spi_isr_1.h`** - 1-way ISR wrapper (formerly `parallel_spi_isr_single_esp32c3.hpp`)
- **`spi_isr_2.h`** - 2-way ISR wrapper (formerly `parallel_spi_isr_dual_esp32c3.hpp`)
- **`spi_isr_4.h`** - 4-way ISR wrapper (formerly `parallel_spi_isr_quad_esp32c3.hpp`)
- **`spi_isr_8.h`** - 8-way ISR wrapper ✨ (formerly `fastled_parallel_spi_esp32c3.hpp`)

### Blocking Implementation
- **`spi_block_1.h`** - 1-way blocking inline bit-banger (formerly `parallel_spi_blocking_single.hpp`)
- **`spi_block_2.h`** - 2-way blocking inline bit-banger (formerly `parallel_spi_blocking_dual.hpp`)
- **`spi_block_4.h`** - 4-way blocking inline bit-banger (formerly `parallel_spi_blocking_quad.hpp`)
- **`spi_block_8.h`** - 8-way blocking inline bit-banger ✨ (NEW!)

### Platform Support
- **`spi_platform.h`** - Platform abstraction layer (ESP32 vs host)
- **`../../esp/32/drivers/spi/spi_platform_esp32.cpp.hpp`** - ESP32 platform-specific implementation

### Host Simulation (Testing)
- **`host_sim.h`** - Host simulation API (formerly `fl_parallel_spi_host_sim.h`)
- **`host_sim.cpp.hpp`** - Ring buffer capture for GPIO events
- **`host_timer.cpp.hpp`** - Timer simulation for testing

## 🚀 Usage Examples

### Blocking SPI (Simpler API, Inline Execution)

```cpp
#include "platforms/shared/spi_bitbang/spi_block_4.h"

using namespace fl;

void setup() {
    // Create 4-way SPI blocking driver instance
    SpiBlock4 spi;

    // Configure pin mapping (4 data pins + 1 clock).
    // A rejected mapping returns false and changes nothing.
    if (!spi.setPinMapping(0, 1, 2, 3, 8)) {  // D0-D3 = GPIO0-3, CLK = GPIO8
        return;
    }

    // Prepare data buffer
    uint8_t data[4] = {0x0F, 0x0A, 0x05, 0x00};
    spi.loadBuffer(data, 4);

    // Transmit (blocks until complete - inline bit-banging)
    spi.transmit();

    // Done! No ISR setup/teardown needed.
}
```

### ISR-Based SPI (Async, Non-Blocking)

```cpp
#include "platforms/shared/spi_bitbang/spi_isr_4.h"

using namespace fl;

void setup() {
    // Create 4-way SPI ISR driver instance
    SpiIsr4 spi;

    // Configure pin mapping (4 data pins + 1 clock).
    // A rejected mapping returns false and changes nothing.
    if (!spi.setPinMapping(0, 1, 2, 3, 8)) {  // D0-D3 = GPIO0-3, CLK = GPIO8
        return;
    }

    // Prepare data buffer
    uint8_t data[4] = {0x0F, 0x0A, 0x05, 0x00};
    spi.loadBuffer(data, 4);

    // Setup ISR (1.6MHz timer → 800kHz SPI bit rate)
    spi.setupISR(1600000);

    // Wait for memory visibility
    SpiIsr4::visibilityDelayUs(10);

    // Start transfer (non-blocking - ISR handles transmission)
    spi.arm();

    // Wait for completion (main thread can do other work here)
    while (spi.isBusy()) {
        delay(1);
    }

    // Acknowledge completion
    spi.ackDone();

    // Stop ISR
    spi.stopISR();
}
```

## 📚 API Reference

### Blocking SPI API (All Widths)

```cpp
// Pin configuration (varies by width)
bool setPinMapping(...);  // 1-way: (data, clk)
                          // 2-way: (d0, d1, clk)
                          // 4-way: (d0, d1, d2, d3, clk)
                          // Returns false, changing nothing, when a mapping is
                          // rejected (see "Pin mapping rules" below).

// Data transfer (simple blocking API)
void loadBuffer(const uint8_t* data, uint16_t n);  // Load up to 256 bytes
void transmit();                                    // Block and transmit inline
```

**Key Features:**
- Simpler API (only 3 methods needed)
- No ISR setup/teardown
- Blocks until transmission complete
- Lower overhead than ISR
- Better timing precision

### Pin mapping rules

`setPinMapping()` is `FL_NO_DISCARD`: check its result. It returns `false` and
keeps the previous mapping when:

- a pin is outside GPIO 0-31;
- two data lanes use the same pin, or one of them uses the clock pin. This
  includes lanes 8 and up of the 16- and 32-way drivers, which the byte table
  only ever clears. 32 data pins plus a clock cannot fit one 32-bit bank, so
  `SpiBlock32::setPinMapping()` always returns `false` on single-bank targets;
- (`setPinMappingWithMask()`) the clock mask does not name exactly one pin.

`SpiIsr8/16/32` take raw masks instead of pin indices. `setClockMask()`,
`setLUTEntry()` and `loadLUT()` are `FL_NO_DISCARD` and return `false`,
changing nothing, when the clock mask is empty, names more than one pin, or
names a pin the loaded table drives; when a table entry sets and clears the
same pin or touches the clock; or when `loadLUT()` is given a null array.
`loadLUT()` checks every entry before writing any.

### ISR-Based SPI API (All Widths)

```cpp
// Pin configuration (varies by width)
bool setPinMapping(...);  // 1-way: (data, clk)
                          // 2-way: (d0, d1, clk)
                          // 4-way: (d0, d1, d2, d3, clk)
                          // 8-way: (d0-d7, clk)
                          // Returns false, changing nothing, when a mapping is
                          // rejected (see "Pin mapping rules" below).

// Data transfer (async API)
void loadBuffer(const uint8_t* data, uint16_t n);  // Load up to 256 bytes
int setupISR(uint32_t timer_hz);                   // Setup timer ISR
void arm();                                         // Start async transfer
bool isBusy() const;                               // Check if transfer active
void ackDone();                                    // Acknowledge completion
void stopISR();                                    // Stop timer ISR

// Memory visibility (required before arm())
static void visibilityDelayUs(uint32_t us);       // Wait for memory sync

// Status flags
uint32_t statusFlags() const;                      // Get status (BUSY | DONE)
static constexpr uint32_t STATUS_BUSY = 1u;
static constexpr uint32_t STATUS_DONE = 2u;
```

**Key Features:**
- Non-blocking operation
- Main thread remains responsive
- Requires ISR setup/management
- Good for complex applications

## 🧪 Testing Infrastructure

### Host Simulation

Both ISR and blocking implementations include **host simulation** for testing on development machines without ESP32 hardware:

- **Ring Buffer Capture**: All GPIO write operations are captured
- **Manual Tick Control**: ISR tests drive execution tick-by-tick for deterministic results
- **Event Inspection**: Tests examine GPIO events to verify correctness
- **Same Code Paths**: Identical bit-banging logic runs on both ESP32 and host

### Running Tests

Unit tests for this folder live in `tests/unit/platforms/shared/spi_bitbang/` (pin mapping, platform layer, software SPI).

```bash
bash test spi_pin_mapping
bash test spi_platform
```

## 📖 Examples

There are no dedicated ISR or blocking driver examples. The usage snippets above are the reference.

## 🔧 Technical Details

### ISR Core Design

The ISR driver uses a **256-entry Look-Up Table (LUT)** that maps each possible byte value to GPIO SET/CLEAR masks:

```cpp
struct PinMaskEntry {
    uint32_t set_mask;    // GPIO pins to set high
    uint32_t clear_mask;  // GPIO pins to clear low
};

PinMaskEntry g_lut[256];  // LUT for all byte values (0x00-0xFF)
```

For each byte transmitted:
1. ISR reads byte value from data buffer
2. Looks up SET/CLEAR masks in LUT
3. Writes masks to GPIO registers (no branching!)
4. Toggles clock pin
5. Advances to next byte

### Platform Abstraction

GPIO writes are abstracted through macros that select ESP32 hardware or host simulation:

```cpp
#ifdef FASTLED_SPI_HOST_SIMULATION
    // Host: Capture to ring buffer
    #define FL_GPIO_WRITE_SET(mask)   fl_gpio_sim_write_set(mask)
    #define FL_GPIO_WRITE_CLEAR(mask) fl_gpio_sim_write_clear(mask)
#else
    // Hardware: direct MMIO write. ESP32 takes GPIO_OUT_W1TS_REG/W1TC_REG from its
    // SDK; any other target must define both FASTLED_GPIO_W1TS_ADDR and
    // FASTLED_GPIO_W1TC_ADDR, or SpiBlock*::transmit() does not compile there.
    #define FL_GPIO_WRITE_SET(mask) \
        (*(volatile uint32_t*)(uintptr_t)FASTLED_GPIO_W1TS_ADDR = (mask))
    #define FL_GPIO_WRITE_CLEAR(mask) \
        (*(volatile uint32_t*)(uintptr_t)FASTLED_GPIO_W1TC_ADDR = (mask))
#endif
```

### Performance Characteristics

- **Zero volatile reads**: ISR only writes, never reads (eliminates stalls)
- **No branching**: LUT lookup is direct, no conditional jumps
- **Minimal jitter**: High-priority ISR with predictable execution time
- **Configurable timing**: Timer frequency adjusts SPI bit rate

**Typical Configuration**:
- Timer: 1.6MHz
- SPI bit rate: 800kHz (2 ISR calls per bit: set data + clock)
- Byte rate: ~100 kB/s per data pin

## 🎯 Design Goals

1. **Code Reusability**: Single ISR core for all widths
2. **Platform Portability**: Same code runs on ESP32 and host
3. **Testability**: Host simulation enables fast, deterministic testing
4. **Performance**: Zero-read ISR with LUT-based operation
5. **Maintainability**: Width-specific code isolated to LUT initialization

## 🔄 Relationship to Hardware SPI

These drivers are separate from the hardware `SpiHwN` interfaces in `platforms/shared/`. See the capability matrix in [`../../readme.md`](../../readme.md) for which platforms register hardware SPI, and `src/platforms/shared/README.md` for the transposer.

### Primary Use Cases for Software ISR

1. **Host-side testing**: Mock ESP32 behavior for unit tests
2. **Validation**: Verify ISR logic before hardware deployment
3. **Fallback**: When hardware SPI unavailable
4. **Low-level debugging**: Inspect GPIO events with ring buffer

## 🤝 Contributing

When adding new width variants or modifying implementations:

1. Run the tests listed under "Running Tests"
2. Follow existing code patterns:
    - ISR: see `spi_isr_4.h`
    - Blocking: see `spi_block_4.h`
3. Update this README with any architectural changes
4. Add unit tests for new functionality

## 📊 Performance Comparison: ISR vs Blocking

### Performance Characteristics

| Characteristic | ISR-Based | Blocking (Inline) |
|----------------|-----------|-------------------|
| **Execution Context** | Timer ISR (~1.6MHz) | Main thread inline |
| **Overhead** | ISR context switch | None (inline) |
| **Latency** | ISR entry delay | Zero (immediate) |
| **Jitter** | Interrupt scheduling | None (deterministic) |
| **Main Thread** | Non-blocking | Blocks during TX |
| **API Complexity** | Higher (7+ methods) | Lower (3 methods) |
| **Use Case** | Complex apps | Simple apps |
| **Bit Rate** | ~800kHz effective | Higher potential |

### Expected Performance Gains (Blocking over ISR)

- **Lower Latency**: No ISR entry overhead (~20-30 CPU cycles saved)
- **Higher Throughput**: No interrupt scheduling delays
- **Better Precision**: No interrupt jitter or priority conflicts
- **Simpler Code**: Fewer API calls, no ISR management

### Trade-offs

**ISR Advantages:**
- Main thread remains responsive
- Good for multi-tasking applications

**Blocking Advantages:**
- Simpler to understand and use
- Lower CPU overhead
- More predictable timing
- Easier to debug
