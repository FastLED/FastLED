# FastLED UART Driver for ESP32

## Overview

The UART driver (`ChannelEngineUART`) sends clockless LED data (WS2812 class) out of an ESP32 UART TX signal. It is not the default driver on any ESP32: name it with `fl::Bus::UART`. It needs ESP-IDF 4.0 or newer (`FASTLED_ESP32_HAS_UART`).

## Key Features

- **Single-Lane Output**: Each UART block drives one data line at a time
- **Buffered TX**: Encoded bytes go into the ESP-IDF UART driver's TX ring buffer, and the UART interrupt feeds the FIFO
- **Timing from the chipset**: The lookup table and baud rate are computed from the strip's `ChipsetTimingConfig`
- **Inverted TX**: The TX signal is inverted, so the line idles LOW and the start bit supplies the leading HIGH
- **2 LED bits per UART frame** (4:1 byte expansion)
- **No Transposition**

## How It Works

### Frame Structure

With TX inversion the frame on the wire is:

```
[START = HIGH] [data bits, inverted] [STOP = LOW]
```

In the usual geometry ("wave10", 8 data bits) one 10-bit frame holds 2 LED bits of 5 pulses each. Some timings use a second geometry with 6 data bits and 4 pulses per LED bit ("wave8-frame"). The table is built by `buildWave10Lut()` in `fl/channels/uart_wave_encoder.h`.

### Baud Rate

One UART bit is one pulse:

```
baud = pulses_per_bit x 1e9 / LED bit period (ns)
```

For 800 kHz WS2812 timing with 5 pulses per bit that is 4 Mbps. `canHandle()` rejects timings that cannot be represented at 5 Mbps or less. Strips with different timings are sent one after another, and the UART is reinitialized when the baud rate or word length changes.

### Buffer Management

```
encoded bytes = LED data bytes x 4
```

An RGB strip needs 12 encoded bytes per LED (100 LEDs: 1,200 bytes; 1000 LEDs: 12,000 bytes).

## Hardware Support

### UART blocks

- `fl::Bus::UART` uses UART1.
- `fl::Bus::UART` instance 1 uses UART2. `FastLED.enableAllDrivers()` adds it on the classic ESP32 only.
- UART0 is the console and is never used.

## Usage

### Basic Single Strip
```cpp
#include "FastLED.h"
#include "platforms/esp/32/drivers/uart/bus_traits.h"  // declares the UART driver

#define NUM_LEDS 100
#define DATA_PIN 17  // GPIO pin for UART TX

CRGB leds[NUM_LEDS];

void setup() {
    FastLED.addLeds<WS2812, DATA_PIN, GRB, fl::Bus::UART>(leds, NUM_LEDS);
}

void loop() {
    fill_rainbow(leds, NUM_LEDS, 0, 7);
    FastLED.show();
}
```

Several strips on `fl::Bus::UART` share UART1 and are sent one after another, not in parallel.

## Frame Time

For 800 kHz timing at 4 Mbps, each LED data byte takes 4 frames x 10 bits x 250 ns = 10 us, the same as the LED protocol itself. An RGB LED takes 30 us, so 1000 LEDs take 30 ms plus the reset time.

## Technical Details

### Color Component Order

The color order comes from the `RGB_ORDER` argument of `addLeds` (`GRB` for WS2812). The driver sends the bytes in the order it receives them.

## Known Limitations

### Single-Lane Architecture

- **One strip at a time per UART**
- **No parallel lanes** (PARLIO and I2S/LCD_CAM drivers do that)

### ESP32-C6 Validation Limitation

**Hardware-in-the-Loop Testing on ESP32-C6**:

Automated validation using ESP32-C6's RMT RX peripheral has a known hardware limitation:

- **RMT RX buffer size**: 64 symbols (hardware limit, cannot be increased)
- **UART edge count**: ~120 edges per LED (12 UART frames x ~10 edges/frame)
- **Result**: RMT cannot capture complete UART transmissions for validation purposes

