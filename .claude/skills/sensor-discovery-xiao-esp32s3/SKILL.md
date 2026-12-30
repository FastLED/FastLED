---
name: sensor-discovery-xiao-esp32s3
description: Seeed XIAO ESP32-S3 wiring evidence, exclusions and NVS adapter for sensor-discovery. Check these caveats before inspecting a populated XIAO S3.
---

# Seeed XIAO ESP32-S3

Use [sensor-discovery](../sensor-discovery/SKILL.md) for the authorization
record, RPC survey, passive measurements, trial design, OTA recovery and
restoration. This page only adds board and installation constraints.

## Check the exact variant

Use `ci/sensor_boards/xiao_esp32s3.py` for connector labels and raw GPIO
numbers. Compare it to the installed Arduino variant's `pins_arduino.h`.
Do not reuse the mapping for a XIAO C3, C6, or an expansion board. Check
occupied camera, SD, microphone and other accessory routes separately.
The code profile excludes D2 (strap), D6/D7 (UART) and D3 (this fixture's
LED output). D4/D5 can carry I²C and D8/D9/D10 can carry SPI. Exclude any
active bus. An eligible number is never permission to enable the pad.

## Installed light observations

The LED sketch used D3/GPIO4 and expected PIR on D8/GPIO7. In the archived
test D8 followed weak bias, D9 showed background noise, D5/GPIO6 stayed
low and D10/GPIO9 changed. Record these as candidates only. No automatic
assignment should follow from this record.

## Optional ESP32 storage

Include `ci/sensor_boards/xiao_esp32s3.h` from an application with an
existing trusted Remote connection. For a bench fixture where GPIO1 and
GPIO2 are already configured as inputs, the binding is

```cpp
sensor_rpc::XiaoEsp32s3 board{"bench", (1u << 1) | (1u << 2)};
sensor_rpc::bind(remote, board);
```

Only pass a third argument of `true` for authorized settings writes.
The mask is raw GPIO. A disabled input buffer can read zero. The adapter
never initializes or erases NVS. Reserve namespace `fl_sensor`, key
`config` in initialized default NVS. At startup load into an empty
`fl::string text`, require `board.load(text)` and nonempty text, then
parse with `fl::json::parse(text)` and require `sensor_rpc::valid(board, cfg)`
before use. Keep safe defaults and OTA alive on any failure. Storage
alone does not change the application's pin routing. Preserve this
namespace across deployments and revalidate after rewiring.

If rewiring invalidates a stored pin, the read fails and the survey stops
before saving. Keep safe defaults. With explicit repair authority, use
the trusted application to read and archive the raw record with
`board.load(text)`. Validate the replacement against the new mask.
Send a single `sensorConfigSave` with the verified device and settings
through the trusted RPC client, then check `sensorConfigGet` and the next
boot. Stop on storage errors. Never widen the mask or erase NVS to make
the survey pass.
