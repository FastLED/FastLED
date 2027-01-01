# FastLED Platform: shared

Common, platform‑agnostic components used by multiple targets (data export, UI, SPI drivers).

## Subdirectories
- `active_strip_data/`: Zero‑copy strip data export and screenmap tracking across frames. See `active_strip_data.h` for `ActiveStripData` manager and JSON helpers.
- `ui/`: JSON‑driven UI system. `ui/json/` contains `JsonUiManager`, components (Slider, Button, Checkbox, Dropdown, NumberField, Audio, Title, Description), and integration guide (`readme.md`).

## Multi-Lane SPI Support

Shared platform code includes multi-lane SPI transposer infrastructure supporting 1/2/4/8/16 parallel data lanes:

### Unified SPI Transposer (spi_transposer.*)
Bit-interleaving for parallel SPI widths. The `SPITransposer` class (defined in `fl/math/transposition.h`, included by `spi_transposer.h`) turns per-lane pixel data into one interleaved output buffer.

**Methods:** `transpose2()`, `transpose4()`, `transpose8()`, `transpose16()`. Each takes the lanes as `fl::optional<SPITransposer::LaneData>`, an output span and an optional error pointer.

### SPI Hardware Interfaces
Platform-independent SPI configuration APIs organized by lane count:

**Interfaces:**
- `spi_hw_1.h` - Single-lane SPI (`SpiHw1`)
- `spi_hw_2.h` - Dual-lane SPI (`SpiHw2`)
- `spi_hw_4.h` - 4-lane SPI (`SpiHw4`)
- `spi_hw_8.h` - 8-lane SPI (`SpiHw8`)
- `spi_hw_16.h` - 16-lane SPI (`SpiHw16`)

**Example Configuration** (`SpiHw8::Config`, abridged):
```cpp
fl::SpiHw8::Config config;
config.bus_num = 0;
config.clock_speed_hz = 20000000;
config.clock_pin = 18;
config.data0_pin = 0;  // ... through data7_pin; -1 means unused
```

**Configuration supports:**
- Explicit lane count per interface (no ambiguity)
- Clock pin assignment
- Hardware vs software fallback selection
- Per-platform capabilities detection

### Hardware vs Software
- **Hardware**: which `SpiHwN` interfaces exist depends on the platform; see the capability matrix in [`../readme.md`](../readme.md)
- **Software SPI** (bitbang ISR/blocking): see below

See platform-specific READMEs for implementation details:
- `src/platforms/esp/32/README.md` - ESP32 SPI output
- `src/platforms/shared/spi_bitbang/README.md` - Software multi-width SPI

## Behavior and integration
- `ActiveStripData` listens to `EngineEvents` to clear and publish per‑frame data; exposes legacy and new JSON creators (`infoJsonString()`, `infoJsonStringNew()`) and a parsing helper, plus screenmap updates.
- The UI system uses weak pointers for safe component lifecycle, and a manager that batches outbound JSON and applies inbound updates on frame boundaries.

## Example export flow (frame lifecycle)

1. At the start of a frame, `ActiveStripData::onBeginFrame()` clears the previous frame's pixel data.
2. During `show()`, the platform driver records each strip with `ActiveStripData::Instance().update(...)`.
3. The platform bridge pulls JSON or raw buffers (depending on target) and forwards them to the UI/consumer.
4. After UI updates arrive, `JsonUiManager::onEndFrame()` applies any pending control changes.

Bridge stub outline:

```cpp
// Pseudocode for a host bridge loop
void pump(fl::JsonUiManager &ui) {  // the bridge owns the manager
    fl::string json = fl::ActiveStripData::Instance().infoJsonString();
    platform_send_json(json.c_str());
    if (const char *incoming = platform_recv_ui_json()) {
        ui.updateUiComponents(incoming);
    }
}
```
