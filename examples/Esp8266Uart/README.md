# ESP8266 UART Driver Example

This example demonstrates the **opt-in UART-based WS2812 driver** for ESP8266, which provides improved stability under Wi-Fi load compared to the default bit-bang driver.

## Overview

The ESP8266's single-core architecture and frequent NMI/RTOS interrupts can disrupt bit-bang timing loops, especially when Wi-Fi is active. This UART driver solves this problem by using the hardware UART1 peripheral to generate precise LED timing automatically.

## How It Works

The driver runs UART1 at 3.2 Mbaud, 6N1, with TX inverted, so each UART frame is 8 slots of 312.5 ns (the start and stop bits included):
- Each LED bit takes 4 slots (1.25 µs total)
- "0" bit: `1000` on the wire (about 0.31 µs high, 0.94 µs low)
- "1" bit: `1110` on the wire (about 0.94 µs high, 0.31 µs low)
- Two LED bits are packed into each UART byte using a lookup table

## Usage

### Select the UART driver (no define needed)

`FASTLED_ESP8266_UART` is **retired (#4944).** The driver is selected by
template and the header is always available, so no define is required.

**Option 1: Legacy controller type**
```cpp
#include <FastLED.h>

CRGB leds[NUM_LEDS];

void setup() {
    FastLED.addLeds<fl::UARTController_ESP8266, GRB>(leds, NUM_LEDS);
}
```

**Option 2: Channel API (`Bus::UART`)**
```cpp
#include <FastLED.h>

CRGB leds[NUM_LEDS];

void setup() {
    fl::ClocklessChipset clockless(DATA_PIN, fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>());
    fl::ChannelConfigOf<fl::ClocklessChipset> cfg{
        clockless, fl::span<CRGB>(leds, NUM_LEDS), GRB};
    FastLED.add<fl::Bus::UART, fl::ClocklessChipset>(cfg);
}
```
Selecting `Bus::UART` this way keeps the driver's translation unit; a sketch
that never names it links no UART-driver symbols.

## Advantages

✅ **Hardware timing** - UART peripheral shifts bits automatically
✅ **Wi-Fi stable** - No NMI interrupt timing issues
✅ **Precise timing** - Maintains ±150ns WS2812 tolerance

## Trade-offs

⚠️ **Blocking** - `show()` returns only after the frame has been written to the UART
⚠️ **Single pin only** - GPIO2 (UART1 TX-only on ESP8266)
⚠️ **No parallel output** - Not compatible with multi-strip modes

## Pin Assignment

- **GPIO2** - UART1 TX (the only usable pin for this driver)
- This is the same as D4 on NodeMCU boards

## Configuration

You can optionally configure the baud rate and reset time:

```cpp
fl::UARTController_ESP8266<GRB> controller;
controller.setBaud(3200000);      // Default: 3.2 Mbps
controller.setResetTimeUs(300);   // Default: 300 µs (WS2812 requires >= 50 µs)
FastLED.addLeds(&controller, leds, NUM_LEDS);
```

## Performance

- **Frame rate**: transmission alone limits it to about 100 FPS at 300 LEDs and 33 FPS at 1000 LEDs
- **Latency**: about 9.3 ms for 300 LEDs (300 x 24 bits x 1.25 µs, plus the 300 µs latch)
- **Memory overhead**: no per-LED encode buffer; bytes are encoded as they are sent

## When to Use This Driver

Use the UART driver when:
- You're experiencing LED flickering with Wi-Fi enabled
- Your application needs reliable Wi-Fi + LED operation
- You only need a single LED strip

Stick with the default bit-bang driver when:
- You need multiple parallel LED strips
- Wi-Fi is not in use
- You need pins other than GPIO2

## Credits

This implementation is based on the proven technique from the NeoPixelBus library, adapted to work seamlessly with FastLED's API and features.
