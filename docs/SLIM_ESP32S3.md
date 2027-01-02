# Slimming the FastLED ESP32-S3 binary

A reference page for users who want to shrink their FastLED release-build flash footprint on ESP32-S3 (and to a large extent ESP32-S2, ESP32-C3, ESP32-C6, ESP32-H2, ESP32-P4 — anywhere the Arduino-ESP32 + ESP-IDF stack is in play).

Every knob on this page is **opt-in via a build flag or sdkconfig override**. There are no source-level changes a user has to make.

## TL;DR

```ini
; platformio.ini — drop-in starter for the smallest possible FastLED esp32-s3 build
[env:esp32s3-slim]
platform = espressif32
board = esp32-s3-devkitm-1
framework = arduino
build_flags =
    -DFASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT=1
    ; FL_LOG_LEVEL defaults to 0 (no logs) in release builds (NDEBUG,
    ; #2890) and to 1 (FL_ERROR only, FL_WARN compiled out; #4712)
    ; otherwise. -DFL_LOG_LEVEL=2 restores full logs.
board_build.sdkconfig_defaults =
    sdkconfig.defaults
    <path-to-installed-framework-arduinoespressif32>/tools/sdkconfig.defaults.esp32s3
    ${PROJECT_LIBDEPS_DIR}/${PIOENV}/FastLED/tools/sdkconfig_for_smallest_fastled.defaults
```

