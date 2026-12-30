---
name: sensor-discovery
description: Identify unknown installed sensor inputs such as motion detectors and IR receivers. Check coupled or stuck pins before trials, plan safe GPIO observations, check OTA and JSON-RPC capabilities, collect UDP samples as JSONL and replay controlled trials.
---

# Discover installed sensor inputs

Use this workflow when the board already has peripherals attached. The passive
collector validates received evidence. The RPC survey sends read requests
and writes settings only with an explicit save. Neither configures GPIO. **Firmware must enforce the same restrictions
before touching a pad.** A host filter cannot make an unsafe image safe.

## 1. Record the boundary once

Keep a short session record of the target, installed image, recovery route,
permitted actions, transport, exclusions and outstanding evidence. Start with
existing read-only outputs. Separate requests for physical evidence from
permission to change the device. Follow the repository's sketch-editing rule.
If deployment is required, ask explicitly for both diagnostic deployment and
restoration on this target. Once the developer approves those steps, apply
that grant within its stated scope. No special phrase is required. A different
sketch, different target, publication or an expanded hardware risk requires
its own authority. Never infer flash approval from a generic testing request.

## 2. Check the inexpensive things first

1. Match the board revision and variant header to the installation. Inspect
   the last build flags and schematic. Record configured functions separately
   from observed behavior. Check power stability and signal voltage compatibility
   before sampling. If either is uncertain, stop for physical verification.
2. For USB data use `uv run fbuild port scan`. If the operator says power-only,
   skip serial entirely. For Link use `uv run fbuild link list` to verify the
   intended pairing. A pairing or old IP alone cannot establish reachability.
   Look for live telemetry, increasing uptime and a stable boot ID. A missing
   ping or setup SSID alone cannot establish that the controller is off.
3. Start offline from the project root. The first command authorizes no pads.
   This profile is specific to the XIAO ESP32-S3 installation. Stop on any
   different variant until a reviewed mapping and exclusions are available.

```sh
uv run python -m ci.sensor_discovery plan --device bench
uv run python -m ci.sensor_discovery plan --device bench --allow D5,D8,D10
```

Consult the [XIAO ESP32-S3 caveats](../sensor-discovery-xiao-esp32s3/SKILL.md)
and its matching code in `ci/sensor_boards/xiao_esp32s3.py`. For a new
board add a reviewed variant map, exclusions, an adapter and parity tests.
Wire the selected profile into both tools before use. Keep board hazards
and dated installation evidence in the linked sub-skill. Keep shared
procedures here. Update evidence after a controlled test and record which
wiring revision it covers.

Exclude additional occupied buses, outputs and driven nets locally
by leaving them off the allowlist. Never probe power, reset, strapping,
flash, PSRAM, USB or unknown pads. Verify alternate functions and onboard
connections, including I²C and SPI. Observe only verified input-compatible
signals. Keep disconnected loads disconnected. **Do not use
`findConnectedPins` on installed sensors.** Its jumper test drives pins.

## 3. Establish control and recovery

Prefer changing Python between trials. Reuse the installed RPC methods
to keep analysis and history off the MCU and avoid another OTA cycle.
For an existing serial RPC sketch run the first command once. Use the
second for repeated level snapshots when the board advertises sensorRead.

```sh
uv run python -m ci.sensor_rpc --port "$PORT"
uv run python -m ci.sensor_rpc --port "$PORT" --device bench --samples 25 --interval-ms 200
```

Inspect advertised methods, uptime, configured pins, status and memory
where available. Level polling can miss short pulses. Use device-side
edge counts and the UDP collector below for burst measurements. For a
trusted network RPC connection pass an async call(method, params) that
returns the matched result object to `ci.sensor_rpc.survey`. Enforce a
timeout and a single attempt per call. Never accept UDP telemetry as commands.

- On firmware with an existing RPC transport, discover methods first.
  On serial, `ci.rpc_client.RpcClient` uses the fbuild-backed interface by
  default. Its `send` method correlates response IDs. Within an already
  connected client, use `await client.send("rpc.discover", None, timeout=2, retries=1)`.
  Only when advertised, query `ping` twice with the same bounds and compare
  uptime, reset reason and frame progress. `getPins` reports configured
  TX/RX defaults on supported AutoResearch builds. Check actual method
  signatures in `examples/AutoResearch/AutoResearchRemotePinMethods.cpp`.
  Do not issue arbitrary writes. Stop on timeout, unexpected identity or reset.
