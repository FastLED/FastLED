# ESP32 Platform Architecture

## Overview

The ESP32 platform code covers the ESP32 family (classic, S2, S3, C2, C3, C5,
C6, H2, P4 and others). Clockless and clocked LED output goes through channel
drivers, one directory per peripheral under `drivers/`. See `README.md` for the
user-facing options and `feature_flags/enabled.h` for what each chip supports.

## Directory Structure

```
src/platforms/esp/32/
├── core/              # Pins, SPI dispatch, sysdefs, delays, aggregator (fastled_esp32.h)
├── feature_flags/     # FASTLED_ESP32_HAS_* per chip and IDF version
├── drivers/
│   ├── rmt/           # RMT TX: rmt_4/ (IDF 4) and rmt_5/ (IDF 5+)
│   ├── rmt_rx/        # RMT receive
│   ├── parlio/        # PARLIO TX (ESP32-P4/C6/H2/C5)
│   ├── parlio_rx/     # PARLIO receive
│   ├── i2s/, i2s_spi/ # Classic ESP32 I2S parallel output
│   ├── i2s_rx/        # I2S receive
│   ├── lcd_spi/       # ESP32-S3 LCD_CAM (clockless and clocked)
│   ├── lcd_cam/       # ESP32-P4 RGB LCD
│   ├── spi/           # Clockless-over-SPI and single-lane clocked SPI
│   ├── uart/          # Clockless over UART
│   └── gpio_isr_rx/   # MCPWM edge capture
├── interrupts/        # Architecture-specific interrupt helpers
└── audio/, ota/, net/, link/, codec/, ...
```

## Driver Selection

`addLeds` links the default driver of the chip (`DefaultBus` in
`fl/channels/bus.h`, legacy controller alias in `platforms/esp/clockless.h`):

| Chips | Clockless default | Clocked (SPI) default |
|---|---|---|
| ESP32 | RMT | I2S (`Bus::FLEX_IO`) |
| ESP32-S3 | RMT | LCD_CAM (`Bus::FLEX_IO`) |
| ESP32-P4, C6, H2, C5 | PARLIO (`Bus::FLEX_IO`) | PARLIO |
| ESP32-S2, C3 | RMT | bit-bang / legacy SPI output |

Name another driver with the last template argument of `addLeds`, for example
`fl::Bus::RMT`, `fl::Bus::SPI`, `fl::Bus::UART` or `fl::Bus::FLEX_IO`.
For `fl::Bus::UART`, also include
`platforms/esp/32/drivers/uart/bus_traits.h`; `FastLED.h` does not.
Drivers do not register themselves; `fl::enableDrivers<>()` or
`FastLED.enableAllDrivers()` registers more of them at run time. Priorities are
in `fl/channels/bus_priorities.h`.

## Stock Arduino USB ownership

Stock Arduino CDC startup remains supported without changing core flags merely
to include FastLED. Unless native USB is explicitly selected, FastLED uses SDK
UART while application `Serial` retains its framework-owned USB route. Existing
FBuild USB profiles explicitly select native ownership and retain their RPC
transport. See [stock console integration](../../../../docs/ESP32_STOCK_CONSOLE_INTEGRATION.md)
for configuration, footprint accounting and physical validation limits.

## Target-Specific Code Organization

Chip differences are handled with preprocessor conditions inside files (the
`FL_IS_ESP_*` macros and `SOC_*` capabilities) rather than per-chip directories.

### Architecture-Specific Code

Architectural differences (Xtensa vs RISC-V) are handled in two ways:

1. **Timing functions**: Separate files for Xtensa and RISC-V
   - `core/delay.h` / `core/delay_riscv.h`
   - `core/delaycycles.h` / `core/delaycycles_riscv.h`

