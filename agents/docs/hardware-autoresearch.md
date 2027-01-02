# Hardware AutoResearch

## 🚨 Port-scan BEFORE claiming a board is "not attached" (REQUIRED)

**Never state "board X is not attached" / "static-verified only, target board absent" without first enumerating what is physically connected in the same session.** Multiple boards are often attached at once. Enumerate with fbuild's native scanner (NOT raw pyserial):

```bash
fbuild port scan
```

Two rows per port — OS identity plus a `└─ vendor / product` line resolved from the FastLED boards DB:

```
COM11     10C4:EA60    Silicon Labs CP210x USB to UART Bridge (COM11)    ser=0254F7A1
          └─ Arduino / NodeMCU 0.9 (ESP-12 Module)       # ESP32-WROOM-class
COM25     303A:1001    USB Serial Device (COM25)         ser=…
          └─ Espressif Systems / WEMOS LOLIN S3          # ESP32-S3
COM10     1FC9:0132    USB Serial Device (COM10)         ser=0B03400A
          └─ NXP Semiconductors / LPC-Link2 CMSIS-DAP    # LPC845-BRK
```

### Correct agent response when asked about attached boards

When a task needs hardware, or the user says a board is attached or was missed, re-verify the current state with fbuild in that same turn. Earlier scans, saved memory, and earlier statements in the conversation may be stale, so don't answer from them.

1. **List ports:** run `fbuild port scan`. If the user names a board you can't see, also run `fbuild port doctor --port <PORT>`.
2. **Treat the scan label as a hint.** The `└─ vendor / product` line is resolved from the USB identity, and USB-serial bridges and shared IDs are used by many boards. On 2026-11-06 a CH340 (`1A86:7523`) was labelled `OLIMEX ESP32-DevKit-LiPo` but was an ESP8266, and `303A:1001` matches 36 products.
3. **Confirm the chip without flashing first.** Use a read-only chip-id probe or the boot/`RESULT:` output of firmware already running on the board. `fbuild port doctor --port <PORT>` reports port health only (attached, host state, remedies), not the chip type, so it is not chip evidence. Deploy with `bash autoresearch <env> --upload-port <PORT>` only when the user asked for hardware testing or agreed to it, and only after confirming the existing firmware can be recovered (or the user accepts losing it). Otherwise report the chip as **unconfirmed** and do not flash. If you do deploy, `This chip is X, not Y` means the port holds an X, so retest with an environment for X; a passing RPC exchange or a `chip` field in the boot `RESULT:` line is the positive confirmation.
4. **Confirm the port mapping independently.** Native-USB boards (for example RP2040/RP2350) may not re-enumerate on the same port after flashing, and AutoResearch can follow a different port with the same USB serial, which may belong to another board. Standard AutoResearch `RESULT:` lines carry no chip ID or MAC, so they cannot tie a port to a board. A passing RPC counts as evidence for the requested port only if an independent check, done after the deploy's re-enumeration, ties that port to the board: rerun `fbuild port scan` and see that the requested port is the only candidate, or have the user unplug the board and confirm that exactly that port disappears (and returns on replug). Otherwise report the port mapping as **unconfirmed**.
5. **Report per port:** give the port, the scan label, the confirmed chip, and how it was confirmed. Example: "`/dev/ttyUSB0`: scan says OLIMEX ESP32; a read-only chip-id probe confirms ESP8266. `/dev/ttyACM0`: running firmware confirms ESP32-C6. `/dev/ttyACM1`: deploy confirms RP2040, and an unplug test confirms the port. I found no classic ESP32 on these USB serial ports."
6. **If the user disagrees with the result,** rescan and retest rather than defending the earlier answer. If the result still differs, show the evidence and ask which port the board is on or whether it needs reconnecting. Don't claim a board is present or absent beyond what the evidence shows.

Also check the exit status of hardware commands (use `set -o pipefail`): piping through `tail` can report exit 0 for a run that never started. Select the port with `--upload-port`.

Do NOT reason about attachment from memory or from "which board this task is about." Read the scan. Full rule + history (two incidents where boards were wrongly declared absent): `agents/docs/cpp-standards.md` → "Check if the target hardware might already be attached (REQUIRED)".

## 🚨 Discover the jumpers on the board — NEVER ask the user what is wired (REQUIRED)

**Do not ask the user which pins are connected, whether a jumper is fitted, or whether the bench has a pull-up.** The board can answer all of that itself, so asking wastes the user's time. The user has had to correct this more than once.

When a loopback run fails, or before you choose TX/RX pins:

1. **Run the board's pin-pair scan.** Use the `findConnectedPins` RPC (see the RPC table below). It drives each candidate pin and reads every other one, and it skips pads the platform reserves (`fl::pinProbeSkipReason` / `fl::pinProbeDriveSkipReason`).
2. **Use the internal pulls to tell a real connection from a floating pin.** Most MCUs have internal pull-ups *and* pull-downs. Check each pair both ways: RX `InputPullup` with TX driving Low must read Low, and RX `InputPulldown` with TX driving High must read High. Also take a control read with TX released, to reject floating or stuck pins.
3. **Pick the TX/RX pins from what the scan found** and pass them with `--tx-pin` / `--rx-pin`. On LPC, `--pin-toggle-rx`, `--ws2812-loopback` and `--pwm-dma-cl` scan and pick the pair themselves when no pins are given, driving TX from a push-pull pad. Don't hard-code a default pair and then blame the wiring when it fails.
4. **If the scan doesn't exist on this platform or build** (for example a low-memory build that compiles it out), add it. A compact version in the platform's AutoResearch harness is enough, and that is part of the task, not a reason to ask. Use FastLED's `fl::pinMode` / `fl::digitalWrite` / `fl::digitalRead`, not the vendor Arduino core's. LPC8xx cores before framework-arduino-lpc8xx `547b5a7` apply the pull to the wrong pad (FastLED/framework-arduino-lpc8xx#40); `--pin-toggle-rx` now checks the pinned core's `pinMode` pulls on idle pins (`corePullCheck`, compiled only into that build; P0_4 and P0_24 are skipped because their IOCON slot equals their GPIO bit, so they can't detect #40).
5. **Know which pins have no internal pulls before you blame the bench.** Some pads have neither pull, for example LPC845 `P0_10`/`P0_11`, which are true open-drain I2C pads (UM11029). A loopback on them only works with an external pull-up. Prefer a scanned pair of ordinary pins; only if the scan finds none, report that as a measured fact with the scan output.
6. **Only a scan that found nothing counts as evidence that nothing is wired.** Even then, report the scan result, not a request for the user to describe their wiring.

History: on 2026-11-17 an LPC845 `--pin-toggle-rx` run failed (`edges=1`) and the agent asked the user to check for a P0_10↔P0_11 jumper and a pull-up, instead of scanning the board. It had made the same mistake before.

## Live Device Testing (AI Agents)

### Two Wi-Fi boards: use a peer access point before requesting credentials

When two Wi-Fi-capable boards are attached, use one as a SoftAP and test
server and the other as a station/client. For example, use an ESP32-C6 as
the AP and an ESP32dev as the client when investigating repeated HTTPS
requests (FastLED #5010). A host with Ethernet but no Wi-Fi adapter does not
prevent this arrangement. Do not make access to a private Wi-Fi password a
prerequisite for a local network reproducer.

1. Run `fbuild port scan`, then confirm each chip from firmware output;
   shared USB identities alone do not identify a C6 versus an S3.
2. Use the canonical AutoResearch sketch for the fixture. Start the peer AP
   with explicit disposable test credentials and a server on its AP address.
   HTTPS regressions require a **TLS** server; a plain HTTP server does not
   exercise TLS connection setup or cleanup. Keep the AP firmware fixed
   while comparing client library versions.
3. Flash through `fbuild deploy`, naming each board's discovered port.
   Confirm AP/server readiness and station association before attributing
   request failures to FastLED. Bound connection, handshake and read times;
   log request starts, completions, HTTP status, and server receipt counts.
4. Compare the same request/cleanup sequence with the requested release and
   master on the client. For suspected LTO regressions, retain the exact
   compiler/link flags and use matching LTO and non-LTO controls. Keep the
   include-only case distinct from cases that actually call FastLED APIs.

A peer AP provides local connectivity, **not internet routing**. A local TLS
fixture can investigate a second-request hang but does not establish behavior
against a public endpoint, its certificate chain, DNS, or redirects. Label
those limits in the results. A disposable self-signed server certificate and
an insecure test client exercise encrypted transport only, not certificate
verification; never present that fixture as production TLS configuration.

### LCD worker scheduling (#5001)

Use `--lcd --worker-core 1` to validate LCD clockless output together with the
worker's resolved and observed affinity. A priority-5 coroutine on Core 0
performs 1 ms CPU work passes and yields between passes; the response reports
its pass count and maximum elapsed pass duration. This is synthetic scheduling
load, not a W5500 or Wi-Fi latency benchmark. Explicit worker scheduling
settings require the Channels API. AutoResearch exposes `--worker-core` for
channel tests; it has no priority input option. Use `--legacy --worker-core auto` to observe the
legacy `FastLED.addLeds<..., Bus::FLEX_IO>` path's default worker policy
instead. The legacy LCD fixture supports plain WS2812B only.

```bash
bash autoresearch esp32s3_opi_psram8 --lcd --worker-core 1 --lanes 1 --strip-sizes 170,700 --frames 4 --timeout 3m
bash autoresearch esp32s3_opi_psram8 --lcd --worker-core auto --legacy --lanes 1 --strip-sizes 170,700 --frames 4 --timeout 3m
```

The `esp32s3_opi_psram8` profile enables verified 8 MB octal PSRAM with the
existing conservative flash cap. It does not assume a physical flash size.
Use it only on matching PSRAM hardware; `esp32s3` keeps its legacy no-PSRAM
configuration. The wave8 ring for these long-strip tests needs substantial DMA
memory, so a no-PSRAM profile can fail allocation before transmitting.

Specify `--upload-port` when multiple boards are attached and use discovered
TX/RX wiring. Unattended runs should pass `SER=<usb serial>` (from
`fbuild port scan`) to `--upload-port` and `--peer-upload-port`, because node
paths can be reassigned to another board. The 700-LED case crosses the default 1024-input-byte chunk
boundary and exercises worker refills. Short 170-LED RGB lanes fit in one
chunk and do not establish refill scheduling. Core values `0`, `1`, `auto`, `any`,
and `calling` are supported. Restart the device between different explicit
policies: a shared engine rejects conflicting or late reconfiguration.
Acceptance requires byte validation, observed affinity matching the request,
and nonzero competing-task progress. Preserve the reported latency values;
do not claim reproduction of the issue's network timing from this test alone.
For `--worker-core auto`, acceptance checks the LCD's legacy unpinned policy;
the legacy fixture omits the template core argument. Failed LCD starts now
report `DriverState::ERROR` with a reason instead of appearing READY.

#### Recorded ESP32-S3 validation before channel-only core affinity (#5001)

The explicit-core legacy commands below record historical validation. They
are no longer supported; current explicit affinity uses channel settings.

The bench S3 had verified 8 MB octal PSRAM and a TX GPIO 1 → RX GPIO 2
jumper. Six configured output lanes used GPIOs `1,3,4,5,6,7`; RX measured
**lane 0 only**. Both APIs passed 170 → 700 → 170 LED grow/shrink cycles with
four repeated frames per pattern. Single-lane 1100- and 2000-LED cases also
passed with four and six chunks respectively. Successful captures required
all submitted/completed/total chunk counts to agree and no stream error.

```bash
bash autoresearch esp32s3_opi_psram8 --lcd --worker-core 1 --upload-port /dev/ttyACM1 --tx-pin 1 --rx-pin 2 --lane-pins 1,3,4,5,6,7 --lanes 6 --strip-sizes 170,700,170 --frames 4 --timeout 3m --skip-lint
bash autoresearch esp32s3_opi_psram8 --lcd --legacy --worker-core 1 --upload-port /dev/ttyACM1 --tx-pin 1 --rx-pin 2 --lane-pins 1,3,4,5,6,7 --lanes 6 --strip-sizes 170,700,170 --frames 4 --timeout 3m --skip-lint
bash autoresearch esp32s3_opi_psram8 --lcd --legacy --worker-core 1 --upload-port /dev/ttyACM1 --tx-pin 1 --rx-pin 2 --lane-pins 1,3,4,5,6,7 --lanes 6 --strip-sizes 2000 --frames 16 --timeout 3m --skip-lint
bash autoresearch esp32s3_opi_psram8 --lcd --worker-core 1 --upload-port /dev/ttyACM1 --tx-pin 1 --rx-pin 2 --lane-pins 1,3,4,5,6,7 --lanes 6 --strip-sizes 2000 --frames 16 --timeout 3m --skip-lint
```

The six-lane template 2000-LED test passed 16 repeated frames per pattern,
with six completed chunks and 6000 correctly decoded lane-0 bytes per
pattern. The response records the last captured frame for each of four
patterns; it does not count every repeated frame as a separate capture.
The corresponding runtime V5 six-lane 2000-LED, 16-frame stress test also
passed after contiguous word stores reduced maximum encode time from 9122
to 6897 µs. The preceding byte-store version captured only 3000 of 6000
bytes despite all six chunks completing; the final version captured all
6000 bytes per pattern. Maximum submission time was 681 µs, leaving measured
encode-plus-submit time below the chunk's 9600 µs wire time.
The runtime V5 wave8 optimization reduced a 700-LED maximum encode measurement
from 22678 to 6055 µs. The template WS2812B wave3 optimization reduced the
six-lane 700-LED maximum from 6774 to 1509 µs and changed its previously
truncated 1400-byte capture into the complete 2100-byte frame.

Both APIs passed explicit `0`, `1`, `any`, `calling`, and `auto` policies
after separate resets. Auto's template fixture actually omitted the core
argument. Auto/Any resolved to unpinned affinity `-1`; CallingCore resolved
to Core 1 on this bench. Fixed policies' observed cores matched their
requests. Worker priority was 23. For the single-lane runtime 700-LED case,
the competing priority-5 Core-0 task's longest 1 ms work pass was 7356 µs
with a Core-0 worker versus about 1001 µs with a Core-1 worker. This is
synthetic scheduling evidence, not a W5500/network result or a latency bound.
`--skip-lint` was used because repository lint ran separately.

**PRIMARY TOOL: `bash autoresearch`** - Hardware-in-the-loop autoresearch framework:

The `bash autoresearch` command is the **preferred entry point** for AI agents doing live device testing. It provides a complete autoresearch framework with pre-configured expect/fail patterns designed for hardware testing.

### Agent Runbook: Evidence to AutoResearch Docs

Use this workflow when updating AutoResearch agent documentation from prior
Codex sessions, issue history, or hardware bring-up notes. The goal is to turn
messy chat history into verified command examples and agent rules without
copying stale or hallucinated syntax into the repo.

**Source of truth order:**

1. Current repo code: `autoresearch`, `ci/autoresearch/args.py`,
   `ci/autoresearch/phases.py`, `ci/autoresearch/runner.py`.
2. Firmware harness: `examples/AutoResearch/AutoResearch.ino`,
   `examples/AutoResearch/AutoResearchRemote.cpp`,
   `examples/AutoResearch/AutoResearchLowMemory.h`, and driver-specific
   headers under `examples/AutoResearch/`.
3. Repo docs: this file, `AGENTS.md`, `agents/docs/build-system.md`,
   `src/fl/channels/README.md`, and platform READMEs such as
   `src/platforms/arm/lpc/README.md`.
4. MCU facts: prefer https://github.com/FastLED/datasheets, then vendor
   primary manuals. Separate datasheet facts from what the local jumper wiring
   and AutoResearch output actually proved.
5. Chat logs and issue comments are evidence pointers only. Re-check every
   command, flag, RPC name, board name, and wiring claim against the sources
   above before documenting it.

Reference links for agents:

- [AGENTS.md](../../AGENTS.md)
- [hardware-autoresearch.md](hardware-autoresearch.md)
- [driver bring-up postmortems](driver-bringup-postmortems.md)
- [autoresearch wrapper](../../autoresearch)
- [ci/autoresearch/args.py](../../ci/autoresearch/args.py)
- [ci/autoresearch/phases.py](../../ci/autoresearch/phases.py)
- [examples/AutoResearch](../../examples/AutoResearch)
- [fl/channels README](../../src/fl/channels/README.md)
- [LPC platform README](../../src/platforms/arm/lpc/README.md)
- [FastLED/datasheets](https://github.com/FastLED/datasheets)

**Mining Codex chat logs for evidence:**

Local Codex archives commonly live under:

```text
C:\Users\niteris\.codex\sessions\YYYY\MM\DD\rollout-*.jsonl
C:\Users\niteris\.codex\history.jsonl
C:\Users\niteris\.codex\logs_2.sqlite
C:\Users\niteris\.codex\goals_1.sqlite
C:\Users\niteris\.codex\memories_1.sqlite
```

Do a deterministic reduction before asking any model to read logs:

```bash
rg -i -l "autoresearch|auto research|fbuild port scan|esp32|esp32s3|esp32c6|lpc845|lpc8|teensy|rpc|function binding|cmd args|fault-emit|dma-uart|uart" C:\Users\niteris\.codex\sessions
```

Normalize hit windows into indexed records so reviewers can cite exact
messages:

```json
{
  "log_id": "2026-07-06T13-31-14",
  "path": "C:/Users/niteris/.codex/sessions/...jsonl",
  "messages": [
    {"idx": 0, "line": 1, "role": "user", "text": "..."},
    {"idx": 1, "line": 2, "role": "assistant", "text": "..."}
  ]
}
```

Lower-cost agents may classify shards, but they must be gatekeepers, not final
doc authors. Prompt them to return strict JSON with `answer: "yes" | "no"` as
the first decision, plus `attention_indices`, exact commands seen,
boards/families, flags, files/docs, user corrections, and open questions. Send
only the `yes` records and low-confidence `no` records to GPT-5.5 for synthesis.
GPT-5.5 must verify parser syntax and firmware bindings against the repo before
writing docs.

Gatekeeper prompt template:

```text
You are a binary relevance classifier for FastLED AutoResearch documentation.

For this chat log, answer YES only if it contains evidence useful for improving
AutoResearch agent documentation, including:
- bash autoresearch command shapes
- board bringup
- ESP32/LPC/Teensy/generic board behavior
- fbuild port scan
- AutoResearch RPC/function bindings
- command-line args or mode flags
- user corrections about how agents should use AutoResearch

Answer NO if it only mentions unrelated coding work, generic FastLED work,
or hardware work without AutoResearch documentation value.

Return strict JSON only:
{
  "answer": "yes" | "no",
  "confidence": 0.0-1.0,
  "attention_indices": [message idx numbers],
  "reason": "one short sentence",
  "summary_for_gpt55": "2-4 sentence evidence summary, empty if no",
  "commands_seen": [],
  "boards_or_families": [],
  "flags_seen": [],
  "files_or_docs_mentioned": [],
  "user_corrections": [],
  "open_questions": []
}
```

### Board Bring-up Workflow

For a new board or a newly attached board, prove the transport before proving a
driver:

1. Run `fbuild port scan` and record the board identity, VID/PID, serial number,
   and port. Do not claim a board is absent without this scan. If the scan cannot
   name the board, check the published registry with
   `uv run python ci/util/audit_usb_registry.py --lookup <VID:PID>`. If that
   reports the pair missing, fix it in
   [FastLED/boards](https://github.com/FastLED/boards) and cascade the fbuild
   bump; never add the literal to `ci/`. See
   [usb-vid-pid-registry.md](usb-vid-pid-registry.md).
2. Confirm the board has an entry in `ci/boards.py` or can be detected by the
   AutoResearch/fbuild path. If the deploy backend is missing, file the gap in
   FastLED/fbuild; do not add direct flash-tool calls.
3. Run GPIO-only AutoResearch first. With no driver flag, current
   `bash autoresearch` runs pin discovery plus toggle-capture where supported.
4. For constrained boards that use low-memory mode, prove the minimal RPC/serial
   path before adding driver benches. On LPC845 this is the echo bring-up.
5. Add one driver/API validation mode at a time, then rerun with the exact
   command that will appear in issue/PR closeout.

Canonical command shapes:

```bash
# Generic / auto-detected board: GPIO-only bring-up.
fbuild port scan
bash autoresearch --upload-port <port> --timeout 120s

# Generic known environment.
bash autoresearch <environment> --upload-port <port> --timeout 120s

# ESP32 family examples.
bash autoresearch esp32s3 --parlio --upload-port <port> --timeout 120s
bash autoresearch esp32s3 --lcd --lanes 2 --upload-port <port> --timeout 120s
bash autoresearch esp32p4 --lcd-rgb --upload-port <port> --timeout 120s
bash autoresearch esp32c6 --parlio --upload-port <port> --timeout 120s
bash autoresearch esp32c6 --parlio --wire-check --upload-port <port>  # also compare frames of up to 2,720 LEDs bit by bit
bash autoresearch esp32s3 --net --upload-port <port> --timeout 120s
bash autoresearch esp32s3 --ota --upload-port <port> --timeout 120s
bash autoresearch esp32s3 --ble --upload-port <port> --timeout 120s
bash autoresearch rp2350w --ble --ble-lifecycle --upload-port <port>  # also reconnect and stop/restart

# LPC low-memory bring-up and targeted validation.
bash autoresearch lpc845 --upload-port <port> --timeout 120s --skip-lint
bash autoresearch lpc845 --pin-toggle-rx --upload-port <port> --timeout 120s --skip-lint
bash autoresearch lpc845 --ws2812-loopback --upload-port <port> --timeout 120s --skip-lint
bash autoresearch lpc845 --uart --upload-port <port> --timeout 120s --skip-lint
bash autoresearch lpc845 --dma-uart --upload-port <port> --timeout 120s --skip-lint
bash autoresearch lpc845 --test-fault-emit --upload-port <port> --timeout 120s --skip-lint

# Teensy 4.x bring-up and driver validation.
bash autoresearch teensy41 --upload-port <port> --timeout 120s
bash autoresearch teensy41 --object-fled --tx-pin <tx> --rx-pin <rx> --timeout 120s
bash autoresearch teensy41 --flex-io --tx-pin <tx> --rx-pin <rx> --timeout 120s
```

`<environment>` is the optional positional argument parsed by
`ci/autoresearch/args.py`; `--env <environment>` is the equivalent named form.
Use the positional form in docs unless the task specifically needs `--env`.

### Choosing (and not choosing) `--upload-port`

`--upload-port` disambiguates *which* board to flash when several are attached.
It is not a way to force a board that is not enumerating, and passing it
reflexively can hurt:

- **RP-series (RP2040 / RP2350).** fbuild deliberately excludes known-unhealthy
  Raspberry Pi CDC records from deploy selection and continues via the
  BOOTSEL-volume path (FastLED/fbuild#1147). Naming the port explicitly pins
  deploy to that one record and skips the fallback, turning a recoverable
  situation into a hard failure. Omit `--upload-port` unless two RP boards are
  attached at once.
- **If a board is in BOOTSEL with no working CDC port**, flash the UF2 directly:
  `--upload-port UF2=<volume>` (e.g. `UF2=E:\`). This bypasses the serial port
  entirely and uses the bootrom's own USB stack.
- **ESP32 / Teensy / LPC** benches usually *do* want an explicit port, because
  several identical boards are typically attached.

An explicit `--upload-port` is checked for presence *before* the build, because
a port that is not attached can only fail — and it used to fail at deploy, after
roughly seven minutes of package install, lint and build:

```text
❌ COM17 is not attached, last seen 5d ago. Windows keeps the record after a
   board is unplugged, so this is a stale devnode, not a fault — plug the board
   in and re-run.
```

Two deliberate limits on that check. It fires only when the port is named
explicitly, since without one fbuild can still reach an RP board through the
BOOTSEL volume with no CDC record at all. And it fires only on an unambiguous
`Present = False`; if the host cannot answer, the run proceeds, because a query
failure must never block a board that is sitting there healthy.

For a fuller picture of one port — problem code, hub chain, last-seen,
remediation — use `fbuild port doctor --port COM17`.

### Windows USB selective suspend

Windows may power down a USB port mid-session ("USB selective suspend" in the
power plan, "allow the computer to turn off this device" per device). A board
that does not resume cleanly comes back as
`Unknown USB Device (Device Descriptor Request Failed)` — problem code 43 — and
its stale COM record then shows `health=phantom` in `fbuild port scan`.

That looks identical to a wedged board and has sent investigations down the
wrong path (see #3864). Before assuming a board is wedged, check whether it is
even attached:

```powershell
Get-PnpDevice -Class Ports | Select-Object Status, Present, FriendlyName
Get-PnpDeviceProperty -InstanceId '<instance>' -KeyName DEVPKEY_Device_LastArrivalDate
```

`health=phantom` means **the devnode is a leftover record for hardware that is
not currently attached** — not that the device is broken. `Present = False`
plus an old `LastArrivalDate` means "plug it in", not "recover it".

`bash autoresearch` runs a preflight (`ci/autoresearch/usb_power.py`) that warns
before deploy when selective suspend is allowed on the target's hub chain, or —
when the board is absent so the chain cannot be resolved — when it is enabled in
the active power plan. The warning is advisory and never fails a run. To turn it
off, from an elevated shell:

```powershell
powercfg -setacvalueindex SCHEME_CURRENT 2a737441-1930-4402-8d77-b2bebba308a3 `
    48e6b7a6-50f5-4782-a5d4-53bb8f07e226 0
```

Distinguishing firmware wedge from hardware fault: **BOOTSEL uses the bootrom's
USB stack**, independent of application firmware. A board that enumerates in
BOOTSEL but not in application mode has a firmware problem; one that fails even
in BOOTSEL has a cable/power/hardware problem, and no software recovery will
help.

### Teensy 4.x: boot guard for wedges before USB starts

A Teensy 4.x firmware that hangs or faults **before `usb_init()`** never
enumerates. The kernel log shows `USB disconnect` after the HalfKay flash and
then nothing, and on another port you may see `Cannot enable. Maybe the USB
cable is bad?`. The host cannot reach a board in this state. Neither
`fbuild deploy`'s soft reboot nor any other host-side tool can reach it, on Linux or Windows.
The core's fault handler (`unused_interrupt_vector`) records CrashReport,
serves `usb_isr()` for 8 s and reboots. Before `usb_init()` that does not
enumerate, so a crash in that window loops forever.

AutoResearch recovers from this on the chip through the core's early-boot
loop guard, `FL_WATCHDOG_BOOT_GUARD(3, 30000)` in
`AutoResearchStartupHook.cpp` (API: `src/fl/wdt/boot_guard.h`). On Teensy 4.x
the platform (`src/platforms/arm/mxrt1062/watchdog_boot_guard_mxrt1062.h`)
expands it to `startup_early_hook`, which runs before USB and:

- counts boots in a reset-surviving OCRAM record at `0x2027FF60`, the cache
  line just below the core's CrashReport (`0x2027FF80`);
- arms WDOG3 for 30 s, so a pre-USB hang becomes a reset;
- on the third boot that never became healthy, zeroes the count and calls
  `_reboot_Teensyduino_()`. The board then enumerates as **16c0:0478**
  (HalfKay) and the next `fbuild deploy` flashes it.

The end of `setup()` calls `FastLED.watchdog().markBootHealthy()`, which zeroes the count,
so watchdog resets after that (e.g. `--watchdog-soak`) never escape. Recovery
takes about 16 s for a crash loop (2 x 8 s fault handler; the third boot
escapes at once) and about 60 s for a hang (2 x 30 s). The `fbuild deploy` that flashed the bad firmware still times out, but
the board is waiting in HalfKay for the next one. Build with
`-DFL_WATCHDOG_DEBUG_EARLY_HANG` to test the guard: the firmware hangs before
USB on every boot and must come back as 16c0:0478 with no button press. On
platforms without an early-boot hook the macro is a no-op.

**Limitation:** only firmware that contains this hook can escape. Firmware
without it (other sketches, or AutoResearch before this guard) still needs the
program button if it wedges before USB.

### Validation Levels

Pick the narrowest validation level that proves the claim:

- **Board transport:** `fbuild port scan` plus GPIO-only AutoResearch or
  low-memory echo. This proves build, deploy, reset, serial, and minimal RPC.
- **Basic features:** use existing special modes such as `--simd`,
  `--coroutine`, `--ieee754`, `--net`, `--ota`, `--ble`, or a direct
  `RpcClient` call to a bound method listed by `rpc.discover`. Low-memory
  firmware does not include `rpc.discover`: read its `remote.bind` calls in
  `examples/AutoResearch/AutoResearchLowMemory.h` instead.
- **Driver behavior:** use `bash autoresearch <board> --<driver>` and let the
  host generate JSON-RPC `runSingleTest` / `runParallelTest` commands.
- **Public FastLED API behavior:** route through the user-facing API under test
  (`FastLED.addLeds`, channels config, `Bus::AUTO`, explicit `Bus::UART`,
  etc.). Raw peripheral benches such as `--dma-uart` are supporting evidence,
  not replacements for public API validation.
- **Failure/safety behavior:** use dedicated modes such as
  `--test-fault-emit`; capture decisive `FAULT:`, `REMOTE:`, or `RESULT:` lines.

Closeout evidence must include the command, board, port, wiring, decisive
output, commit/PR URL, and issue URL. Stale chat comments, CI compile-only
results, and old serial buffers do not close hardware issues when a board can
be tested locally.

### ESP32 local-static initialization under LTO (#4994)

`--static-init` runs a pin-free concurrency regression through the
`staticInitTest` RPC. One FreeRTOS task begins constructing a slow function-local
static; a second task calls the same accessor while initialization is in progress.
The host requires two completed callers, a contender observed blocked during
construction, exactly one constructor invocation, and suspended workers before
teardown. Run this mode separately from other tests or workload options.
Reset before calling the RPC again: a successfully
initialized local static cannot be uninitialized safely for another trial.

```bash
fbuild port scan
bash autoresearch esp32c6 --static-init --upload-port <port> --timeout 120s
bash autoresearch esp32c6 --static-init --static-init-no-lto --upload-port <port> --timeout 120s
```

The default run enables LTO for the framework, FastLED, sketch, and final link;
`--static-init-no-lto` is a control with LTO disabled. Both explicitly enable
thread-safe statics. No LED or jumper is required. A pre-fix LTO failure followed by a
post-fix pass on the same board is the regression evidence; a non-LTO pass alone
does not establish that #4994 is fixed. Check the linked guard implementation as
well as the runtime count when changing the LTO build recipe.

### ESP32 two-host APA102 check with one jumper

For a registration-order bug involving explicit `Esp32SpiBus::HOST2` and
`HOST3`, a second LED strip is unnecessary on ESP32 boards with both hosts.
Choose pins appropriate for the board. On the tested ESP32-S3 board, connect
GPIO 1 (measured APA102 data) to GPIO 2 (AutoResearch RX). GPIO 3 is its SPI clock. The unmeasured
channel uses GPIO 4 for data and GPIO 5 for clock; leave those pins unconnected.
Run GPIO-only AutoResearch on the S3 first to build, deploy, and verify the
jumper. Then call the firmware's `dualSpiHostLoopback` RPC method with
`activeHost` set to 2 or 3 and `dummyFirst` set to true or false. Run all four
combinations, resetting the board between calls because the public `addLeds`
controllers remain registered for the lifetime of a firmware boot. The method
registers both explicit hosts, sends APA102 frames, and reconstructs the first
eight measured LED frames from raw RX edges. It compares the APA102 brightness
headers and RGB bytes with the sent pattern. Use `ci.rpc_client.RpcClient`
with `create_serial_interface`; never open the serial port with raw pyserial.
The measured channel must pass in both registration orders for each host. After
flashing with `bash autoresearch <environment> --upload-port <port>`, run all four
cases with:

```bash
uv run python ci/autoresearch/dual_spi_hosts.py --port <port> --environment <environment>
```

The runner resets the board between cases through `fbuild reset` and exits
nonzero if any measured frame fails.

`--spi` tests clockless output over SPI, and `--lcd-spi` tests the LCD_CAM
APA102 backend. Neither exercises explicit `HOST2`/`HOST3` selection, so neither
is evidence for this particular regression. If a generic AutoResearch mode
panics, decode its backtrace against the freshly built firmware ELF and keep
that failure separate from the explicit-host result.

### Driver Development and New Modes

Add new AutoResearch functionality in the harness, not as a one-off sketch or
raw serial probe.

Firmware side:

1. For full-memory boards, add or reuse a handler in
   `examples/AutoResearch/AutoResearchRemote.cpp` or a helper included from
   `examples/AutoResearch/AutoResearch.ino`.
2. Register the method with `mRemote->bind("methodName", ...)` and update the
   `help` manifest in the same file so agents can discover it.
3. For low-memory boards, add the smallest possible binding in
   `examples/AutoResearch/AutoResearchLowMemory.h`, guarded by the relevant
   compile-time macro so unrelated benches stay out of flash.
4. Keep output machine-readable. Prefer JSON-RPC responses and `RESULT:` JSONL;
   do not add free-form `Serial.print` control paths.

Host side:

1. Add a command-line flag in `ci/autoresearch/args.py`.
2. Wire the flag in `ci/autoresearch/phases.py`, including any required staged
   build defines passed to `synthesise_autoresearch_project`.
3. Put reusable bench code in `ci/autoresearch/test_*.py` or a small helper
   module under `ci/autoresearch/`.
4. Use `ci.rpc_client.RpcClient` over the fbuild-backed serial interface. Do
   not open raw `pyserial` ports in bench or acceptance code.
5. Add or update parser/unit tests when the mode changes CLI behavior.

For channels-API or bus-selection work, read `src/fl/channels/README.md` before
choosing the test surface. Example: on LPC845, `--uart` validates the UART DMA
clockless loopback through the normal FastLED LED API; `--dma-uart` validates
the lower-level async UART TX DMA bench.

### Low-Memory vs Full-Memory Strategy

`examples/AutoResearch/AutoResearch.ino` is shared by constrained and rich
targets. It uses the reduced bring-up surface when
`FL_PLATFORM_HAS_LARGE_MEMORY == 0`.

Low-memory boards, such as the LPC845:

- Keep one bench per build. Flash/RAM budget may not fit SPI DMA, UART DMA,
  SCT/PWM DMA, fault tests, and WS2812 loopback together.
- Gate each feature with a macro such as `FASTLED_AUTORESEARCH_FAULT_TEST`,
  `FASTLED_AUTORESEARCH_LPC_UART_DMA`, `FASTLED_LPC_SPI_DMA`, or
  `FASTLED_LPC_PWM_DMA`.
- Use `--skip-lint` and `--quiet` when the target is constrained and the task
  is hardware validation rather than broad lint feedback.
- Prefer echo, pin-toggle, byte-match loopback, and focused fault tests over a
  full driver matrix.
- Treat silence as possible crash/reset/USART routing failure. First prove
  board, port, firmware freshness, and wiring; then add or use fault/crash
  diagnostics.

#### LPC804 does not fit (#5267)

The LPC804 (32 KB flash, 4 KB SRAM; boards `lpc804`, `lpcxpresso804`) cannot
run AutoResearch. The JSON-RPC stack that every bench talks through is larger
than the chip. Gating the bench RPCs does not change that. Link results on
2026-11-18 (fbuild 2.5.51, GCC 15.2, LPC8xx core `547b5a7`):

| Build | Flash needed | RAM needed |
|---|---:|---:|
| Default low-memory sketch on the LPC804 (echo, `pinToggleRx`) | 50752 B (155%) | 6272 B (153%) |
| Echo only (`--defines FASTLED_AUTORESEARCH_FAULT_TEST=1`, which drops the LPC pin RPCs) | 45528 B (139%) | 5992 B (146%) |
| `Blink`, for comparison | 6872 B | 855 B |

The echo-only flash, attributed from the failed link's `firmware.map`:
`fl::json` parse/build 14.0 KB, `fl::Rpc`/`fl::Remote` 5.3 KB, hash maps and
vectors 5.2 KB, strings 4.4 KB, soft-float 4.3 KB. In RAM, the `fl::Remote`
singleton alone is 2784 B, and the RPC registry another 1024 B. `fl::Remote`
already compiles out its large-memory features on this tier
(`FL_PLATFORM_HAS_LARGE_MEMORY == 0`).

`findConnectedPins` is not in the LPC804 build either: it is bound for the
LPC845 only, the one LPC with a pin-probe skip table, so the LPC804 would also
need one before the board could find its own jumpers.

So `bash autoresearch lpc804` refuses while parsing its arguments
(`LPC804_ENVS` in `ci/autoresearch/phases.py`); `--decode`, which only reads a
capture file, still runs. The sketch's `@filter` leaves `lpcxpresso804` out,
so board compiles skip AutoResearch there instead of failing at link. On-silicon bring-up of the LPC804 native pin
backend (#5261) would need an RPC transport that does not use `fl::Remote` and
`fl::json`: a fixed-format line protocol that the host `RpcClient` can still
parse. That is new infrastructure, not gating. The bench has no LPC804 board,
only the LPC845-BRK.

Full-memory boards, such as ESP32-family and Teensy 4.x:

- Use the full RPC harness and `AutoResearchRemote.cpp` bindings.
- Validate multiple drivers, lanes, strip sizes, custom colors, networking,
  OTA, BLE, decode, SIMD, and coroutine modes when relevant.
- Larger cases such as `--strip-sizes large` or `xlarge` belong here, not on
  LPC8xx-class parts.
- Driver development should converge on public API validation once raw
  peripheral probes have explained the hardware behavior.

### Choose GPIO-only or a Test Mode

Use no driver flag for GPIO-only board bring-up, or specify one or more flags
to validate a driver, subsystem, or special mode:
- `(none)` - GPIO-only mode: pin discovery + toggle capture where supported
- `--parlio` - Test parallel I/O driver
- `--rmt` - Test RMT (Remote Control) driver
- `--spi` - Test SPI driver
- `--spi --spi-gap` - ESP32: also measure the idle time between DMA chunks on
  frames longer than 682 LEDs; add `--wifi-load` to repeat it under Wi-Fi scans
- `--uart` - Test UART driver
- `--rp-uart-index {0,1}` - Select the concrete RP2040/RP2350 UART engine
  used by `--uart` (default `0`)
- `--lcd` - Test LCD_CLOCKLESS driver (ESP32-S3 only)
- `--lcd-spi` - Test LCD_SPI driver (ESP32-S3 only)
- `--lcd-rgb` - Test LCD RGB driver (ESP32-P4 only)
- `--object-fled` - Test ObjectFLED DMA driver (Teensy 4.x only)
- `--flex-io` - Test FlexIO clockless on Teensy 4.x or PIO clockless on
  RP2040/RP2350
- `--rp-engine-index {0,1,2}` - Select the RP PIO engine used by `--flex-io`;
  PIO2 requires RP2350
- `--rp-engine-both` - Select RP PIO0 and PIO1 together; requires
  `--flex-io --parallel`
- `--rp-spi-loopback` / `--rp-spi-index {0,1}` - Run RP2040/RP2350
  fixed-SPI DMA byte loopback on the selected SPI instance. The fixed pin
  routes require GPIO3 MOSI to GPIO0 MISO for SPI0, or GPIO11 MOSI to GPIO8
  MISO for SPI1; an arbitrary discovered TX/RX bridge does not replace that
  wiring.
- `--rp-spi-public-api` / `--rp-spi-chipset {apa102,sk9822}` - Verify
  RP2040/RP2350 SPI1 output through the public `FastLED.addLeds()` API
- `--flexio [0|1]` - Deprecated compatibility alias for `--flex-io`; default
  `0`, pass `1` to enable, emits a warning
- `--lpuart` - Deprecated compatibility alias for `--uart`; emits a warning
- `--all` - Test all implemented drivers for the selected board
- `--parallel` - Test multiple drivers simultaneously (requires 2+ drivers)
- `--ieee754` - Special mode: run integer IEEE 754 decimal codec verification without LED driver loopback
- `--simd`, `--coroutine`, `--net`, `--ota`, `--ble`, `--decode` - Special
  feature validation modes
- `--usb-console` - ESP32 native USB console validation (explicit environment
  and `--upload-port`; run alone). Checks the linked firmware for the
  profile-selected backend and no Arduino HWCDC/USBCDC owner, then over the
  real USB route: repeated RPC, payloads up to 3 KB, recovery after an
  oversize request, sustained traffic, host disconnect/reconnect, RPC during
  RMT output (decode reported, not gated), watchdog reset re-enumeration and
  heap integrity. Requests must fit the console RX ring (4096 B on USB
  Serial/JTAG, envelope included); the SDK drops bytes beyond it. See #4893.

### Usage Examples
```bash
# Test a specific driver, or omit driver flags for GPIO-only bring-up
bash autoresearch --parlio                    # Auto-detect environment
bash autoresearch esp32s3 --parlio            # Specify esp32s3 environment
bash autoresearch --rmt
bash autoresearch --spi
bash autoresearch esp32c6 --spi --spi-gap --wifi-load  # DMA chunk gap (#2304)
bash autoresearch --uart
bash autoresearch rp2350w --uart --rp-uart-index 0
bash autoresearch rp2350w --flex-io --rp-engine-index 2
bash autoresearch rp2350w --rp-spi-loopback --rp-spi-index 0
bash autoresearch esp32c6 --rmt --legacy --chipset ws2814 --strip-sizes 1,2,3,4
bash autoresearch --lcd                       # ESP32-S3 LCD_CLOCKLESS
bash autoresearch --lcd-rgb                   # ESP32-P4 only
bash autoresearch lpc845 --ieee754            # LPC low-memory IEEE 754 codec check
                                              # (lpc845brk still works as a deprecated alias — #3220)

# Test multiple drivers (sequentially)
bash autoresearch --parlio --rmt              # Auto-detect environment
bash autoresearch esp32dev --parlio --rmt     # Specify esp32dev environment
bash autoresearch --spi --uart

# Test multiple drivers in parallel (simultaneously on device)
bash autoresearch --parlio --lcd-rgb --parallel --lanes 1    # PARLIO + LCD_RGB parallel on ESP32-P4
bash autoresearch --parlio --rmt --parallel                  # PARLIO + RMT parallel

# Test all drivers
bash autoresearch --all                       # Auto-detect environment
bash autoresearch esp32s3 --all               # Specify esp32s3 environment

# Combined with other options
bash autoresearch --parlio --skip-lint
bash autoresearch esp32s3 --rmt --timeout 120
bash autoresearch --all --skip-lint --timeout 180
```

For any `--legacy --rmt` command (any chipset), the synthesised AutoResearch
build injects `FL_ESP32_LEGACY_CLOCKLESS_USE_RMT=1`. This binds the public
legacy chipset template to the existing RMT controller for that validation
run; ordinary ESP32-C6 sketches retain their PARLIO default.

### ESP8266 Bring-up

ESP8266 builds take the low-memory sketch path (80 KB DRAM cannot hold the
full harness; a forced large-memory build overflows `.bss`). The host routes
`esp8266` through `LOW_MEMORY_BRING_UP_ENVS` in `ci/autoresearch/phases.py`.

```bash
bash autoresearch esp8266 --upload-port /dev/ttyUSB0            # echo + FL_WARN bring-up
bash autoresearch esp8266 --upload-port /dev/ttyUSB0 --ieee754  # 35-check codec test
```

The low-memory ESP8266 build also binds `uartWs2812Show [nLeds]` (UART1
driver through `FastLED.addLeds`/`show`, returns `show_us` against the
wire-time floor) and `uartWs2812Loopback [nLeds, rxPin]` (byte-exact decode
of the UART1 stream). The loopback needs a jumper from GPIO2 to `rxPin`
(0, 4, 5, 12-15): `GPIO_IN` does not see GPIO2's pad while UART1 drives it.

Traps found during bring-up:

- The core mutes its crash postmortem until `Serial.begin()` /
  `setDebugOutput()`, so a crash before that is a silent `rst cause:2` loop.
  The RPC client now raises `BootLoopError` when the boot window holds three
  or more ROM reset banners.
- The core's linker script puts `__PRETTY_FUNCTION__` in flash, which only
  allows aligned 32-bit loads. Byte-wise reads of such strings fault with
  Exception 3 (`LoadStoreErrorCause`); read them with `FL_PGM_READ_BYTE_NEAR`.
- GPIO1/GPIO3 are only muxed to UART0 when something configures them; the
  native console in `src/platforms/esp/8266/io_esp8266.cpp.hpp` does it.

### Testing an Unreleased fbuild

To run AutoResearch against an fbuild checkout before it ships:

```bash
uv pip install -e ../fbuild --reinstall-package fbuild
uv run --no-sync fbuild daemon restart
```

A plain `uv run` re-syncs the venv and swaps the editable install back to the
PyPI wheel. The `test`, `compile`, `autoresearch`, `debug` and `bloat`
wrappers source `ci/util/keep_editable_fbuild.sh`, which sets `UV_NO_SYNC=1`
while fbuild is installed editable; call other tools with `uv run --no-sync`.
Check `ls -l .venv/bin/fbuild` against the checkout's `ci/bin/fbuild` if a
deploy reports a backend the checkout already has.

### LPC845 Fault-Emit Validation

Use this mode when validating the LPC845 crash diagnostics tracked by
[FastLED #3302](https://github.com/FastLED/FastLED/issues/3302). It builds the
low-memory AutoResearch sketch with `FASTLED_AUTORESEARCH_FAULT_TEST=1`, flashes
the attached LPC845, deliberately triggers OOM and stack-blow RPCs, and asserts
that the device emits a `FAULT:` diagnostic before reset.

```bash
fbuild port scan
bash autoresearch lpc845 --test-fault-emit --upload-port COM10 --timeout 120s --skip-lint
```

The test intentionally crashes the target twice. A pass means both triggers
emitted `FAULT:` diagnostics and the harness re-flashed between triggers.
Since framework-arduino-lpc8xx#41 the line reads
`FAULT: HardFault PC=... LR=... xPSR=... EXC_RETURN=...`, and PC is the
faulting instruction: check it against `arm-none-eabi-objdump -d` of
`.build/fbuild/lpc845/.fbuild/build/release/firmware.elf` (both triggers end
on the `udf` in `triggerLowMemoryNullFault`). A PC in RAM (`0x1000xxxx`) or
an LR of `0xFFFFFFFx` means the core is older than that fix. If it
fails with no `FAULT:` line, treat the LPC safety nets as regressed: consult
[FastLED #3300](https://github.com/FastLED/FastLED/issues/3300),
[FastLED #3302](https://github.com/FastLED/FastLED/issues/3302), and
[ArduinoCore-LPC8xx #30](https://github.com/zackees/ArduinoCore-LPC8xx/pull/30)
before debugging unrelated AutoResearch transport layers.

### Common Options
- `--skip-lint` - Skip linting for faster iteration
- `--timeout <seconds>` - Custom timeout (default: 30s, with an advisory banner; `--no-timeout` disables it)
- `--help` - See all options

### Build Backend
`bash autoresearch` uses fbuild for all board compiles. Do not use board-specific legacy-backend fallback paths for compatibility issues; file board build compatibility problems at https://github.com/FastLED/fbuild/issues.

### 🚨 Deploy Backend: fbuild ONLY

`bash autoresearch` MUST NOT invoke flash tools directly. The build → deploy → run sequence is:

1. `fbuild build --environment <env>` — fbuild produces `firmware.bin`.
2. `fbuild deploy --environment <env>` — fbuild flashes the board.
3. autoresearch opens the VCOM and runs the RPC bench.

Steps 1 and 2 are both fbuild's responsibility. autoresearch is a bench-orchestration tool; it is not a flasher. If fbuild lacks a deployer for your target, file the gap at https://github.com/FastLED/fbuild/issues and let autoresearch fail loudly — do **not** add a `pyocd`/`lpc21isp`/`esptool`/etc. call from autoresearch as a "temporary" fallback. The wedge story on 2026-07-01 (LPC-Link2 CMSIS-DAP v1 firmware hanging pyocd's Windows HID for 8 minutes) is exactly the class of bug that happens when deployment is scattered instead of centralised. Full rule: `agents/docs/build-system.md` → "Deployment (flash / upload) is fbuild's job — ALWAYS". The nxplpc deployer (lpc21isp UART ISP path) shipped in FastLED/fbuild#595 and was refined in #923 + #928; `bash autoresearch lpc845 ...` flows through it via `fbuild deploy` and never touches CMSIS-DAP HID.

### 🚨 Device serial: fbuild's Rust monitor ONLY — NEVER raw pyserial

**Never open a device serial port with `pyserial` (`import serial; serial.Serial(...)`) in autoresearch, bench runners, or any CI code.** All device serial I/O goes through fbuild's native (Rust) serial monitor:

```python
from ci.rpc_client import RpcClient
from ci.util.serial_interface import create_serial_interface

iface = create_serial_interface(port)          # FbuildSerialAdapter (Rust) by default
client = RpcClient(port, serial_interface=iface)
await client.connect()
resp = await client.send("echo", args=[42])    # mandatory JSON-RPC id correlation
```

`create_serial_interface(...)` returns the fbuild-backed `FbuildSerialAdapter` unless `use_pyserial=True` is *explicitly* passed (which nothing in autoresearch should do). `RpcClient` on top of it gives correct framing, mandatory request-id correlation, retries, crash-trace decoding, and reconnect.

**Why the rule exists** (silicon-diagnosed 2026-07-04): the LPC845 SPI/UART bench runners were hand-rolling raw `pyserial` request/response loops. On Windows pyserial these were unreliable — replies were dropped roughly one-per-session (`in_waiting` under-reports, `reset_input_buffer()` before a write races the reply, byte-at-a-time reads straddle the port timeout). The firmware answered every RPC correctly; the *pyserial transport* lost them. Routing through `RpcClient`/fbuild's Rust monitor — the same path `ble.py`, `decode.py`, `driver_sweep.py`, and the coroutine tests already use — makes device serial deterministic.

The only sanctioned pyserial touch is fbuild's own `PySerialAdapter` fallback inside `ci/util/serial_interface.py` (selected only via `use_pyserial=True`) and the DTR-reset helper there. Application/bench code must go through `create_serial_interface` + `RpcClient`. See also `agents/docs/python-standards.md` → "Device serial".

**`Could not connect to <port>: daemon WebSocket attach/handshake timed out`** (#5271, FastLED/fbuild#2095). fbuild 2.5.52 fixed the original `session closed` attach failure. The daemon's board-family lookup no longer counts against its 3 s `open_port` cap (FastLED/fbuild#2089), and the client now reports the daemon's own reason, `daemon rejected serial attach: ...`, instead of `session closed` (FastLED/fbuild#2083, #2084). A rejection is definitive (for example, another workflow's exclusive lease), so it is not retried. Read its reason, then the daemon log. What remains is the client's 5 s WebSocket handshake timeout on a CPU-starved host. On the LPC845-BRK, 0 of 133 attaches failed at the host's own load (18-97). With CPU hogs added, 11 of 16 failed at load 73-106 and 54 of 56 failed at load 106-148. `NativeFbuildSerialAdapter.connect()` retries that one error once, after 1 s, without restarting the daemon, and prints `[serial] attach ... retrying`. A lost daemon gets one restart instead. Each of the two happens at most once, so an attach makes at most 3 attempts. `RpcBench` reports the whole error chain on a failed attach, with the retried attempt as a note. If both attempts time out, the host is starved: check `uptime` before blaming the firmware.

### Synthesised `platformio.ini` (no root dependency)

Since #3281, `bash autoresearch` synthesises its own `.build/fbuild/<board>/platformio.ini` from `ci/boards.py` before launching fbuild — the same pattern `bash compile` already uses. **Root `./platformio.ini` is NOT consulted in the default path.** The staged tree under `.build/fbuild/<board>/` contains:

- `platformio.ini` — generated from the resolved board's `ci/boards.py` entry.
- `src/sketch/` — populated by copying `examples/AutoResearch/`.

Board selection happens in this order:
1. Positional environment (`bash autoresearch esp32c6 ...`) — synthesised immediately at parse time.
2. `--env <name>` — same as positional.
3. `--lcd` / `--lcd-spi` / `--lcd-rgb` — implies `esp32s3` / `esp32p4`; synthesised immediately.
4. Auto-detect from attached USB device — synthesis deferred until after `detect_attached_chip()`.


```bash
bash autoresearch esp32c6 --parlio
```

For Teensy 4.x validation, always use the synthesised fbuild path:

```bash
bash autoresearch teensy41 --object-fled --tx-pin 8 --rx-pin 9 --timeout 120
```

### Strip Size Configuration
Configure LED strip sizes for autoresearch testing via JSON-RPC:
```bash
# Use strip size presets
bash autoresearch --parlio --strip-sizes small         # 100, 500 LEDs
bash autoresearch --rmt --strip-sizes medium           # 300, 1000 LEDs
bash autoresearch --spi --strip-sizes large            # 500, 3000 LEDs

# Use custom strip sizes (comma-separated LED counts)
bash autoresearch --parlio --strip-sizes 100,300       # Test with 100 and 300 LED strips
bash autoresearch --rmt --strip-sizes 100,300,1000     # Test with 100, 300, and 1000 LED strips
bash autoresearch --lcd --strip-sizes 500              # Test with single 500 LED strip

# Combined configuration
bash autoresearch --all --strip-sizes 100,500,3000
```

**Strip Size Presets:**
- `tiny` - 10, 100 LEDs
- `small` - 100, 500 LEDs
- `medium` - 300, 1000 LEDs
- `large` - 500, 3000 LEDs
- `xlarge` - 1000, 5000 LEDs (high-memory devices only)

Without `--strip-sizes`, each lane has 100 LEDs.

### Lane Configuration
Configure number of lanes for autoresearch testing via JSON-RPC:
```bash
# Test with specific lane count
bash autoresearch --parlio --lanes 2                   # Test with exactly 2 lanes
bash autoresearch --lcd --lanes 4                      # Test with exactly 4 lanes

# Test with lane range
bash autoresearch --rmt --lanes 1-4                    # Test with 1 to 4 lanes (tests all combinations)
bash autoresearch --spi --lanes 2-8                    # Test with 2 to 8 lanes

# Set per-lane LED counts (currently broken, see below)
bash autoresearch --lcd --lane-counts 100,200,300      # 3 lanes with 100, 200, 300 LEDs per lane
bash autoresearch --parlio --lane-counts 50,100        # 2 lanes with 50 and 100 LEDs per lane

# Combined with strip sizes
bash autoresearch --lcd --lanes 2 --strip-sizes 100,300  # 2 lanes, strips of 100 and 300 LEDs
```

**Default:** 1 lane.

`--lane-counts` currently sends the `setLaneSizes` RPC, which the firmware no longer binds (see "Not bound" below), so the call fails.

### Color Pattern Configuration
Configure custom RGB color pattern for autoresearch testing:
```bash
# Custom color patterns (hex RGB format)
bash autoresearch --parlio --color-pattern ff00aa      # Pink color (RGB: 255, 0, 170)
bash autoresearch --rmt --color-pattern 0x00ff00       # Green color (RGB: 0, 255, 0)
bash autoresearch --lcd --color-pattern 112233         # Dark blue (RGB: 17, 34, 51)

# Combined with lane configuration
bash autoresearch --parlio --lane-counts 100,200 --color-pattern ff0000  # 2 lanes, red color
```

**Note:** `--color-pattern` sends the `setSolidColor` RPC, which the AutoResearch firmware does not currently bind, so the call fails until that binding is added.

### Error Handling
If you run `bash autoresearch` without specifying a driver or special mode, it
runs GPIO-only board bring-up. Use this intentionally for first contact with a
new board or when validating the build/deploy/serial/RPC path before a driver
bench.

```bash
bash autoresearch                       # Auto-detect device, GPIO-only bring-up
bash autoresearch teensy41              # Known environment, GPIO-only bring-up
bash autoresearch lpc845 --upload-port COM10 --timeout 120s --skip-lint
```

Use a driver or special-mode flag when the claim is about a specific subsystem:

```bash
bash autoresearch esp32s3 --parlio
bash autoresearch --rmt --spi
bash autoresearch --all
bash autoresearch lpc845 --uart --upload-port COM10 --timeout 120s --skip-lint
```

### What bash autoresearch Does
1. **Lint** - Catches ISR errors and code quality issues (skippable with --skip-lint)
2. **Compile** - Builds for attached device
3. **Upload** - Flashes firmware to device
4. **Monitor** - AutoResearch output with smart pattern matching
5. **Report** - Exit 0 (success) or 1 (failure) with detailed feedback

### Runtime Driver Selection
Driver selection happens at runtime via JSON-RPC (no recompilation needed). You can instantly switch between drivers or test multiple drivers without rebuilding firmware.

### Interpreting Output Cutoff as Device Crash
**DIRECTIVE:** If the serial output is abruptly cut off mid-test (no `TEST_COMPLETED_EXIT_OK` or `TEST_COMPLETED_EXIT_ERROR`), **assume the device crashed**. This applies even when there is no stack trace or panic message — some crashes (e.g., hardware watchdog, power brownout, DMA corruption) produce no diagnostic output.

**When a crash is suspected without a stack trace:**
1. Investigate whether a stack trace dumper / crash handler is implemented for the target platform
2. If no crash handler exists, attempt to implement one (e.g., ESP32 `esp_system` panic handler, custom `abort()` hook)
3. If implementing a crash handler, leave a `;` comment in `platformio.ini` documenting the investigation outcome (comment-only lines are exempt from the root-file lockdown; any other added line is not, see `build-system.md`)
4. Re-run the failing test to capture the stack trace
5. If the crash handler cannot be implemented, document the limitation in the test results

### Why bash autoresearch instead of bash debug
- Pre-configured patterns catch hardware failures automatically
- Designed for automated testing and AI feedback loops
- Prevents false positives from ISR hangs and device crashes
- Comprehensive test matrix (48 test cases across drivers/lanes/sizes)
- Runtime driver selection (no recompilation needed)

**When to use `bash debug` (advanced):**
For custom sketches requiring manual pattern configuration. See Device Debug section below.

## Device Debug (Manual Testing)
`bash debug <sketch>` - Low-level tool for custom device workflows:

**Simple example:**
```bash
bash debug MySketch --expect "READY"
```

**Complex example:**
```bash
bash debug MySketch --expect "INIT OK" --expect "TEST PASS" --fail-on "PANIC" --timeout 2m
```

For full documentation, see `uv run ci/debug_attached.py --help`

## JSON-RPC AutoResearch Protocol (Advanced)

**JSON-RPC AS A SCRIPTING LANGUAGE**: The autoresearch system uses JSON-RPC as a **scripting language** for hardware testing with fail-fast semantics:

### Fail-Fast Model
- All test orchestration happens via JSON-RPC commands and responses
- Text output (FL_PRINT, FL_WARN) is for human diagnostics ONLY
- Python code never greps serial output for control flow decisions
- Tests exit immediately on pass/fail (no timeout waiting)

### Example JSON-RPC Test Script
```python
import asyncio

from ci.rpc_client import RpcClient


async def main() -> int:
    async with RpcClient("/dev/ttyUSB0") as client:
        # Pre-flight check (testGpioConnection expects [txPin, rxPin])
        result = await client.send("testGpioConnection", args=[1, 2])
        if not result["connected"]:
            return 1  # Fail-fast: hardware not connected

        # Run a single-driver test (ASYNC: final response arrives via sendAsyncResponse)
        result = await client.send("runSingleTest", args={
            "driver": "PARLIO",
            "laneSizes": [100],
            "pattern": "MSB_LSB_A",
            "pinTx": 1,  # the pins probed above
            "pinRx": 2,
        })
        # "success" means the command ran; "passed" is the test verdict
        return 0 if result["success"] and result["passed"] else 1


raise SystemExit(asyncio.run(main()))
```

### EXTENSIBLE TESTING
The autoresearch system uses bidirectional JSON-RPC over serial for hardware-in-the-loop testing. This protocol enables AI agents to:
- Test LED drivers without recompilation (runtime driver selection)
- Add new test functionality by extending the JSON-RPC API
- Configure variable lane sizes and test patterns programmatically

### Discovering the live RPC surface
The firmware is the source of truth, so ask the device instead of relying on a hand-written method list:

- `rpc.discover` (built-in, not compiled on low-memory targets) — returns every bound method as `{schema: [[name, returnType, [[param, type], ...], mode], ...]}`. Only this list is live.
- `help` (no args) — returns `{success, totalFunctions, functions}`, where `functions` is an array of `{name, phase, args, returns, description}`. This is a fixed table in the firmware: use it for descriptions, not to decide what is callable. It still lists methods that are not bound, such as `setDrivers` and `reset`, which return `-32601`.

```python
import asyncio

from ci.rpc_client import RpcClient


async def list_rpcs() -> None:
    async with RpcClient("/dev/ttyUSB0") as client:
        for name, returns, params, *_ in (await client.send("rpc.discover", args=[]))["schema"]:
            print(f"{name:<28}  {params} -> {returns}")


asyncio.run(list_rpcs())
```

### JSON-RPC Commands (current `bind()` registrations)

Source of truth: `examples/AutoResearch/AutoResearchRemote.cpp` `mRemote->bind("...")` calls. Re-derive this table from `rpc.discover` rather than memorizing it.

**Phase 1 — Status & basic control**

| Command | Args | Returns |
|---------|------|---------|
| `status` | `[]` | `{ready, pinTx, pinRx}` |
| `ping` | `[]` | `{success, message:"pong", timestamp, uptimeMs}` |
| `drivers` | `[]` | `[{name, priority, enabled}, ...]` |
| `debugTest` | any | `{success, received: <args>}` (echoes args; used to validate RPC plumbing) |
| `setDebug` | `[bool]` | `{success}` (toggle verbose logging) |
| `help` | `[]` | `{success, totalFunctions, functions: [{name, phase, args, returns, description}, ...]}` |

**Phase 2 — Pin configuration & GPIO probe**

| Command | Args | Returns |
|---------|------|---------|
| `getPins` | `[]` | `{success, txPin, rxPin, defaults:{txPin,rxPin}, platform}` |
| `setTxPin` | `[pin]` | `{success, txPin}` |
| `setRxPin` | `[pin]` | `{success, rxPin}` |
| `setPins` | `[txPin, rxPin]` | `{success, txPin, rxPin}` |
| `testGpioConnection` | `[txPin, rxPin]` | `{success, connected, rxWhenTxLow, rxWhenTxHigh, message}` |
| `findConnectedPins` | `[]` or `[{startPin, endPin, autoApply}]` (all optional) | `{success, found, txPin, rxPin, autoApplied, testedPairs}` (or `{error, message}` on invalid range) |
| `findConnectedPins` (LPC low-memory build) | `[]` | String `pairs=<tx>><rx>[od] ...;stuck=<pin><H\|L\|X> ...;skip=<pin>:<reason> ...;od=<pin> ...`. Every pin is tested against every other pin with `fl::pinMode`/`digitalWrite`/`digitalRead`: a released-TX control read, then TX Low against the RX pull-up and TX High against the RX pull-down. `od` marks an LPC845 open-drain driver (P0_10/P0_11, sink only); those pads are never the observed end. `--pin-toggle-rx`, `--ws2812-loopback` and `--pwm-dma-cl` run it and pick the pair (`ci/autoresearch/lpc_pin_scan.py`). |

**Phase 3 — Tests (ASYNC; final response via `sendAsyncResponse`)**

| Command | Args | Returns |
|---------|------|---------|
| `runSingleTest` | `{driver, laneSizes, pattern?, timing?, iterations?}` | `{success, passed, totalTests, passedTests, duration_ms, driver, laneCount, laneSizes, pattern, firstFailure?}` |
| `runParallelTest` | `{drivers:[{driver, laneSizes}, ...], pattern?, iterations?, timing?}` | `{success, passed, duration_ms, show_duration_us, drivers:[...], rx_validation_attempted, rx_validation_passed}` |

RP UART `runSingleTest` responses also carry a typed diagnostic bundle:
`rpUartStartAttempted:boolean`, `rpUartStartSucceeded:boolean`,
`rpUartEncodedSize:nonnegative integer`,
`rpUartActualBaud:nonnegative integer`, and `rpUartLastError:string`.
`bash autoresearch` validates this contract and prints the bundle for both
passing and failing UART tests so a zero-capture failure preserves its
configuration, baud, encoding, or DMA-start cause.

**Phase 4 — Utility & benchmarks**

| Command | Args | Description |
|---------|------|-------------|
| `testSimd` | `[]` | Run comprehensive SIMD validation suite |
| `testSimdBenchmark` | `[{iterations}?]` | Benchmark float vs s16x16 vs s16x16x4 multiply |
| `wave8ExpandBenchmark` | `[]` | Wave8 expansion ns/byte micro-bench (#2526) |
| `parlioEncodeBenchmark` | `[]` | Full PARLIO encode_us bench (#2539) |
| `parlioStreamValidate` | `[...]` | PARLIO stream validation against reference |
| `dualSpiHostLoopback` | `[{activeHost:2 or 3, dummyFirst:bool}]` | On ESP32 boards with two SPI hosts, register a measured APA102 output and a dummy output, then verify eight measured frames |
| `testAsync` | `[]` | Async framework smoke test |
| `testNoSerial` | `[]` | Minimal RPC plumbing check (no Serial writes) |

**Phase 5 — Networking / OTA / BLE / decode**

`startNetServer`, `startNetClient`, `runNetClientTest`, `runNetLoopback`, `stopNet`, `startOta`, `stopOta`, `startBle`, `stopBle`, `bleStatus`, `decodeFile(data:bytes, ext:string)`.

**Phase 6 — Coroutine framework tests**

`testCoroutineBasic`, `testCoroutineStop`, `testCoroutineConcurrent`, `testCoroutineAwait`, `testCoroutineAwaitError`, `testCoroutinePromiseCallbacks`, `testCoroutinePromiseCatchCallback`, `testCoroutineChainedAwait`, `testCoroutineAll`.

**Not bound (historical):** `runTest`, `setDrivers`, `setLaneRange`, `setStripSizes`, `configure`, `setLaneSizes`, `setLedCount`, `setPattern`, `setShortStripSize`, `setLongStripSize`, `setStripSizeValues`, `getState`, `reset`. These names appear in the firmware-side `help` manifest as historical hints but currently return `-32601 Method not found`. Use `runSingleTest` / `runParallelTest` with the inline config shape above.

### `runSingleTest` example (streaming JSONL)
```json
// Device emits ready event after setup:
RESULT: {"type":"ready","ready":true,"setupTimeMs":2340,"testCases":48,"drivers":3}

// Send:
{"function":"runSingleTest","args":{"driver":"PARLIO","laneSizes":[100,100],"pattern":"MSB_LSB_A"}}

// Receive (streaming JSONL):
REMOTE: {"success":true,"streamMode":true}
RESULT: {"type":"test_start","driver":"PARLIO","totalLeds":200}
RESULT: {"type":"test_complete","passed":true,"totalTests":4,"passedTests":4,"durationMs":2830}
```

### Variable Lane Configurations
```python
# Inside an `async with RpcClient(...)` block.
# Uniform: all lanes same size — pass identical entries
await client.send("runSingleTest", args={"driver": "RMT", "laneSizes": [100]*4, "pattern": "MSB_LSB_A"})

# Asymmetric: different sizes per lane
await client.send("runSingleTest", args={"driver": "PARLIO", "laneSizes": [300, 200, 100, 50], "pattern": "SOLID_RGB"})
```

### Extending the Protocol
The JSON-RPC architecture allows agents to easily add new test functionality:
1. Add a `mRemote->bind("yourMethod", ...)` registration in `examples/AutoResearch/AutoResearchRemote.cpp`.
2. Add a matching entry to the `help` handler (same file) so the manifest stays self-describing.
3. Client code can then call it via `await rpc_client.send("yourMethod", args=...)` — no Python wrapper required.

**Files**:
- `examples/AutoResearch/AutoResearchRemote.cpp` — firmware RPC handlers (source of truth)
- `ci/rpc_client.py` — minimal `send(method, args)` client used in examples above
- `ci/autoresearch_agent.py` / `ci/autoresearch_loop.py` — higher-level wrapper. NOTE: parts of this wrapper still call legacy RPC names (`configure`, `runTest`, `getState`, `reset`) that are no longer bound — prefer `rpc_client` until the wrapper is reconciled.

## FlexIO RX Backend (Teensy 4 — opt-in)

A second RX capture backend exists for the Teensy 4.x family alongside the default FlexPWM path. It uses the iMXRT1062 **FLEXIO1** peripheral with a 16-bit timer in edge-restart mode and an eDMA shifter for raw inter-edge tick capture. Brought up across PRs #2765 (skeleton), #2766 (FLEXIO1 hardware), #2767 (square-wave bench), and #2769 (ObjectFLED loopback) per the [#2764](https://github.com/FastLED/FastLED/issues/2764) plan.

**Research code: do not rely on it for captures.** Later work ([#3066](https://github.com/FastLED/FastLED/issues/3066)) found that FlexIO cannot latch a timer count on a pin edge; see the warning at the top of `src/platforms/arm/teensy/teensy4_common/rx_flexio_channel.cpp.hpp`. Use FlexPWM.

### Selecting the backend

Opt in explicitly. `RxBackend::PLATFORM_DEFAULT` still resolves to FlexPWM, so existing AutoResearch flows are untouched:

```cpp
// C++ from a sketch — explicit RxBackend
#include "fl/channels/rx/channel.h"
#include "fl/channels/rx/config.h"

// inside a function:
fl::RxChannelConfig cfg(rx_pin, fl::RxBackend::FLEXIO);
auto rx = fl::RxChannel::create(cfg);
```

Raw pyserial RPC scripts are diagnostics only. They are not acceptance criteria for Teensy ObjectFLED/FlexIO bring-up, and they must not be open while `bash autoresearch` owns the port.

### Pin support

Phase 1B ships with a minimal pin map (`kFlexIo1Pins[]` in `src/platforms/arm/teensy/teensy4_common/rx_flexio_channel.cpp.hpp`). The first entry covers the dev-bench GPIO 3↔4 jumper used to validate the bring-up:

| Teensy pin | FLEXIO1 input | IOMUXC `SW_MUX_CTL` | IOMUXC `SW_PAD_CTL` |
|---|---|---|---|
| 4 | `FLEXIO1_FLEXIO06` (ALT4) | `0x401F802C` | `0x401F821C` |

Adding a pin: append a row mapping its Teensy digital number to its FLEXIO1 input index and the matching IOMUXC offsets. The pad config is set to ALT4 + 100 kΩ pull-up keeper + hysteresis for clean edge detection.

### Peripheral resource budget

| Resource | Use |
|---|---|
| FLEXIO1 Shifter 0 | Receive-mode, PINSEL = mapped FLEXIO1 input |
| FLEXIO1 Timer 0 | 16-bit counter, TRGSEL = `2*pin+1`, TIMRST = trigger-rising |
| eDMA channel | Auto-allocated by `DMAChannel` |
| `DMAMUX_SOURCE_FLEXIO1_REQUEST0` | DMA request driven by Shifter 0 status flag |
| FLEXIO1 functional clock | PLL3_PFD3 (480 MHz) / PRED=2 / PODF=2 → ~120 MHz (~8.3 ns/tick) |
| FlexIO **2** | Untouched — owned by the existing FastLED WS2812 TX driver (`flexio_driver.cpp.hpp`) |
| FlexIO **3** | Untouched — free for future use |

### Verification

- **`flexioRxBenchmark`** — diagnostic RPC that drives a square wave via `analogWriteFrequency` and reports per-period mean / sigma / min / max nanoseconds. The raw script is useful for investigation only; acceptance must be routed through canonical `bash autoresearch`.
- **`flexioObjectFledTest`** — diagnostic RPC that drives a WS2812 pattern via `Bus::FLEX_IO` slot 0 and decodes the captured edge stream against `TIMING_WS2812B_V5`. The raw `ci/autoresearch/test_flexio_rx_objectfled.py` script is not an acceptance path; use it only when deliberately debugging outside a canonical run, and close it before `bash autoresearch`.

`RxBackend::PLATFORM_DEFAULT` switching from FlexPWM to FlexIO on Teensy 4 is intentionally **deferred** to a follow-up PR — keeps the bench-validation surface small and the existing FlexPWM-based AutoResearch flows untouched until both backends are equally exercised.
