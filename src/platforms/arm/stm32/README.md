# FastLED Platform: STM32

STM32 family support (e.g., F1, F2, F4, G0, H7, U5 series).

## Supported Cores

FastLED supports multiple STM32 Arduino cores:

1. **STM32duino** (Official STMicroelectronics core): Defines `STM32F1xx`, `STM32F4`, etc.
2. **Roger Clark STM32** (STM32F103C and similar): Defines `__STM32F1__`
3. **Older STM32duino/Arduino_STM32**: Defines `STM32F1`, `STM32F4`
4. **Particle** (STM32F10X_MD, STM32F2XX): For Particle boards

## Files (quick pass)
- `fastled_arm_stm32.h`: Aggregator; includes pin and clockless.
- `fastpin_arm_stm32.h` and `pins/`: Pin helpers and per-family/board pin maps (see `pins/README.md`).
- `clockless_arm_stm32.h`: Clockless driver for STM32.
- `armpin.h`: Generic ARM pin template utilities.
- `cm3_regs.h`: Tier-3 legacy libmaple/Roger Clark fallback for cores without CMSIS. Existing vendor CMSIS definitions take precedence, including CMSIS 6 on the Zephyr-based Uno Q. Comparator member names avoid STM32 HAL macros; the clockless driver uses CMSIS 6 `DCB` or older `CoreDebug` to enable tracing.
- `led_sysdefs_arm_stm32.h`: System defines for STM32.

Notes:
- Pin map selection is handled by the dispatcher in `pins/`.
 - Many STM32 Arduino cores map `pinMode` to HAL; direct register variants in `fastpin_*` may differ across series.
- Roger Clark's core requires special handling for ARM detection and placement new operator (handled automatically).

## SPI Hardware Manager

`drivers/spi_hw_manager_stm32.cpp.hpp` defines `fl::platforms::initSpiHardware()`, which registers the multi-lane SPI drivers (`SpiHw2`, `SpiHw4`, `SpiHw8`; two buses each). The driver files are compiled before the manager by `drivers/_build.cpp.hpp`. STM32 registers no `SpiHw1`.

The manager registers the widest drivers first:

```cpp
detail::addSpiHw8IfPossible();
detail::addSpiHw4IfPossible();
detail::addSpiHw2IfPossible();
```

### Capability Macros

Defined in `stm32_capabilities.h`:

- `FL_STM32_HAS_SPI_HW_2`, `FL_STM32_HAS_SPI_HW_4`, `FL_STM32_HAS_SPI_HW_8`: set only for stream-based DMA builds, and never under the Mbed framework
- `FASTLED_STM32_DMA_STREAM_BASED`: F2, F4, F7, H7, L4
- `FASTLED_STM32_DMA_CHANNEL_BASED`: F1, G0, G4
- `FASTLED_STM32_DMA_GPDMA_BASED`: U5

### Hardware Implementation

The drivers generate the clock with a timer in PWM mode and move data to GPIO with DMA streams. `SpiHw2` selects TIM2 to TIM5 by bus number.

### Platform Support

| STM32 Family | SpiHw2 | SpiHw4 | SpiHw8 |
|--------------|--------|--------|--------|
| F2, F4, F7, H7, L4 | ✅ | registered only | registered only |
| F1, G0, G4, U5 | ❌ | ❌ | ❌ |
| Any family on Mbed | ❌ | ❌ | ❌ |

**Current limitation:** `SpiHw4` and `SpiHw8` instances are registered, but their `begin()` returns `false` ("Timer/DMA initialization not yet implemented"). Only `SpiHw2` has a hardware implementation.

### Lazy Initialization

Hardware is only registered on first access to `SpiHwN::getAll()`.

## RGBW Support

STM32 platforms now support RGBW (4-channel) LED strips like SK6812.

### Features
- **WS2812 RGBW (SK6812)**: Uses the same timing as WS2812 RGB, just 4 bytes per LED instead of 3
- **Automatic detection**: RGBW mode is detected automatically based on strip configuration
- **Mixed RGB/RGBW**: Different strips in the same application can use RGB or RGBW independently
- **Color conversion**: Full RGBW color conversion and white channel management

### Memory Usage
- RGB mode: 3 bytes per LED
- RGBW mode: 4 bytes per LED

### Implementation
The clockless driver (`clockless_arm_stm32.h`) automatically detects RGBW mode and processes 4 bytes per pixel when needed, using the same precise timing as RGB mode.

### Slim-bridge clockless path (#4594)
`ClocklessController` is a `fl::SlimBridgeController`: `addLeds<>()` encodes pixels (colour order, scale, dither, RGBW) into a `ChannelData` buffer and hands it to a per-pin `ClocklessStm32Driver` (`IChannelDriver`). The driver wraps the cycle-counted bit-bang cores (M0 asm core from `m0clockless.h`; DWT/CYCCNT loop on Cortex-M3/M4/M7, which now emits `8 + XTRA0` bits per byte so the `XTRA0` template argument is honored) and registers itself lazily with `ChannelManager::registry()` the first time a controller is constructed. Each pin/timing/wait/`XTRA0` specialization gets its own driver named `STM32_CLOCKLESS_P<pin>_T<t1>_<t2>_<t3>_R<reset>_W<wait>_X<xtra0>`, so two controllers on the same pin with different timings never share a driver. With `FASTLED_ALLOW_INTERRUPTS=1`, the interrupt window opens between 3-byte groups. Arduino GIGA uses its own `platforms/arm/giga/clockless_arm_giga.h` and stays on the legacy path.

## Optional feature defines

- **`FASTLED_ALLOW_INTERRUPTS`**: Default `0`. Clockless timing on STM32 typically runs with interrupts off for stability.
- **`FASTLED_ACCURATE_CLOCK`**: Enabled automatically when interrupts are allowed to keep timing math correct.
- **`FASTLED_USE_PROGMEM`**: Default `0` (flat memory model / memory‑mapped flash).
- **`FASTLED_NO_PINMAP`**: Defined to indicate no PROGMEM‑backed pin maps are used on this platform.
- **`FASTLED_NEEDS_YIELD`**: Defined to signal scheduling/yield points might be required in some cores.

Place defines before including `FastLED.h`.