2. **Interrupt handlers**: Dedicated `interrupts/` directory
   - `interrupts/xtensa_lx6.hpp` - ESP32 classic (LX6 core)
   - `interrupts/xtensa_lx7.hpp` - ESP32-S2/S3 (LX7 core)
   - `interrupts/riscv.hpp` - ESP32-C3/C6/H2/P4 (RISC-V)

## IDF Version Branching

The RMT driver has separate implementations for ESP-IDF 4.x and 5.x. The
selection is `FASTLED_RMT5`, which defaults from the IDF version:

```cpp
// drivers/rmt/clockless_rmt_esp32.h
#if !FASTLED_RMT5
    #include "rmt_4/idf4_clockless_rmt_esp32.h"
#else
    #include "rmt_5/idf5_clockless.h"
#endif
```

### Why Separate rmt_4/ and rmt_5/?

**Incompatible APIs**: ESP-IDF 5.x completely redesigned the RMT peripheral API. The two implementations cannot coexist.

**Different architectures**:
- **RMT4**: the SDK's legacy RMT driver with an IRAM byte translator
- **RMT5**: the ESP-IDF 5 RMT TX driver, with DMA on chips that support it

**Cannot be merged**: Attempting to unify them would create unmaintainable #ifdef spaghetti.

## Hardware SPI vs Clockless SPI

Both live in `drivers/spi/` and are unrelated:

- **Clocked SPI** (`spi_hw_1_esp32.cpp.hpp`): drives APA102, SK9822 and other
  chipsets with a clock line, single lane, on SPI2 (and SPI3 where present).
- **Clockless over SPI** (`channel_driver_spi.cpp.hpp`, ESP-IDF 5+): uses the
  SPI data line to produce clockless waveforms (WS2812, SK6812 and similar). The
  SPI clock is not wired to the strip.

## Key Design Decisions

### 1. No Target Directories

**Decision**: Use inline `#ifdef CONFIG_IDF_TARGET_*` within files rather than separate directories per target.

**Rationale**:
- 90%+ of code is target-agnostic
- Pin mappings are the primary difference
- Reduces code duplication
- Easier to maintain cross-target features

**When might this change?**: If target-specific code exceeds 100 lines per file, consider extracting to target-specific files.

### 2. No Environment Directories (Arduino vs ESP-IDF)

**Decision**: Use native Espressif APIs on every ESP32 variant, under both
Arduino-ESP32 and bare ESP-IDF. Select the required SDK capability, such as
`FL_HAS_INCLUDE("driver/gpio.h")`, at the platform dispatch boundary.

**Rationale**:
- Arduino-ESP32 bundles ESP-IDF, so its presence does not require Arduino APIs
- Selecting SDK drivers directly keeps peripheral ownership and linker dependencies explicit
- Separate directories would duplicate 95% of code

**Rule: ESP platform source must not include or probe for `Arduino.h` or
`WProgram.h`, or include `platforms/arduino/io_arduino.hpp`.** There is no
Arduino-backend opt-in exception. `EspArduinoHeaderChecker` enforces this through
normal `./lint`, including inactive preprocessor branches. A header-availability
probe for Arduino is itself an unwanted dependency decision, even if the native
branch would usually be selected. Application sketches may still include
`Arduino.h` and explicitly use Arduino `Serial`; this policy governs FastLED's
ESP implementation.

`pin_esp32_native.hpp`'s SDK capability checks remain the reference pattern.
Keep chip selection at the preprocessor boundary and select concrete C++ types
for shared behavior; do not duplicate framework-specific implementations.

Two categories of exception to the "no `defined(ARDUINO)`" rule are expected and fine, and don't need converting:

1. **Platform identification**, not dispatch: `is_esp.h`'s `ARDUINO_ARCH_ESP32`/`ARDUINO_ARCH_ESP8266` checks identify which chip family is compiling, not which framework/API surface to call.
2. **Host-mock selection**: files under `drivers/*/​*_mock.cpp.hpp` and their matching `channel_driver_*.cpp.hpp` dispatchers guard on `!defined(ARDUINO) && (linux/apple/win)` to select the host test-double vs the real device implementation — that's choosing device-vs-host, not Arduino-vs-IDF, and both device-side arms already dispatch on capability detection internally.