- Link delivers images. It does not provide a remote serial console or
  automatically expose JSON-RPC. Use network RPC only through an existing
  authorized transport with validated request IDs and bounded timeouts.
  For power-only USB, use a telemetry-only diagnostic if authorized. An
  existing local trace can be replayed without changing firmware.
- Before any authorized OTA test, preserve the known-good image, record its
  SHA-256, environment, target and partition layout, and verify the copy.
  Keep the original build directory separate. Follow the sketch-editing
  autonomous-installations guide. Preserve the paired Wi-Fi settings, Link
  identity and recovery portal. Service the update loop even during sampling.
  Keep the pin plan fixed in the reviewed firmware. Never accept GPIO
  commands from telemetry.
- With explicit approval, deploy the separately built image via
  `uv run fbuild deploy "$DIAGNOSTIC" -e "$ENV" --skip-build --ota "$TARGET"`.
  Require Link's post-reboot image confirmation and stable samples before
  stimulation. On a timeout, stop, check power and reachability, determine
  which image is running and wait for the offer to expire. Never power-cycle
  during an active update or assume a timeout means no change. Retry only
  after resolving the cause and verifying a recovery route.

## 4. Check wiring before sensor trials

After warmup, record a quiet passive baseline with all candidate inputs
observed together. Check the [pin preflight](pin-preflight.md) before
motion, range, sound, IR or LED trials and after any wiring change. Two
inputs can be quiet at idle yet electrically connected. A simultaneous
pull on every input hides that fault.

Only on separately reviewed weak-pull-safe inputs, change one internal pull
at a time and observe all inputs. Keep output drivers off. Release pulls on
exit or control loss. If unsupported or unsafe, mark the check **untested**,
stay passive and seek physical evidence. Never interpret missing coverage
as independent wiring. Quarantine coupled or held lines pending inspection.
Record unresolved pins and exclude them from role assignments and saves.
The replay command evaluates evidence offline and cannot enforce a device
mask. See the [real Sea Shell case](../sensor-discovery-xiao-esp32s3/SKILL.md).

## 5. Collect one observation at a time

Use a fresh capture with pulls released. Never count preflight transitions
as sensor events. The v1 up/down windows below lack an individual source
and cannot establish independence between pins.

Use one UTF-8 JSON object per UDP datagram. The receiver stores each accepted
object as a JSONL line. This is the v1 wire format for a compatible sender.

```json
{"v":1,"device":"bench","boot":"a","seq":0,"ms":500,"phase":"baseline","pins":{"6":[0,0,0,0],"7":[0,0,0,0],"9":[0,0,0,0]}}
```

- Use a fresh boot ID per boot. Device and boot identifiers contain 1–48
  ASCII letters, digits, underscores or hyphens. Sequence and uptime in ms
  increase strictly. Start a new capture before unsigned 32-bit wrap.
- Keys are decimal GPIO numbers matching the entire reviewed set. Each
  vector holds the final digital level, edge count, shortest and longest
  completed pulse widths in microseconds for this window. Use unsigned
  32-bit integers and zero widths if unavailable. A sampled pulse may be
  shorter than the poll interval. Never infer the raw IR carrier frequency.
- Phases are `baseline`, `up`, `down`, `pir` or `ir`. Only stimulus phases
  require an extra positive integer `trial`. Mark those windows using
  actual controlled events, never the observed waveform itself.
- The listener defaults to loopback. On a trusted LAN set `--bind` to the
  selected local address and `--source` to the confirmed sender. Address
  filtering is not authentication. Use verified device identity and an
  isolated network. Omit secrets from packets and logs.

Run a reproducible loopback example with a fresh output path. Start the
first command in one terminal, then run the second within two seconds in
another. These three example pins are only for this offline exercise.

```sh
uv run python -m ci.sensor_discovery collect --source 127.0.0.1 --device bench --allow D5,D8,D10 --bias D5,D8,D10 --output samples.jsonl --seconds 4
```

```sh
uv run python - <<'PY'
import json, socket
with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
    for i, phase in enumerate(["baseline", "up", "down", "up", "down"]):
        low = [0, 0, 0, 0]
        pins = {"6": low, "7": [int(phase == "up"), 0, 0, 0], "9": low}
        row = dict(v=1, device="bench", boot="a", seq=i, ms=i*500, phase=phase, pins=pins)
        s.sendto(json.dumps(row).encode(), ("127.0.0.1", 41939))
PY
uv run python -m ci.sensor_discovery replay --device bench --allow D5,D8,D10 --bias D5,D8,D10 samples.jsonl
```

