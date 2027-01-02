---
type: concept
title: gpio_set_direction disconnects a peripheral from its pin
description: On classic ESP32, enabling a pin's output with gpio_set_direction() routes the pin back to plain GPIO, so RMT transmits into nothing. Change only the input or output enable bit.
sources: ["a7e8e1bb0"]
status: active
---

# gpio_set_direction disconnects a peripheral from its pin

## The trap

For a loopback test on one pin you want RMT to drive the pin and also read it.
`gpio_set_direction(pin, GPIO_MODE_INPUT_OUTPUT)` looks right, but enabling the
output this way also reconnects the pin to the ordinary GPIO output signal. The
RMT signal is disconnected. No call returns an error.

## How it showed up

Commit a7e8e1bb0 restored the legacy RMT4 transmit and receive paths and used the
enable-bit calls below in both. The problem and the loopback result on a board are
recorded in the "restore the legacy RMT backend" part of
[ESP32_FLASH_REMAINDER_4870.md](../ESP32_FLASH_REMAINDER_4870.md).

## What to do instead

1. To add input to a pin that a peripheral drives, set only the input enable:
   `PIN_INPUT_ENABLE(GPIO_PIN_MUX_REG[pin])`.
2. To keep the output on when the receiver setup turned it off, use
   `gpio_ll_output_enable(&GPIO, pin)`.
3. If you must call `gpio_set_direction()`, call it before you route the
   peripheral to the pin. The ESP32 I2S driver does this in
   `i2s_peripheral_esp32dev_esp.cpp.hpp`.
4. Prove the result with loopback bytes, not with return codes.

## Checks

- `src/platforms/esp/32/drivers/rmt/rmt_4/rmt4_peripheral_esp.cpp.hpp`: the
  comment above `PIN_INPUT_ENABLE`.
- `src/platforms/esp/32/drivers/rmt_rx/rmt_rx_4/rmt_rx_channel_4.cpp.hpp`: the
  `io_loop_back` block. Before ESP-IDF 4.0 it still uses `gpio_set_direction()`.
- The finding is for the RMT4 drivers. Other chips and newer ESP-IDF versions
  were not checked.