#### Native console transports

- **UART:** use the ESP-IDF UART driver. Console interrupts use level 1 so
  timing-sensitive RMT level-3 interrupts can preempt console traffic.
- **Hardware USB Serial/JTAG:** use the SDK USB Serial/JTAG driver when the
  selected chip and board route support that peripheral. Set
  `FASTLED_ESP_FORCE_USB_SERIAL_JTAG=1` and disable
  `ARDUINO_USB_CDC_ON_BOOT` globally, removing any board default that enables
  it. Arduino HWCDC installs a separate interrupt handler and RX queue; it
  cannot share the native driver. Flag changes must apply to the core build,
  not just a sketch header.
- **TinyUSB CDC:** this is a separate USB peripheral path, not a synonym for
  hardware USB Serial/JTAG. Native ownership is explicit with
  `FL_ESP_USE_TINYUSB_CDC=1`. Set all Arduino USB startup flags to zero:
  `ARDUINO_USB_CDC_ON_BOOT`, `ARDUINO_USB_MSC_ON_BOOT`,
  `ARDUINO_USB_DFU_ON_BOOT`, and `ARDUINO_USB_ON_BOOT`. Arduino's automatic CDC
  startup installs callbacks that consume incoming bytes, so a second native
  reader cannot safely share that ownership. Supply `USB_VID`/`USB_PID` from
  the board build configuration; identities must already exist in the
  [FastLED boards registry](https://github.com/FastLED/boards), following
  [the registry policy](../../../../agents/docs/usb-vid-pid-registry.md).

Board USB-mode flags are configuration inputs; they do not authorize Arduino
API calls. Compile checks and UART RPC tests do not establish native USB
enumeration, RX/TX, disconnect, or reconnect behavior: verify those on the
corresponding physical USB transport before claiming hardware support.

The `esp32s2` build profile defaults FastLED's console to SDK UART and leaves
the application's Arduino USB startup settings unchanged. An application's
Arduino CDC connection is a separate route; it does not establish FastLED
RPC over USB. Native TinyUSB remains an explicit opt-in pending physical
enumeration, CDC RPC and reconnect validation in #4893. No previous USB
console parity is claimed. The opt-in uses the internal full-speed PHY on
S2/S3 and the UTMI high-speed PHY on P4.

### 3. IDF Version Separation (rmt_4/ vs rmt_5/)

**Decision**: Completely separate implementations for ESP-IDF 4.x and 5.x. The
APIs are incompatible and the two SDK RMT drivers cannot coexist in one binary.

### 4. Logging Control

**Decision**: Lightweight logging via `core/esp_log_control.h` to avoid heavy `vfprintf` dependency.

**Rationale**:
- ESP-IDF's `esp_log` pulls in 10-20KB of printf/vfprintf code
- Many sketches don't need logging (constrained flash/RAM)
- Conditional logging: enabled only when `SKETCH_HAS_LARGE_MEMORY` is true
- Minimal error handling: `FASTLED_ESP32_MINIMAL_ERROR_HANDLING` skips logging entirely

### 5. Interrupt Handlers in Separate Directory

**Decision**: Move architecture-specific interrupt handlers to `interrupts/` directory.

**Rationale**:
- Clear separation between Xtensa LX6, LX7, and RISC-V implementations
- Interrupt handling is orthogonal to driver selection
- Easier to add new architectures (e.g., future Xtensa LX8)

## References

- `README.md` - driver selection and build flags
- `drivers/rmt/rmt_5/README.md` - RMT5 driver
- `drivers/parlio/README.md` - PARLIO driver
- `drivers/rmt/rmt_5/RMT_RESEARCH.md` - RMT5 research notes
- `drivers/lcd_cam/implementation_notes.md` - LCD research notes
- `interrupts/INVESTIGATE.md` - interrupt research notes

### Optional console writer without Arduino headers

ESP output checks the weak C symbol `fastled_esp_console_write` before using
its native writer. A weak reference does not extract an adapter or Arduino
Serial object from an archive. An application can provide the function in an
object it already links, without exposing Arduino types to FastLED:

```cpp
// Application code; initialize Serial in setup before using it.
#include <Arduino.h>
#include <stddef.h>
#include <stdint.h>

extern "C" size_t fastled_esp_console_write(const uint8_t* bytes,
                                            size_t size) noexcept {
    if (!Serial) return static_cast<size_t>(-1); // Use native output.
    return Serial.write(bytes, size);
}
```

Return the accepted byte count, or `size_t(-1)` to choose native output. A
partial count is not retried through a different writer. The provider must not
call FastLED's console functions recursively. This hook redirects output only;
console initialization and input retain their selected backend.

Native UART and Arduino `Serial.write(buffer, size)` already share the SDK
per-port TX mutex. FastLED assembles each `println` body and newline into one
write so another complete-buffer writer cannot split it. Separate application
`print` calls remain separate records; a private FastLED mutex cannot make
those calls atomic against arbitrary Arduino output. USB backend chunking has
its own transport limits, so this UART guarantee is not a USB frame guarantee.

For older Arduino 2.x cores before 2.0.17, an address-only weak reference detects
an already linked `HardwareSerial` object. Only that coexistence case initializes
the small C UART HAL before installing a fresh console driver, avoiding the old
core's null-mutex crash on a later `Serial.begin()`. Preinstalled ports keep
their configuration. No class layout or C++ method ABI is assumed; native-only
sketches do not acquire a strong dependency on Arduino's Serial object.

The native TinyUSB driver currently provides a CDC-only device. Applications
using composite USB classes must migrate those classes with the device-stack
owner. Arduino's software upload/reset handshake is not provided by this
backend; use the board's ROM download/BOOT procedure when necessary. Neither
compilation nor UART AutoResearch establishes USB enumeration or reset parity.

Packaged TinyUSB SDKs can enable class drivers absent from this device's CDC
configuration. Their mandatory callbacks must be supplied by the native owner
with unsupported responses; otherwise the linker may extract Arduino composite
USB owners to satisfy those references. These callbacks do not advertise or
implement HID, storage, network, or DFU interfaces. Modern Arduino startup can
also reference Serial0 directly (for example, main.cpp in core 3.3.11 calls
Serial0.setPins). Removing FastLED's references does not remove that independent
framework root; do not silently disable application Serial to hide it.


#### Console change validation

The matched 96-pixel Lolin D32 reporter, built with Arduino 2.0.17 / IDF 4.4.7,
uses 289,446 bytes flash and 23,476 bytes physical static RAM with the native
console. The previous async RMT baseline uses 293,006 / 23,716 bytes: a saving
of 3,560 flash and 240 static RAM bytes. No executable HardwareSerial or
Arduino String functions remain in the native reporter. This does not remove
the entire regression relative to 3.10.3 (253,022 / 22,216 bytes).

Physical classic ESP32 validation uses the canonical AutoResearch
`esp32dev_idf44` target (Arduino 2.0.3 / IDF 4.4.1). Native RPC and three RMT
loopback cases pass. Both initialization orders, real baud changes to 57,600
and back to 115,200, and the optional writer hook pass six concurrent-output
batches: 240 exact 192-byte records, with heap integrity before and after every
batch. The provider case records exactly 20 adapter calls. These measurements
cover UART hardware; native USB still requires physical enumeration and
reconnection validation on each route.


The clean native sanitizer suite passes 326 unit targets and 95 examples.
Normal `bash lint` passes. The previous console dispatcher produces two
`EspArduinoHeaderChecker` violations when checked as an isolated source copy;
the current dispatcher passes. No additional CI workflow is needed.
