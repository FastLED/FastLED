# Check input coupling before identifying sensors

Use the [shared safety and recovery checks](SKILL.md) first. This is an
offline analyzer. It consumes settled counts from a reviewed diagnostic or
an equivalent existing RPC capture. A read-only sensorRead call cannot
change bias. Never add an arbitrary GPIO write endpoint for this check.

## Capture

1. Verify the device and boot. Separate passive inputs (`--allow`) from the
   subset safe for both weak pulls (`--bias`). Exclude occupied buses,
   outputs, reserved pins and unknown interfaces. If fewer than two pins
   tolerate both pulls, record the limitation and keep observing passively.
2. With all test pulls released, record one settled window. In connector
   order, test each approved source up then down. Release it before changing
   sources. Repeat four sweeps total, reversing polarity order each sweep.
   Keep every other test input unbiased. Finish with one released window.
3. Use timers. Discard settling time appropriate for the circuit, then count
   HIGH samples on every observed input at each tick. Keep OTA responsive.
   On reset, control loss, update, GPIO error or unstable supply, release
   pulls and abort. Discard the run. Do not silently resume across boots.

Write one JSONL row per completed window in acquisition order. Use device
uptime in ms at window start. Each high count is between zero and total.
Use an empty source and pull `off` for the first and last windows.

```json
{"device":"bench","boot":"b1","ms":400,"source":"D4","pull":"up","total":150,"high":{"D4":150,"D8":0}}
```

Run `uv run python -m ci.sensor_discovery preflight --device bench --allow D4,D8 --bias D4,D8 pulls.jsonl`.
See [Sea Shell](../sensor-discovery-xiao-esp32s3/SKILL.md) for a complete capture.

## Decide what to isolate

- **Exit 2** rejects malformed or incomplete evidence. Check the boot,
  allowlist, counts and schedule. Never fill gaps with invented samples.
- **Exit 1** requires review. A source and follower must both track every
  settled sample in both polarities across all four sweeps. Reverse tracking
  as well gives `coupled`. A single direction gives `one_way` in source,
  follower order. Check for shared nets, peripherals or a solder bridge.
  A held line may be an idle sensor, load or rail connection.
- Keep all `hold` pins as inputs and out of role assignments until explained.
  With all power disconnected, inspect and measure continuity between suspect
  pads and through the harness. Isolate attached devices to locate the path.
  Never try opposing output levels to reproduce a crash.
- `variable` covers inconsistent self-pulls and unexplained changes while
  released, including mixed windows during another pin's test. Expected
  follower transitions are excluded. `passive_only` needs separate evidence. Check for pulses
  with pulls released. Follow up with controlled stimuli on safe inputs.
- **Exit 0** means no repeatable anomaly was detected in the tested set.
  Intermittent bridges, connections to excluded pads and an open sensor
  wire can escape this test. Inspect suspicious traces even after exit 0.