The output should show D5 and D10 as candidates. D8 follows the bias.
Omit `--bias` for passive runs. The receiver limits each packet to 1200
bytes, runs to 600 seconds and processes at most 10,000 packets. It rejects
unexpected, malformed, duplicate and reordered data. Sequence gaps inhibit
role correlation. A new boot, regressing clock with advancing sequence,
wrong device or five seconds without fresh readings stops collection.
Discard interrupted trials. Silence is inconclusive.

## 6. Verify a sensor with light

For every sensor trial, pair raw measurements with immediate local feedback
when an authorized indicator is available. Follow the
[visual verification procedure](visual-verification.md) for the independent
strip test, timer-based rendering, PIR, range and sound controls, and optional
network feedback. Keep the receiver running. A visible response confirms
the feedback path. Only controlled trials establish the sensor's role.

## 7. Challenge hypotheses and restore

Repeat each stimulus separately at least twice with distinct trial IDs.
Precede each trial with a fresh quiet baseline at the same configuration.
Walk across the PIR with the remote idle, allow the sensor to settle, then
operate the IR remote without crossing the PIR field. For a reflective
sensor use its documented target movement instead and interpret manually.
PIR correlation looks for a changed sampled level. IR correlation looks
for a train of at least four edges with measured widths. These heuristics
require quiet controls and a unique responder. Even a differently shaped
response to the other stimulus disqualifies a match. Review raw timestamps and
counterexamples. A held level could be a passive load. Following both
pulls suggests floating or high impedance. Neither proves wiring.

Stop on control loss, unexpected resets or unstable power. Once stable and
authorized, verify the original artifact digest again, then restore with
`uv run fbuild deploy "$ORIGINAL" -e "$ENV" --skip-build --ota "$TARGET"`.
Require post-boot confirmation for that artifact and verify normal behavior.
If unavailable, report the last verified image, preserve recovery material
and arrange physical recovery under the operator's transport constraints.

## 8. Save only verified roles

Recheck the wiring report and the current device mask before saving.
For supported applications bind `ci/sensor_boards/sensor_rpc.h` once.
Storage is opt-in. Only after independent confirmation of both roles
and authority to persist them, prepare a local settings file with raw
GPIO numbers. An unrelated, independently verified bench might use
`{"v":1,"pir":6,"ir":9,"intervalMs":500}`. Save on a trusted connection.

```sh
uv run python -m ci.sensor_rpc --port "$PORT" --device bench --save verified.json
```

Keep the previous settings. Check the returned settings and confirm them
again after the next boot. An uncertain write requires a fresh read.
Never store samples, credentials or candidate assignments in flash.

## Retrospective and historical replay

The installation originally reported D8 in configuration. The first
read-only choice protected the working light. Asking for connectivity and
the ability to replace the firmware addressed different risks. Once the
operator clarified that the extended cable supplied power only, further
serial retries had little value. Broad discretion did not identify the
permitted upload. The explicit session grant covered diagnostic OTA and
restoration. Repeating the same prompt or demanding a particular word
added delay. Requests for a stable power source and timed physical stimulus
instead supplied observations the software could not obtain on its own.

The initial OTA timed out. A later attempt confirmed the image after reboot.
The diagnostic sent plain text UDP. The host logged JSON arrays. It used
neither RPC nor the new v1 sender. Replay that specific historical layout
with the recorded source IP and one-based bias boot number.

```sh
uv run python -m ci.sensor_discovery legacy --source "$SOURCE" --bias-boot 2 "$TRACE"
```

Each row contains host epoch seconds, source IP, uptime ms and eleven pin
vectors ordered D0 through D10. Uptime regression splits boots. The tagged
boot alternates 10-second weak up/down windows for 60 seconds and then stays
up. Only use this adapter for that schedule. The 1,088 reports span 241 passive samples and
847 samples on the second boot. Replaying 107 redacted second-boot samples over loopback UDP gave the
same candidate set. The loopback test uses ten consecutive windows from
that replay in `ci/tests/fixtures/xiao_sensor_bias.jsonl`. The original
archive lacks sequence IDs and controlled trial labels. D9 produced baseline noise. D8 followed bias.
D5 stayed low and D10 changed intermittently. Both D5 and D10 resisted pulls.
Their roles remain hypotheses until repeated controlled evidence exists.
