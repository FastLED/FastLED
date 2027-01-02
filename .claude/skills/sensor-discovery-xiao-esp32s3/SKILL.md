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

## Sea Shell wiring case, 2026-12-30

Run this offline from the project root. These pins describe the recorded
installation only. The fixture contains settled counts from a single
diagnostic boot, with source and polarity decoded from its fixed schedule.
Each 400 ms window discarded 100 ms before 150 snapshots at 2 ms intervals.
The 58 windows include both unbiased bookends. No unexpected reset occurred.

```sh
pins=D0,D1,D4,D5,D8,D9,D10
uv run python -m ci.sensor_discovery preflight --device sea-shell --allow "$pins" --bias "$pins" ci/tests/fixtures/sea_shell_pulls.jsonl
```

Expect exit **1** and 8,700 snapshots. Use the [shared interpretation](../sensor-discovery/pin-preflight.md).

| Pins | Observation and action |
|---|---|
| D0/GPIO1 and D1/GPIO2 | Both followed either pull in 2,400 paired readings. Keep both inputs only. Inspect adjacent pads and harness for shared wiring or a solder bridge. |
| D5/GPIO6 | Low even under weak pull-up. Check sensor idle drive and ground continuity separately. |
| D10/GPIO9 | Variable. After restoration, two 1.824 s pulses occurred without pulls. Try controlled PIR trials before assigning a role. |
| D4/GPIO5, D8/GPIO7, D9/GPIO8 | Followed their own pulls. D9 also showed brief background spikes outside the settled measurements. |

Retest after repair against a new capture. Preserve this fixture as a
regression case. Never generalize the suspected bridge to other XIAO boards.

## Installed light observations

The LED sketch used D3/GPIO4 and expected PIR on D8/GPIO7. In the archived
test D8 followed weak bias, D9 showed background noise, D5/GPIO6 stayed
low and D10/GPIO9 changed. Record these as candidates only. No automatic
assignment should follow from this record.

## Optional ESP32 storage

Copy `sensor_rpc.h`, `xiao_esp32s3.h` and `xiao_esp32s3.cpp` from
`ci/sensor_boards/` into the application's source directory. Compile the
`.cpp` once and include `xiao_esp32s3.h` from the code that owns the
trusted Remote connection. For a bench fixture where GPIO5 and
GPIO7 are already configured as inputs, the binding is

```cpp
sensor_rpc::XiaoEsp32s3 board{"bench", (1u << 5) | (1u << 7)};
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