**Note:** fbuild rejects the sdkconfig overlay for Arduino builds
([FastLED/fbuild#1499](https://github.com/FastLED/fbuild/pull/1499)); the
`board_build.sdkconfig_defaults` lines only apply to toolchains that honor them.

Current sizes are in [Current measurements](#current-measurements): the default `Blink` is 321,296 B and the chip-report flag brings it to 316,352 B. The overlay has no current number; against the June 2026 tree it took `Blink` from 339,962 B to 280,738 B. Projects that don't use Bluetooth can also uncomment `CONFIG_BT_ENABLED=n` in the overlay (projected at about 15 KB).

## Baseline & how to measure

| Quantity | Value | Source |
|---|---:|---|
| ESP32-S3 NEOPIXEL Blink baseline (pre-#2886) | 388,380 B flash | `bash bloat esp32s3 --top 25` against pre-Stage-1 master |
| Current default-flag build (post-Stage-1 + recent micro-optimizations) | **339,962 B flash** (−48,418 B / −12.5 %) | measured 2026-06-07 against `master @ f43f76701a` |
| **Stage 3 overlay alone (`tools/sdkconfig_for_smallest_fastled.defaults`)** | **280,738 B flash** (−107,642 B / −27.7 %) | measured 2026-06-07 — **hits the #2886 end goal at row 2 with one knob** |
| Stage 6 target | ≤ 280,000 B (−28 %) | #2886 goal |

To measure your own build: `bash bloat esp32s3 --build` then `jq '.total_flash' .build/symbols/esp32s3/report.json`. Tool details live in [`agents/docs/binary-size-analysis.md`](../agents/docs/binary-size-analysis.md).

## Current measurements

Default ESP32-S3 `Blink`, Arduino 3.3.11 / IDF 5.5.5, fbuild, measured 2026-12-24
with `uv run python tests/measure_esp32s3_opt_ins.py --config all`. The savings in
the next table were measured against older baselines; where the two disagree, use
these numbers.

| Build | `firmware.bin` | Delta |
|---|---:|---:|
| Default | 321,296 B | — |
| `FASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT=1` | 316,352 B | −4,944 B |
| `FL_RMT_STATIC_ALLOCATION=1` | 318,960 B | −2,336 B |
| `FASTLED_DISABLE_SPI_CHIPSETS=1` | 321,296 B | 0 B |
| `FASTLED_DISABLE_UCS7604=1` | 321,296 B | 0 B |
| `FASTLED_DISABLE_DYNAMIC_DRIVER=1` | 321,296 B | 0 B |
| `FASTLED_DISABLE_CHANNEL_EVENTS=1` | 321,296 B | 0 B |

The four `FASTLED_DISABLE_*` flags no longer shrink an `addLeds<>()` sketch,
because the default build already links none of the code they remove. The sdkconfig
overlay has no current number: fbuild rejects it for Arduino builds
([FastLED/fbuild#1499](https://github.com/FastLED/fbuild/pull/1499)).

## Release-build flash savers (in priority order)

| # | Lever | How to enable | Savings | Status | PR |
|---:|---|---|---:|:---:|---|
| 1 | `FASTLED_LOG_VERBOSITY=0` | **Default on release builds** (NDEBUG); `-DFL_LOG_LEVEL=2` (or legacy `-DFASTLED_LOG_VERBOSITY=1`) to restore | **−37,812 B from this flag alone** + post-Stage-1 cascade (see below) totalling **≈ −50,391 B** (388,380 → 337,989 B on master post-#2957) | ✅ | #2890 + cascade |
| 2 | `tools/sdkconfig_for_smallest_fastled.defaults` | `board_build.sdkconfig_defaults` in `platformio.ini`. **Includes `CONFIG_NEWLIB_NANO_FORMAT=y`** which drops the standard newlib printf cluster — see Stage 3 detail below. | **−59,224 B measured** (339,962 → 280,738 B on `f43f76701a`) | ✅ | #2896 + #2915 |
| 3 | `-DFL_RMT_STATIC_ALLOCATION=1` | `build_flags`; one fixed FastLED TX strip initialized in `setup()`, with no late add/remove, pin/timing reconfiguration, or RMT5 RX allocation | **−4,395 B symbol flash, −108 B RAM** versus the default dynamic Blink build; see the isolated before/after audit below | ✅ | PR #2846; issue #4567 |
| 4 | `-DFASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT=1` | `build_flags`; replaces the Arduino-ESP32 chip-report printers with empty ones | **−4,944 B measured** (321,296 → 316,352 B `firmware.bin`) | ✅ | #2894, #2886 |
| 5 | `CONFIG_BT_ENABLED=n` | uncomment the situational block in `tools/sdkconfig_for_smallest_fastled.defaults` | ~15 KB (if currently on) | 📊 | — |
| 6 | `-DFASTLED_DISABLE_SPI_CHIPSETS=1` | `build_flags`; removes the SPI encoders that `EncoderAvailability` hands to a `Channel` built from a `ChannelConfig`. **Constraint:** clockless-only for those channels; a SPI `ChannelConfig` channel under this flag silently emits nothing. | ~1.0-1.2 KB | 📊 | #2913 |
| 7 | `-DFASTLED_DISABLE_UCS7604=1` | `build_flags`; removes the UCS7604 encoder that `EncoderAvailability` hands to a `Channel` built from a `ChannelConfig`. **Constraint:** a UCS7604 `ChannelConfig` channel under this flag silently emits nothing. | **−3,804 B measured** (339,962 → 336,158 B; 6-9× projection) | ✅ | #2920 |
| 8 | `-DFASTLED_DISABLE_DYNAMIC_DRIVER=1` | `build_flags`; gates out `Channel::resolveDynamicDriver()` and its `ChannelManager::findDriverByName` / `selectDriverForChannel` lookup chain. **Constraint:** legacy `addLeds<>` flow only (every `addLeds<>` flavor pre-binds in its ctor). Channels created via manager-based `Channel::create(cfg)` without pre-binding silently emit nothing. | **−937 B measured** (339,962 → 339,025 B) | ✅ | #2926 |
| 9 | `-DFASTLED_DISABLE_CHANNEL_EVENTS=1` | `build_flags`; replaces the `fl::function_list` event slots in `fl::ChannelEvents` with no-op fallbacks. **Constraint:** user-registered listeners via `events.onChannelXxx.add(...)` are silently dropped — the registration compiles (returns -1) but the callback never fires. | **−8,034 B measured** (339,962 → 331,928 B; 4-8× projection) | ✅ | #2931 |

**Legend:** ✅ measured against a recorded baseline · 📊 projected from the top-25 symbol attribution in #2886.

Row 1 is empirically confirmed by the 2026-06-06 audit (see the [#2886 audit comment](https://github.com/FastLED/FastLED/issues/2886#issuecomment-4641413123) and the Stage 6 gate baseline at `tests/data/esp32s3_bloat_baseline.txt`). Rows marked 📊 stay projected until a measured build with their flag / overlay enabled is recorded.

> **Row 1 cascade.** PRs #2908/#2911/#2918/#2925/#2929/#2943/#2951/#2953 stacked
> diagnostic-only cold-helper gates on top of #2890's Stage 1. Each individually
> projected 100-800 B; several exceeded projection 4-10× thanks to dead-strip
> cascades on supporting template machinery (notably #2918 −2,235 B, #2925
> −3,937 B, #2929 −870 B, #2943 −1,845 B). Cumulative measured saving on top of
> Stage 1: **−12,603 B**, bringing the total from the pre-Stage-1 baseline to
> **≈ −50 KB / −13%**.

## Per-stage detail

### 1. `FASTLED_LOG_VERBOSITY=0` (the big one)

**Mechanism:** `src/fl/log/log.h` resolves `FL_LOG_LEVEL` (0 = off, 1 = errors only, 2 = full) as `FASTLED_TESTING` → 2, explicit `FL_LOG_LEVEL`, legacy `FASTLED_LOG_VERBOSITY` (0 → 0, ≥1 → 2), `NDEBUG` → 0, otherwise → 1. Since #4712 the non-release default (1) already compiles out `FL_WARN` / `FL_INFO` / `FL_DBG`, so most of the pool below is gone without any flag; level 0 additionally drops `FL_ERROR` / `FL_PRINT`. At level 0 the `FL_WARN` / `FL_INFO` / `FL_ERROR` / `FL_PRINT` / `FL_DBG` macros expand to `do {} while(0)`, so the optimizer drops the formatted-stream operator chain and the linker drops every literal carried with it.

**Where the savings come from (per #2886 top-25):**

- ~58 KB from the `ClocklessIdf5` ctor's transitive `FL_WARN` rodata pool (`channel_driver_rmt.cpp.hpp`, `rmt_memory_manager.cpp.hpp`, `manager.cpp.hpp`, `channel.cpp.hpp`).
- Additional ~5-10 KB scattered across smaller call sites (`createChannel`, `reconfigureForNetwork`, `handleAllocateTxFailure`, `Rmt5EncoderImpl::initialize`).

**To restore full logs** (e.g. for field debugging): add `-DFL_LOG_LEVEL=2` (or the legacy `-DFASTLED_LOG_VERBOSITY=1`) to `build_flags`.

**To force off on a non-release build** (e.g. measuring savings without an NDEBUG rebuild): add `-DFASTLED_LOG_VERBOSITY=0` to `build_flags`.

### 2. `tools/sdkconfig_for_smallest_fastled.defaults`

**Mechanism:** ESP-IDF sdkconfig overlay applied via `board_build.sdkconfig_defaults`. The overlay flips five knobs:

| Knob | Disables | Savings |
|---|---|---:|
| `CONFIG_NEWLIB_NANO_FORMAT=y` | standard newlib printf cluster (`_vfprintf_r`, `_svfprintf_r`, `_svfiprintf_r`, `_vfiprintf_r`, `_dtoa_r`, `get_arg$isra$0`) | **~20-30 KB** |
| `CONFIG_ESP_COREDUMP_ENABLE_TO_FLASH=n` | libespcoredump (top-25 rows #18 + #25) | ~8 KB |
| `CONFIG_LOG_DEFAULT_LEVEL=ESP_LOG_NONE` | libesp_diagnostics + IDF log strings (row #19) | ~3 KB |
| `CONFIG_BOOTLOADER_LOG_LEVEL_NONE=y` | bootloader-stage UART chatter | ~1 KB |
| `CONFIG_ESP_SYSTEM_PANIC_PRINT_HALT=y` | panic-time backtrace formatter | ~1-2 KB |

The overlay file at [`../tools/sdkconfig_for_smallest_fastled.defaults`](../tools/sdkconfig_for_smallest_fastled.defaults) carries the full per-knob commentary inline.

**`CONFIG_NEWLIB_NANO_FORMAT=y` constraint:** nano printf has no `%f` / `%lf` / `%lld` / positional-arg support. Sketches that print floating-point values via printf will see literal format specifiers in the output instead of the formatted number. Most LED installations don't print floats; if yours does, either drop the overlay entirely or layer your own sdkconfig overlay AFTER FastLED's with `CONFIG_NEWLIB_NANO_FORMAT=n` to override.

**`CONFIG_BT_ENABLED=n`** is shipped as a commented-out situational block — uncomment only if your sketch doesn't use BLE/BT (another ~15 KB).

### 3. `FL_RMT_STATIC_ALLOCATION=1`

**Mechanism:** Compile-time static mode removes adaptive network planning and channel reconfiguration paths, and uses a one-record `fl::vector_fixed` allocation ledger. This mode is for exactly one FastLED TX strip, initialized in `setup()`; do not use it with late `addLeds()`, `removeLeds()`, runtime pin/timing reconfiguration, or RMT5 RX allocation through the manager. The preferred spelling is `FL_RMT_STATIC_ALLOCATION`; `FASTLED_RMT_STATIC_ALLOCATION` remains a compatibility alias.

**Safety:** This flag is a contract, not a runtime guard. If the sketch adds or removes LEDs after setup, uses more than one RMT TX channel, or needs RMT5 RX accounting, keep static mode disabled.

**Isolated before/after audit:** ESP32-S3 `Blink`, `xtensa-esp-elf-gcc 14.2.0`, same fbuild setup, measured 2026-09-24. The base is the pre-ledger source at `origin/master` (`e9266b5`; the measurement worktree differs only in the unrelated bloat-baseline data file). `bash bloat esp32s3 --no-summary` totals are symbol-attributed sizes; firmware bytes are the built `firmware.bin` file size.

| Mode | Metric | Before | After | Delta |
|---|---|---:|---:|---:|
| Dynamic (default) | Symbol flash | 374,098 B | 374,044 B | −54 B |
| Dynamic (default) | Symbol RAM | 41,339 B | 41,339 B | 0 B |
| Dynamic (default) | Symbol count | 4,137 | 4,137 | 0 |
| Dynamic (default) | `firmware.bin` | 424,800 B | 424,736 B | −64 B |
| Static (`FL_RMT_STATIC_ALLOCATION=1`) | Symbol flash | 369,723 B | 369,649 B | −74 B |
| Static (`FL_RMT_STATIC_ALLOCATION=1`) | Symbol RAM | 41,339 B | 41,231 B | −108 B |
| Static (`FL_RMT_STATIC_ALLOCATION=1`) | Symbol count | 4,121 | 4,127 | +6 |
| Static (`FL_RMT_STATIC_ALLOCATION=1`) | `firmware.bin` | 419,904 B | 420,096 B | +192 B |

The ledger change saves 108 B of symbol RAM in static mode; symbol flash falls by 74 B, but the whole `firmware.bin` grows by 192 B, so this is not a firmware-file flash reduction. Per-symbol, `ChannelEngineRMTImpl::configureChannel` (378 B) disappears and the `ClocklessIdf5` constructor shrinks by 76 B. The static rollback path adds a 102 B `RmtMemoryManager::rollbackAllocation` symbol plus fixed-vector helpers, accounting for most of the offsetting code. The `RmtMemoryManager` singleton's RAM symbol falls from 176 B to 68 B. Dynamic mode has no RAM or symbol-count regression, and its whole firmware is 64 B smaller.

### 4. `FASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT=1`

**Mechanism:** `src/extras/suppress_arduino_chip_debug_report.cpp.hpp` provides empty weak definitions of `printBeforeSetupInfo()` and `printAfterSetupInfo()`, and a `shouldPrintChipDebugReport()` that returns false. The core only calls them when `shouldPrintChipDebugReport()` returns true, which it does not by default, but that hook is weak, so the compiler cannot drop the calls and the printers stay linked. With the flag set, the linker finds FastLED's definitions before it reaches the core archive and never extracts the vendor object. If a toolchain links the core first, the vendor printers stay and nothing breaks.

**Why not on by default?** Users can turn the report on, with a debug core log level or by defining the hook, to investigate brownouts, wake-up sources or PSRAM detection. The flag empties the printers in both cases. FastLED's shim defines the hook itself, so do not define your own alongside the flag.

## Situational notes

- **Stages 1+2 stack with `FL_RMT_STATIC_ALLOCATION`** — they target different parts of the binary (the FL_WARN string pool and the Arduino chip report vs. the dynamic RMT scaffolding). Combining all three is the smallest-build path.
- **The sdkconfig overlay only fires if your project's `sdkconfig_defaults` references it.** Adding the overlay file to your library install is not enough; you have to list it under `board_build.sdkconfig_defaults`.
- **`PROJECT_LIBDEPS_DIR` resolution varies by project layout.** If the substitution above doesn't resolve, fall back to the absolute path to the installed FastLED package.

## Measuring your build

The canonical measurement command:

```bash
bash bloat esp32s3 --top 25
```

This emits:
- `.build/symbols/esp32s3/report.json` — per-symbol attribution.
- `.build/symbols/esp32s3/report.md` — human-readable top-N table.

### Reproducible slim profile

```bash
bash bloat esp32s3 --build --profile slim   # log-off + smallest sdkconfig overlay
bash bloat esp32s3 --build --compare        # default vs. slim, side by side
```

**Note:** the default `bash bloat esp32s3` image is built **without** `-DNDEBUG` / `FASTLED_LOG_VERBOSITY=0`, so `FL_LOG_LEVEL` resolves to 1 (errors only since #4712; see `src/fl/log/log.h`). It is not the log-off release config described above. For reference, default Blink at `0811ca88af` measured 374,588 B attributed / 459,560 B `firmware.bin` (#4564).

The slim profile applies `FASTLED_LOG_VERBOSITY=0` plus `tools/sdkconfig_for_smallest_fastled.defaults`, and fails if `FASTLED_LOG_VERBOSITY=0` did not reach the compile commands. Coredump and diagnostics code left over from the prebuilt Arduino-ESP32 framework is reported as a warning. It writes `.build/symbols/esp32s3-slim/` (`report.json`, `report.md`, and `provenance.json` recording the applied flags and overlay). Because slim disables field-debug logs and coredumps it is opt-in; the ordinary ratchet baseline `tests/data/esp32s3_bloat_baseline.txt` still tracks the default image and is unchanged.

The full tooling reference is in [`agents/docs/binary-size-analysis.md`](../agents/docs/binary-size-analysis.md).

## Roadmap

Status of every Stage on the multi-stage plan tracked in [#2886](https://github.com/FastLED/FastLED/issues/2886):

- **Stage 0–3, 6** — ✅ shipped (see the [Per-stage detail](#per-stage-detail) section above and the [Related](#related) links below).
- **Stage 4** — ✅ audited / no action (#2901). The four targets were authored before Stage 1 collapsed the FL_WARN string pool; re-audited against post-Stage-1 master, each is either already correctly gated or has nothing further to recover:
  - `Channel::showPixels` — the `has_no_runtime_scaling_v<>` trait the #2886 description named does not exist in the source. The actual dispatch in `src/fl/chipsets/encoders/pixel_iterator.h` is a three-way runtime branch against compact 5-line encoders (`encodeWS2812_RGB` / `_RGBW` / `_RGBWW` in `src/fl/chipsets/encoders/ws2812.h`). The encoder bodies are too small to be worth a build-flag-gated removal.
  - `ChannelEngineRMTImpl::reconfigureForNetwork` — body in `src/platforms/esp/32/drivers/rmt/rmt_5/channel_driver_rmt.cpp.hpp` is the channel destroy / recreate sequence around a Network state transition. Its diagnostics are FL_DBG (already gated by `FASTLED_HAS_DBG`) and FL_WARN (no-op'd by Stage 1 in release builds). The remaining bytes are essential peripheral teardown.
  - `ChannelManager::addDriver` — the entire `capStr` builder block in `src/fl/channels/manager.cpp.hpp` is already wrapped in `#if FASTLED_HAS_DBG`. Verification only; no fix needed.
  - `RmtMemoryManager::handleAllocateTxFailure` — in `src/platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.cpp.hpp`, already a `FL_NO_INLINE` cold helper. Its FL_LOG_RMT and FL_WARN sites are no-op'd by `FASTLED_LOG_VERBOSITY=0`, and the size_t computations that fed those FL_WARNs are DCE'd by the optimizer.
- **Stage 5** — ✅ audited / no action (#2901). The body in `src/fl/stl/basic_string.cpp.hpp` is the COW + inline-vs-heap storage state machine: four branches (non-owning, unique-heap, COW-heap, inline + inline→heap transition). No formatted-stream machinery in the body to drop; the projected ~0.5-1 KB overestimated.

### Next round of structural savings — see [#2856](https://github.com/FastLED/FastLED/issues/2856)

The #2886 stages have squeezed every release-build flash-saver knob and audit target available from the current architecture. The next round of *real* (multi-KB) savings is structural and tracked separately in [#2856 "Meta: ESP32-S3 binary-size reduction — Batch 3"](https://github.com/FastLED/FastLED/issues/2856), covering items 3.1–3.6 (template-trait static dispatch for `Channel::showPixels`, printf-style log backend, `ChannelManager` static-bind path, RMT5 encoder dedup, `fl::result<T,E>` → status code for internal APIs, fixed-size allocation ledger under `FL_RMT_STATIC_ALLOCATION`). Several of those items are already shipped or in flight on `master`.

## Related

- **[FastLED #2886](https://github.com/FastLED/FastLED/issues/2886)** — multi-stage bloat-reduction meta with per-symbol attribution.
- **[`agents/docs/binary-size-analysis.md`](../agents/docs/binary-size-analysis.md)** — agent-facing reference for the `bash bloat` tooling.
- **[FastLED #2890](https://github.com/FastLED/FastLED/pull/2890)** — Stage 1 (FASTLED_LOG_VERBOSITY default flip).
- **[FastLED #2894](https://github.com/FastLED/FastLED/pull/2894)** — Stage 2 (Arduino-ESP32 boot-banner shim).
- **[FastLED #2896](https://github.com/FastLED/FastLED/pull/2896)** — Stage 3 (sdkconfig overlay).
- **[FastLED #2846](https://github.com/FastLED/FastLED/pull/2846)** — original RMT static-allocation opt-in (the legacy `FASTLED_RMT_STATIC_ALLOCATION` spelling remains supported).
- **[FastLED #2856](https://github.com/FastLED/FastLED/issues/2856)** — Batch 3 structural meta (the next round of multi-KB savings, beyond the knob/audit work of #2886).
- **[FastLED #2773](https://github.com/FastLED/FastLED/issues/2773)** — original binary-size meta (closed, predecessor to #2886).