This limitation affects **validation only**.

**Validation workaround on ESP32-C6**:
- Automated RX validation achieves 75% pass rate (3/4 test patterns)
- For full validation, use ESP32-S3 (has RMT DMA support) or external logic analyzer

## Troubleshooting

### LEDs Don't Light Up

1. **Check connections**: Verify TX pin is correctly wired to LED strip data input
2. **Power supply**: Ensure adequate power for LED count (5V, ~60mA per LED at full white)
3. **Pin assignments**: Verify GPIO pin supports UART TX function
4. **Driver selection**: Confirm the strip names `fl::Bus::UART`

### Wrong Colors

1. **Color order**: Try different color orders (GRB, RGB, BGR) in `addLeds<>()`
2. **Check LED type**: Verify your LEDs are WS2812/compatible
3. **Voltage levels**: Ensure 5V data signal (use level shifter if needed)

### Flickering or Glitches

1. **Power supply**: Check for voltage drops under load
2. **Data line quality**: Keep data lines short, use proper wiring
3. **Interference**: Separate data lines from power lines
4. **Ground connection**: Ensure common ground between ESP32 and LED strip

## Testing and Mock Support

### Mock Peripheral Architecture

```
ChannelEngineUART (High-level logic)
      │
      └──► IUartPeripheral (Virtual interface)
                  │
          ┌───────┴────────┐
          │                │
   UartPeripheralEsp   UartPeripheralMock
   (Real hardware)     (Unit testing)
```

### Key Interfaces

**`IUartPeripheral`** - Virtual interface defining all hardware operations:
- `initialize(config)` - Configure UART with a `UartPeripheralConfig`
- `deinitialize()` - Release UART resources
- `writeBytes(data, length)` - Queue bytes for UART transmission
- `waitTxDone(timeout_ms)` - Block until transmission complete
- `isBusy()` - Check if transmission in progress
- `isInitialized()` - Check if peripheral configured

**`UartPeripheralEsp`** - Real hardware implementation (thin wrapper over the ESP-IDF UART driver).

**`UartPeripheralMock`** - Host mock (`platforms/shared/mock/esp/32/drivers/uart_peripheral_mock.h`) that captures the transmitted bytes.

### Writing Unit Tests

```cpp
#include "test.h"
#include "fl/channels/data.h"
#include "platforms/esp/32/drivers/uart/channel_driver_uart.h"
#include "platforms/shared/mock/esp/32/drivers/uart_peripheral_mock.h"

auto mock = fl::make_shared<fl::UartPeripheralMock>();
fl::ChannelEngineUART driver(mock);  // initializes the mock on first show()

// channelData: an fl::ChannelDataPtr with a clockless timing and LED bytes
driver.enqueue(channelData);
driver.show();
while (driver.poll() != fl::IChannelDriver::DriverState::READY) {
    mock->forceTransmissionComplete();
}

fl::vector<fl::u8> bytes = mock->getCapturedBytes();
```

### Mock Features

- `getCapturedBytes()`, `getCapturedByteCount()`, `resetCapturedData()`
- `getWaveformWithFraming()`, `verifyStartStopBits()`
- `setTransmissionDelay(us)`, `forceTransmissionComplete()`
- `setVirtualTimeMode(bool)`, `advanceTime(us)`, `pumpTime(us)`
- `getConfig()`, `reset()`

See `tests/unit/platforms/esp/32/drivers/uart/channel_driver_uart.cpp` for the tests.

## Further Reading

- **WS2812 Datasheet**: Detailed timing specifications
- **ESP-IDF UART Driver**: https://docs.espressif.com/projects/esp-idf/en/latest/esp32/api-reference/peripherals/uart.html
- **FastLED Documentation**: https://fastled.io

## License

This code is part of the FastLED library and is licensed under the MIT License.
