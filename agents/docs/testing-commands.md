# Testing Commands

## 🚨 CRITICAL: Use Bash Wrapper Scripts

**ALWAYS use bash wrapper scripts. DO NOT run low-level build tools or Python scripts directly.**

**WASM is the default compilation target.** When the task identifies one board and configuration and neither host tests nor WASM can exercise the affected code, use the [targeted board build rule](build-system.md#targeted-board-builds) for one local build without asking. Wider builds require an explicit request.

```bash
# ✅ CORRECT - Use bash wrapper scripts
bash test                           # Run all tests (C++ unit tier, examples, Python)
bash test <test_name>               # Build and run specific test
bash test --integration             # Run the C++ integration tier (tests/integration/)
bash compile wasm --examples Blink  # Compile for WASM (default target)
bash compile <board> --examples X   # One targeted check or an explicit request
bash lint                           # Run linting
bash autoresearch --parlio              # Hardware validation

# ⚠️ AVOID - Only when bash scripts don't provide needed functionality
uv run test.py <test_name>          # Direct Python script

# ❌ FORBIDDEN - Never use these
uv run python test.py               # WRONG - never "uv run python"
meson setup builddir                # WRONG - use bash scripts
ninja -C builddir                   # WRONG - use bash scripts
clang++ main.cpp -o main            # WRONG - use bash scripts
```

**Exceptions:** Runtime debugging (e.g., `lldb .build/runner.exe`) and compiler feature testing are allowed. See `agents/docs/build-system.md` for details.

## C++ Test Tiers

Host C++ tests live in three tiers under `tests/`:

| Tier | Path | How to run | What belongs there |
|------|------|------------|--------------------|
| unit | `tests/unit/**` | `bash test`, `bash test --cpp`, `bash test <name>` | Fast test suites. The default set. |
| integration | `tests/integration/**` | `bash test --integration`, or `bash test <name>` | Heavy or slow test suites with real pass/fail, e.g. the colorimetric strategy comparison table and the minimp3 SIMD-vs-scalar timing (`mp3_simd_perf`). |
| profile | `tests/profile/**` | `bash profile <name>` | Standalone benchmark binaries, not test suites. |

```bash
bash test --cpp                           # unit tier only; integration is not built or run
bash test --integration                   # build and run every integration-tier suite
bash test colorimetric_strategy_table     # one named test, from whichever tier it lives in
bash profile <function>                   # profile tier
```

The tier directory is not part of a test's name: `tests/unit/fl/channels/spi.cpp`
is `fl_channels_spi`, and `tests/integration/misc/colorimetric_strategy_table.cpp`
is `colorimetric_strategy_table`. Integration-tier suites are excluded from the
default build (`build_by_default: false`) and from the default `meson test` run
(`--no-suite integration`), and they get a 300 s watchdog instead of 20 s.

### Optional review for logic regressions

When two paths should agree, try this [SLOP-inspired review](external-tools.md#slop-review).

1. State the invariant and check for earlier reports. In [PR #5555](https://github.com/FastLED/FastLED/pull/5555),
   the author revisited #1039. With the same power budget, scale and dithering,
   `showColor(CRGB::White)` over a black buffer should apply the same brightness as
   `show()` over a white frame of the same length.
2. Add the smallest comparison to the relevant host suite (here,
   [power_mgt.cpp](../../tests/unit/power_mgt.cpp)). Record the base SHA,
   inputs and failing result with the production code unchanged. Run the
   same test after the fix and record the passing SHA and output. For this
   suite use `bash test power_mgt` and rerun failures with `bash test power_mgt --debug`.
3. Ask an independent reviewer to try to disprove the explanation. For example,
   vary the starting buffer while holding the requested color fixed. Record
   counterexamples and limits. A host brightness comparison cannot establish
   actual strip current.

## Test Timeouts and Hang Detection

**Tests automatically time out after 20 seconds (by default) to detect infinite loops and deadlocks.**

### How It Works

1. **Test runs normally** - Internal crash handler provides stack traces if test crashes
2. **Test hangs** (runs past its timeout) - Watchdog detects hang
3. **Automatic diagnosis** - lldb/gdb attaches and dumps all thread stacks
4. **Process killed** - Hung process terminated, failure reported with stack traces

### Example Output

```
TEST HUNG: test_name
Exceeded timeout of 20.0s
📍 Attaching lldb to hung process (PID 12345)...
THREAD STACK TRACES:
  * frame #0: infinite_loop() at test.cpp:67
🔪 Killed hung process
```

**What to do:**
- Check the stack trace to see where the test is stuck
- Look for infinite loops, deadlocks, or blocking operations
- Fix the issue and re-run the test

**Technical details:**
- Default timeout: 20 seconds; some slow tests get 60 s and the integration tier 300 s (configured in `tests/meson.build`)
- Signal handler chaining allows both internal dumps AND external debugger access
- See `docs/signal-handler-chaining.md` and `docs/deadlock-detection.md` for details

## Clean Builds

**Use the `--clean` flag to rebuild from scratch. DO NOT manually delete build directories.**

```bash
# ✅ CORRECT - Use clean flag
bash test --clean                          # Clean and rebuild all tests
bash test --clean tests/unit/fl/task/promise           # Clean and rebuild specific test
bash compile --clean wasm --examples Blink  # Clean and rebuild WASM

# ❌ FORBIDDEN - Never manually delete build caches
rm -rf .build/meson-quick                  # WRONG - use --clean instead
rm -rf .build && bash test                 # WRONG - use bash test --clean
```

**The build system is self-healing and revalidates automatically. Manual cache deletion is highly discouraged.** See `agents/docs/build-system.md` for details.

## Precompiled Header Invariant

Debugging a PCH failure? Use the `/pch-debug` skill
(`.agents/skills/pch-debug/`). Its `pch_probe.py` shows which header was
ingested twice and why, before anything is cleaned.

**Rule: shared source headers keep their timestamps.** zccache supplies
private, content-verified header snapshots with the timestamps recorded by
the PCH. Every PCH producer and consumer must run through zccache. Rebuild
on real content or compiler flag changes; identical content can reuse the PCH
without changing the source tree.

**Never disable PCH timestamps: `-fno-pch-timestamp` is banned, permanently.**
It makes clang stop checking input mtimes, so a stale PCH stops failing. That
is unsafe and it masks the real problem, the staleness guard that missed a
change. FastLED keeps strict PCH settings (`-Werror=invalid-pch`,
`-verify-pch`, timestamps on). Fix the guard; never relax the validation.

Why: FastLED builds and uses PCHs with `-fpch-validate-input-files-content`.
With that flag, clang (seen on 21.1.x) accepts a PCH whose input header is
byte-identical but has a newer mtime. It then fails to match that header to
the copy inside the PCH, so `#pragma once` lets it be parsed a second time.
Every TU that recompiles fails with `redefinition of ...` or `template
parameter redefines default argument`. Touching a header (`git checkout`,
editing a line and then reverting it, or a formatter) is enough to trigger it.

Minimal repro, no FastLED needed:

```bash
printf '#pragma once\ntemplate<class T=int> T f(T x){return x;}\n' > a.h
echo '#include "a.h"' > pch.h
printf '#include "a.h"\nint main(){return f(0);}\n' > t.cpp
F="-Werror=invalid-pch -fpch-validate-input-files-content"
clang++ -x c++-header pch.h -o pch.h.pch $F
clang++ -include-pch pch.h.pch $F -c t.cpp   # OK
touch a.h
clang++ -include-pch pch.h.pch $F -c t.cpp   # error: redefinition of 'f'
```

The earlier upstream report was retracted. Do not file upstream bugs without
the maintainer's approval; diagnose the actual build plumbing first.

Where it is enforced:
- `ci/compile_pch.py`: content and compiler flag hashes control PCH reuse.
  `invalidate_stale_pch()` runs before every native compile and rejects real
  input changes. Native and WASM producers and consumers run through zccache,
  which supplies private input snapshots rather than restoring source mtimes.
  A compiler version change wipes the build in `ci/meson/build_config.py`.
- WASM: `ci/wasm_compile_pch.py` compares dependency content hashes;
  `compute_flags_hash` tracks flag order and project root.
  `ci/wasm_compile_native.py` recompiles an object older than its PCH.
- Fail-safe: Clang redefinitions in a recorded PCH header and zccache
  rebuild refusals naming a PCH in this build trigger `purge_pch_artifacts`.
  Both native runners retry once within the original deadline and print
  `STALE PCH DETECTED`. This also migrates legacy chained PCHs that lack
  zccache import provenance; repeated refusals remain visible failures.
- Regression tests: `ci/tests/test_pch_e2e.py`, which uses the real
  toolchain, also covers WASM, and is in the routine CI Python smoke list.

Source timestamps are never replayed, so ordinary Ninja dependencies remain
valid across build directories. The native input guard still invalidates objects
after real content changes hidden by preserved timestamps; it never changes source mtimes.
Early test-result, fingerprint and Ninja skip caches still verify source
content, including `src/fl/build/`, to detect edits that preserve timestamps.

## Performance: Never Disable Fingerprint Caching

**DO NOT use `--no-fingerprint`. This flag disables critical performance optimizations and makes builds 10-100x slower.**

```bash
# ❌ FORBIDDEN - Never disable fingerprint caching
uv run test.py --no-fingerprint              # WRONG - extremely slow
bash test --no-fingerprint                   # WRONG - extremely slow

# ✅ CORRECT - Trust the fingerprint cache
bash test                                    # Fast, uses fingerprint cache
bash test --clean                            # Clean rebuild, preserves fingerprint cache
```

**Rationale**: Fingerprint caching tracks file changes and skips rebuilding unchanged files. Disabling it forces full rebuilds every time, which is unnecessary and extremely slow. If you suspect cache issues, use `--clean` instead.

**LAST RESORT ONLY**: Only use `--no-fingerprint` if you have concrete evidence that fingerprint caching itself is broken (not just a stale build). This should be extremely rare. See `agents/docs/build-system.md` for details.

## Docker Testing (retired)

`bash test --docker` was retired along with the host `docker/unit-tests` image
in the same sweep as the platform-Docker retirement. C++ tests run natively via
Meson — sanitizers (ASAN/LSAN/UBSAN) are available on any host that ships them
(`bash test --debug` opts in). To reproduce a Linux-specific CI failure on
Windows, use WSL2 rather than Docker.

## fbuild (Default for Board Builds)
The project uses `fbuild` as the build system for all board compiles. New board targets must take the fbuild path by default; do not add board allowlists or legacy-backend fallbacks for board compatibility issues. Fix those in fbuild instead.

File board build compatibility problems at https://github.com/FastLED/fbuild/issues.

fbuild provides:
- **Daemon-based compilation** - Background process handles builds, survives agent interrupts
- **Every supported platform's toolchain, provisioned on demand** - AVR (`dl-toolchain-atmelavr-*`, i.e. `uno`, `nano`, `attiny85`, `attiny88`), ESP8266, the ESP32 family, ARM (GCC ARM none-eabi, RP2040/Pico, Teensy), plus the matching Arduino frameworks and the QEMU runtimes. `fbuild install --check` lists what a board needs before anything is compiled.
- **Direct esptool integration** - Fast uploads with no extra tooling layer

**Do not claim a platform "cannot be compiled" on this machine.** The box carries no system-wide AVR/ARM cross compilers and that is irrelevant: fbuild downloads and caches the toolchain for whatever board you name. Verify with the command before writing a limitation into a PR, a comment, or a report:

```bash
bash compile uno,attiny85 --examples Blink   # AVR: atmelavr toolchain from fbuild
bash compile esp32dev,esp8266 --examples Blink
fbuild install --check                       # what a board still needs, offline
```

A build that has not been attempted is unknown, not impossible — say "not attempted" instead. (This mistake was made on FastLED#4994 / PR #5007: "no AVR toolchain on this box" was written into the PR while the atmelavr toolchain sat in `~/.fbuild/prod/cache/toolchains/`. The AVR build then succeeded: `uno,attiny85 --examples Blink`, 31 s.)

If a compile dies with `the fbuild cache root is owned by another fbuild-daemon (... version X ..., which this fbuild Y cannot share)`, that is a **version skew between the repo's pinned fbuild and an older daemon**, not a missing toolchain. Clear it rather than concluding the board is unsupported:

```bash
fbuild daemon kill-all                  # stop the stale daemon
uv tool install --force fbuild@latest   # replace the older global fbuild with the latest release
fbuild --version                        # must match the repo's .venv fbuild
```

**Default behavior:**
- **All boards**: fbuild is used automatically (no flag needed)

**Usage via debug_attached.py:**
```bash
# fbuild is the default for all board builds
uv run ci/debug_attached.py esp32s3 --example Blink

# Deprecated compatibility flag; fbuild is still used
uv run ci/debug_attached.py esp32s3 --example Blink --no-fbuild

# Deprecated compatibility flag; fbuild is still used
uv run ci/debug_attached.py esp32dev --use-fbuild --example Blink
```

**Build caching:** fbuild stores builds in `.fbuild/build/<env>/` and caches toolchains in `.fbuild/cache/`.

## Example Compilation (Host-Based)
FastLED supports fast host-based compilation of `.ino` examples using Meson build system:

**Quick Mode (Default - Fast Iteration):**
- `uv run test.py --examples` - Compile and run all examples (quick mode, 80 examples in ~0.24s)
- `uv run test.py --examples Blink DemoReel100` - Compile specific examples (quick mode)
- `uv run test.py --examples --no-parallel` - Sequential compilation (easier debugging)
- `uv run test.py --examples --verbose` - Show detailed compilation output
- `uv run test.py --examples --clean` - Clean build cache and recompile

**Debug Mode (Full Symbols + Sanitizers):**
- `uv run test.py --examples --debug` - Compile all examples with debug symbols and sanitizers
- `bash test --unit --debug-thin` - Linux-only PR preset: ASan+UBSan on FastLED core, lean symbols, unsanitized test DLLs and PCH, ASan-capable runner
- `bash test --examples --debug-thin` - Compile examples with the same core-only sanitizer preset
- `bash test --unit --build-mode debug-thin` - Equivalent spelling of `--debug-thin`
- `uv run test.py --examples Blink --debug` - Compile specific example in debug mode
- `uv run test.py --examples Blink --debug --full` - Debug mode with execution
- `uv run python ci/util/meson_example_runner.py Blink --debug` - Direct invocation (debug)

**Release Mode (Optimized Production Builds):**
- `uv run test.py --examples --build-mode release` - Compile all examples optimized
- `uv run test.py --examples Blink --build-mode release` - Compile specific example (release)
- `uv run python ci/util/meson_example_runner.py Blink --build-mode release` - Direct invocation (release)

**Build Modes:**
- **quick** (default): Fast compilation without debug info (`-O0 -g0`)
  - Build directory: `.build/meson-quick/examples/`
  - Binary size: Baseline (e.g., Blink: 2.8M)
  - Use case: Fast iteration and testing

- **debug**: Full symbols and sanitizers (`-Og -g3 -fsanitize=address,undefined`)
  - Build directory: `.build/meson-debug/examples/`
  - Binary size: 3.3x larger (e.g., Blink: 9.1M)
  - Sanitizers: AddressSanitizer (ASan) + UndefinedBehaviorSanitizer (UBSan)
  - Use case: Debugging crashes, memory issues, undefined behavior
  - Benefits: Detects buffer overflows, use-after-free, memory leaks, integer overflow, null dereference

- **debug-thin** (Linux only): FastLED core receives ASan+UBSan and line-level symbols; the runner loads the sanitizer runtime, while test/example DLLs and PCH are unsanitized.
  - Build directory: `.build/meson-debug-thin/examples/`
  - Header/template code instantiated in consumer DLLs is not checked by ASan in this mode. Use `--debug` for full coverage; CI also runs it on a scheduled/manual path.

- **release**: Optimized production build (`-O3 -DNDEBUG -flto=thin`)
  - Build directory: `.build/meson-release/examples/`
  - Binary size: Smallest, 20% smaller than quick (e.g., Blink: 2.3M)
  - Use case: Performance testing

**Mode-Specific Directories:**
- All build modes use separate build directories to enable caching and prevent flag conflicts
- Switching modes does not invalidate other mode's cache (no cleanup overhead)
- All modes can coexist simultaneously: `.build/meson-{quick,debug,debug-thin,release}/examples/`

**Performance Notes:**
- Host compilation is 60x+ faster than a board build (2.2s vs 137s for single example)
- All 80 examples compile in ~0.24s (394 examples/second) with PCH caching in quick/release modes
- Debug mode is slower due to sanitizer instrumentation but maintains reasonable performance
- PCH (precompiled headers) dramatically speeds up compilation by caching 986 dependencies
- Examples execute with limited loop iterations (5 loops) for fast testing

**Direct Invocation:**
- `uv run python ci/util/meson_example_runner.py` - Compile all examples directly (quick mode)
- `uv run python ci/util/meson_example_runner.py Blink --full` - Compile and execute specific example
- `uv run python ci/util/meson_example_runner.py Blink --debug --full` - Debug mode with execution

## WASM Development Workflow
`bash run wasm <example>` - Compile WASM example and serve with live-server:

**Usage:**
- `bash run wasm AnimartrixRing` - Compile AnimartrixRing to WASM and serve with live-server
- `bash run wasm Blink` - Compile Blink to WASM and serve with live-server

**What it does:**
1. Compiles the example to WASM using `bash compile wasm <example>`
2. Serves the output directory (`examples/<example>/fastled_js/`) with live-server
3. Opens browser automatically for interactive testing

**Requirements:**
- Install live-server: `npm install -g live-server`

## AVR8JS Emulator

The AVR8JS runner stages the example, then uses native `fbuild test-emu` for
compilation and emulation. Project dependencies provide Node.js, and fbuild
sets up the avr8js runtime. Docker is not required.

The native AVR8JS model used here supports the Uno's ATmega328P. ATtiny and
megaAVR targets require a different emulator or physical hardware.

```bash
bash test --run uno Test
```

`Test` must exit successfully (code `0`) and emit both its setup and loop
markers. Other sketches, such as
`bash test --run uno Blink`, run for a fixed smoke duration without requiring
serial output. Only the emulator's terminal timeout verdict is accepted for
those smoke runs; build failures and outer process timeouts still fail.

## QEMU Commands

QEMU runs through fbuild directly. The exact invocation matches what CI runs in `.github/workflows/qemu_template.yml`:

```bash
# 1. Stage source/config only; this does not compile firmware.
uv run ci/stage_fbuild_project.py \
    --board esp32s3 \
    --example Blink \
    --define FASTLED_ESP32_IS_QEMU \
    --build-dir .build/fbuild/esp32s3

# 2. Emulate with fbuild (auto-downloads the Espressif QEMU binary).
uv run fbuild test-emu \
    --emulator qemu \
    --environment esp32s3 \
    --timeout 120 \
    --halt-on-success "Blink setup complete - starting blink loop" \
    --halt-on-error "Guru Meditation|abort\\(\\)|Backtrace:|TEST_SUITE_COMPLETE: FAIL|QEMU_LCD_CLOCKLESS_REGISTRATION: FAIL" \
    .build/fbuild/esp32s3
```
