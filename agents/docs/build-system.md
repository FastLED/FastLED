# Build System Standards

## 🚨 CRITICAL: Use Bash Wrapper Scripts

**ALWAYS use bash wrapper scripts for all build operations. DO NOT run low-level tools directly.**

### Default Compilation Target: WASM

**WASM is the default compilation target for verifying examples.** Use host tests for portable logic. Reuse existing build results for the same revision and configuration.

### Targeted board builds

For a fix, review, or merge, run one local board build without asking when **both** conditions hold.

1. The request, linked issue or PR, or affected implementation unambiguously identifies one board and configuration. A chip shared by several boards is insufficient. If the board is unclear, report the gap or ask which board to use.
2. The result matters to the task and neither host tests nor WASM can verify it, for example because the code uses target-only assembly or registers.

Use that board and configuration with the smallest sketch that exercises the changed path. Use `bash compile <board> --examples <example>`. After a failure, diagnose it before rebuilding the same target to verify a concrete fix.

Check the build log or firmware for evidence that the selected sketch compiled and included the affected path. A filter can skip every sketch and still return success. If that happens, select one compatible sketch on the same target or report the coverage gap.

For example, reviewing #5541 calls for a 16 MHz Mega build with `SK6812` and `.setRgbw()` because only that target compiles the new AVR writer. A portable RGB conversion change covered by host tests needs no board build.

Stop after that check. Do not start a build for every file or commit. Additional boards, variants, example sweeps (`smoke` or `all`), and speculative builds need an explicit request. This exception covers local compilation only. It gives no permission to add CI labels, flash a device, or publish a sketch.

### Board Build Backend: fbuild

All board compiles use `fbuild`. Do not add board allowlists or legacy-backend fallback paths when a board does not compile; file board build compatibility problems at https://github.com/FastLED/fbuild/issues and fix them in fbuild.

### Board examples run on explicit CI labels (#4543)

`bash compile <board> smoke` remains available for local focused validation: it builds `tests/unit/platforms/_standard/SMOKE_SKETCHES.txt` plus every example the PR changes (diffed against `GITHUB_BASE_REF`, or `FASTLED_SMOKE_BASE_REF` locally). Routine PR and master events skip the costly board workflows (the `boards` job in `ci-labels.yml` still builds `Blink` for the boards a change touches, see `docs/CI_MODES.md`). An internal PR with `ci-full` or a matching `ci-platform:` label runs each selected board's full example set, including esp32s3, teensy41, and uno. Use `bash ci-labels list --json` to choose a label. The smoke manifest still records sketches that uniquely caught real defects; do not remove an entry without replacement evidence.

### Immutable fbuild artifacts (#4715)

Treat each installed source tree, SDK and tool as immutable. A different
content hash requires a different installation path. Stage new content in
a fresh directory, verify its digest, then publish it atomically. Never
overlay a download onto a published install or repair it in place.

FastLED owns the board inputs. Keep their digest in the setup action's
`cache-version`, since fallback restores omit `cache-key-extra`. This scopes
the CI archive. Inside it, fbuild owns artifact identity, validation and
eviction, including on runners with a shared cache. Fix broken installs in
fbuild instead of deleting directories from a consuming workflow.

### 🚨 Deployment (flash / upload) is fbuild's job — ALWAYS

**FastLED code MUST NOT invoke flash tools directly.** No `pyocd`, `lpc21isp`, `esptool`, `avrdude`, `bossac`, `stm32flash`, `openocd load`, `dfu-util`, `teensy_loader_cli`, `JLinkExe`, or equivalents anywhere under `ci/`, `tests/`, `examples/`, or `src/`. The only permitted deployment entrypoint from FastLED code is `fbuild deploy`.

**Why this rule exists:** on 2026-07-01 the LPC-Link2 CMSIS-DAP v1.0.7 firmware wedged pyocd's Windows HID backend for 8 minutes per attempt in `bash autoresearch lpc845`, silenced the shared VCOM, and blocked a whole afternoon of silicon validation. The wedge is a fbuild-owned platform-integration problem (timeout guards, probe preflight, UART ISP fallback, VCOM unwedge) that belongs in one place with proper hardening — not scattered across every FastLED script that wants to flash a board. See `ci/autoresearch/phases.py::_build_and_deploy_nxplpc` for the current shape (build + deploy, both delegated to fbuild). The nxplpc deployer (lpc21isp UART ISP path, sidesteps CMSIS-DAP HID entirely) shipped in FastLED/fbuild#595 (refined in #923 path resolver + #928 Windows COM prefix / `-bin` handling).

**What to do if fbuild is missing a deploy backend for your target:**
1. File a fbuild issue with the acceptance criteria you need.
2. Have `bash autoresearch` (or the caller) fail loudly with a pointer to that issue.
3. **Do NOT** re-add a direct pyocd/lpc21isp/etc. call as a "temporary" fallback. The fallbacks become permanent, they don't get the hardening the fbuild path gets, and the next agent hits the same wedge again.

**What to do if you find a direct flash-tool call in FastLED code:** rip it out and route through `fbuild deploy`. Reference this section in the commit message.

### Root `./platformio.ini` is a frozen surface (#3274)

Root `./platformio.ini` is owned by `bash debug`. CI compile, size-check, bloat, and regression tests consume `ci/boards.py` — NOT root `platformio.ini`. The two surfaces are orthogonal and must NOT be conflated.

Rules:

- **No new CI code path may depend on `./platformio.ini`.** Reading, parsing, or importing it from anywhere under `ci/` (other than `ci/autoresearch/` and `ci/debug_attached.py`) is forbidden. See parent #3274.
- **Every change to `./platformio.ini` requires justification.** Each added non-comment line must carry an adjacent `; justification: <reason>` comment plus `; added-in: PR-<NNN>` (or 40-char SHA). The `bash lint` root-ini lockdown stage and the matching CodeRabbit rule (`.coderabbit.yaml` path: `platformio.ini`) check this. Comment, blank and `[section]` lines are exempt. The lint stage only warns unless `FASTLED_LINT_ROOT_INI_ERROR=1` is set, and is a no-op on `master`.
- **When porting a flag from root → `ci/boards.py`, do NOT remove it from root.** Both surfaces independently need it (CI vs. local-dev). Removing from one because it's "now in the other" silently breaks the audience the file actually serves.
- **`bash autoresearch` no longer needs this file in its default path:** since #3281 it synthesises its own `platformio.ini` from `ci/boards.py`. Any new functionality should prefer extending `ci/boards.py` first and only touch root if `bash debug` truly needs it.

### Use These Commands

```bash
# ✅ CORRECT - Use bash wrapper scripts
bash test                            # Run all tests
bash test <test_name>                # Run specific test
bash compile wasm --examples Blink   # Compile for WASM (default target)
bash compile <board> --examples X    # Targeted check above or explicit request
bash lint                            # Run linting
bash autoresearch --parlio               # Hardware validation

# ⚠️ AVOID - Only when bash scripts don't provide needed functionality
uv run test.py <test_name>           # Direct Python script
uv run ci/ci-compile.py <platform>   # Direct Python script

# ❌ FORBIDDEN - Never use these
uv run python test.py                # WRONG - never "uv run python"
meson setup builddir                 # WRONG - use bash scripts
ninja -C builddir                    # WRONG - use bash scripts
clang++ main.cpp -o main             # WRONG - use bash scripts
CXX=... meson setup builddir         # WRONG - use bash scripts
```

### Exceptions (When Low-Level Commands Are Allowed)

**ONLY use low-level build commands in these specific scenarios:**

1. **Runtime Debugging** - When the build is already complete:
   ```bash
   # ✅ ALLOWED - debugging already-built executables (.exe suffix is Windows only)
   uv run clang-tool-chain-lldb .build/meson-debug/tests/runner.exe
   gdb .build/meson-debug/examples/example-Blink.exe
   ```

2. **Compiler Feature Testing** - Manual builds to test specific compiler features:
   ```bash
   # ✅ ALLOWED - testing specific compiler behavior
   clang++ -std=c++17 test_feature.cpp -o test && ./test
   ```

3. **Build System Development** - When explicitly modifying the build system itself:
   ```bash
   # ✅ ALLOWED - only when working on build system internals
   meson introspect builddir --targets
   ninja -C builddir -t commands
   ```

### Rationale

- **Consistency**: FastLED build system handles configuration, caching, dependencies
- **Safety**: Direct meson/ninja calls bypass critical setup and validation
- **Complexity**: Build system manages compiler selection, platform-specific flags, and cache invalidation
- **Reliability**: test.py/compile scripts ensure correct build environment

**If you see example commands like `CXX=clang-tool-chain-cpp meson setup builddir` in documentation, these are for REFERENCE ONLY showing what the build system does internally - do NOT execute them directly.**

## 🚨 CRITICAL: Never Manually Delete Build Caches

**DO NOT manually delete build directories. The build system is self-healing and will revalidate on its own.**

### ❌ FORBIDDEN - Never Do This

```bash
# ❌ WRONG - Never manually delete build caches
rm -rf .build/meson-quick
rm -rf .build/meson-debug
rm -rf .build/meson-release
rm -rf .build/fbuild
rm -rf .fbuild

# ❌ WRONG - Never combine cache deletion with commands
rm -rf .build/meson-quick && uv run test.py tests/unit/fl/stl/move
rm -rf .build && bash test
```

### ✅ CORRECT - Use Clean Flags Instead

```bash
# ✅ CORRECT - Use clean flag to rebuild from scratch
bash test --clean                          # Clean and rebuild all tests
bash test --clean tests/unit/fl/stl/move        # Clean and rebuild specific test
bash compile --clean wasm --examples Blink  # Clean and rebuild WASM

# ✅ CORRECT - Just run the command (build system self-heals)
bash test tests/unit/fl/stl/move                # Build system revalidates automatically
```

### Rationale: Why Manual Deletion Is Discouraged

1. **Self-Healing**: The build system automatically detects stale builds and revalidates
2. **Special Code**: We have dedicated cache invalidation logic that handles edge cases
3. **Safety**: Manual deletion can corrupt build state or remove important artifacts
4. **Performance**: The `--clean` flag selectively cleans only what's needed, preserving relevant caches
5. **Correctness**: `--clean` ensures proper cleanup order and dependency tracking

**The build system is designed to be robust. Trust it to self-heal. Only use `--clean` if you specifically need a guaranteed clean rebuild.**

## 🚨 CRITICAL: Never Disable Fingerprint Caching

**DO NOT use `--no-fingerprint`. Fingerprint caching is a critical performance optimization.**

### ❌ FORBIDDEN - Never Do This

```bash
# ❌ WRONG - Never disable fingerprint caching
uv run test.py --no-fingerprint
bash test --no-fingerprint
uv run test.py tests/unit/fl/task/promise --no-fingerprint

# ❌ WRONG - This makes builds extremely slow
uv run test.py --no-fingerprint --cpp
```

### ✅ CORRECT - Trust the Build System

```bash
# ✅ CORRECT - Let fingerprint caching work
bash test
bash test tests/unit/fl/task/promise
bash test --cpp

# ✅ CORRECT - Use --clean if you suspect cache issues
bash test --clean                    # Clean rebuilds, but keeps fingerprint cache
bash test --clean tests/unit/fl/task/promise     # Selective clean rebuild
```

### Rationale: Why --no-fingerprint Is Forbidden

1. **Performance**: Fingerprint caching makes builds 10-100x faster by skipping unchanged files
2. **Reliability**: The fingerprint system is battle-tested and automatically detects file changes
3. **Self-Healing**: If fingerprints are stale, `--clean` will fix it while preserving cache
4. **Correctness**: Fingerprint cache tracks source files, headers, and compiler flags correctly
5. **No Benefit**: Disabling fingerprints only adds massive build time without fixing real issues

**The fingerprint cache is NOT the problem. If you suspect cache issues, use `--clean` instead, which rebuilds but keeps the fingerprint system working.**

**LAST RESORT ONLY**: If you have concrete evidence that fingerprint caching itself is broken (not just a stale build), then `--no-fingerprint` may be used for debugging. This should be extremely rare (< 0.01% of builds).

### Command Hierarchy Summary

**Tier 1: Bash Scripts (ALWAYS USE)** - Primary interface:
- `bash test`, `bash compile`, `bash lint`, `bash autoresearch`

**Tier 2: Direct Python (AVOID)** - Only when bash doesn't provide functionality:
- `uv run test.py` (use `bash test` instead when possible)
- `uv run ci/ci-compile.py` (use `bash compile` instead when possible)

**Tier 3: Low-Level Tools (FORBIDDEN)** - Never for standard builds:
- `uv run python test.py` (NEVER - always wrong)
- `meson`, `ninja`, `clang++`, `gcc` (only for exceptions above)

## Compiler Requirements
The project uses clang-tool-chain for all builds. The build system internally configures meson with:
```bash
# REFERENCE ONLY - DO NOT RUN THIS DIRECTLY
# The build system (test.py/compile) handles this automatically
CXX=clang-tool-chain-cpp CC=clang-tool-chain-c meson setup builddir
```
- Clang 21.1.5 provides proper MSVC compatibility layer and cross-platform support
- test.py uses soldr's clang on Linux (see below) and clang-tool-chain on macOS and Windows
- The clang-tool-chain wrappers and Meson tooling handle the native test/toolchain setup
- **Linux uses soldr:** clang, clang++ and llvm-ar for the native build come from `soldr c++ --clang --print-cxx` (and `--print-cc` / `--print-ar`), `clang-query` and `llvm-symbolizer` from the same bundle. soldr >=0.9.53 carries its own libxml2/libz there, so it keeps working when a runner image drops `libxml2.so.2`. The build fails loudly if soldr can't provide the tools; `FASTLED_NATIVE_CLANG=clang-tool-chain` is the temporary way back. The linker stays reld; its ThinLTO bridge comes from `soldr c++ --clang --print-linker`. The standalone codec CPU, memory and conformance harnesses use the same compiler selection. On NixOS the drivers run through a generated launcher in `~/.cache/fastled/soldr-clang/` that adds the host's libstdc++ and glibc paths. macOS and Windows hosts, WASM, IWYU, clang-tidy and lldb still use clang-tool-chain.

## Unified GNU Build (Windows = Linux)
clang-tool-chain provides a uniform GNU-style build environment across all platforms:
- **One linker everywhere: reld.** Every host-native link (tests, examples, profiles; all build modes, Linux/macOS/Windows) goes through [reld](https://github.com/zackees/reld), provisioned and SHA-256-pinned by `ci/tools/reld.py` into `.cached/reld/`. reld links ELF natively and routes ThinLTO and COFF/Mach-O links to its bridge (the selected compiler provider's lld, exported as `RELD_BRIDGE_LINKER`). `FASTLED_NATIVE_LINKER` may point at another reld build only. `bash lint` (`ci/lint/banned_linkers.py`) fails on any other linker selection in `ci/`, `.github/` or Meson files. Board links (fbuild, vendor GCC `ld`) and WebAssembly (`wasm-ld`) are out of scope.
- **Same link flags**: `-pthread`, `-static`, `-rdynamic` work identically on Windows and Linux
- **Same libraries**: Libraries like `libunwind` are available on Windows via DLL injection - no platform-specific code needed
- **Meson configuration**: The root `meson.build` defines shared `runner_link_args`, `runner_cpp_args`, and `dll_link_args` used by both tests and examples
- **Platform differences are minimal**: Only `dbghelp`/`psapi` (Windows debug libs) and macOS static linking restrictions require platform checks
- **Benefits**: Write platform-agnostic build logic; avoid `if is_windows` conditionals for most cases

## zccache
- **NEVER disable zccache**: Do NOT set `ZCCACHE_DISABLE=1` or disable zccache in any way
  - If zccache fails: Investigate and fix the root cause (e.g., `zccache stop` to reset the daemon)
  - Never use: `ZCCACHE_DISABLE=1` as a workaround for zccache errors
  - Rationale: zccache provides critical compilation performance optimization - disabling it dramatically slows down builds

### Decision: Explicit Input Declaration Over Tool Auto-Discovery

**Rule**: When integrating an external tool that builds its own cache key (zccache `meson configure`, `zccache exec`, future content-addressable wrappers we adopt), enumerate the inputs ourselves rather than letting the tool auto-discover them.

**Why**: Auto-discovery is convenient until the tool walks a scratch dir we don't care about. FastLED's `.venv/` is ~100k Python files; the zccache `meson configure` walk traversed it on every invocation and cost ~5s of pure overhead. Explicit declaration is faster (we know what we have), more precise (no over-invalidation from unrelated touches), and forces the integration to be reviewable — the input set lives in code, not in the tool's heuristics.

**Concrete instances in this repo** (`ci/meson/meson_setup_execute.py`):
- `FASTLED_MESON_BUILD_FILES`: the canonical tuple naming the configure-time inputs (the `meson.build` files for top-level, `tests/`, `tests/profile/`, `examples/` and `ci/meson/{compile_tests,native,shared,wasm}/`, plus `meson.options` and `ci/examples/example_groups.py`). Passed as repeated `--input-file` entries with `--no-walk` so the wrapper skips its recursive `--source-dir` traversal entirely.
- `_write_zccache_input_sidecar`: persists FastLED's `SourceHashes` (src / test / source-glob digests) to `.build/.zccache-meson-inputs-<mode>.hash` and feeds the path in as one more `--input-file`. This is the source-aware half of invalidation — `--no-walk` covers the build-script half (`meson.build` content), the sidecar covers the `.cpp`/`.h` half.

**Result**: cold-with-cache reconfigure dropped from ~5.6s (walked hit) to **0.62s** (no-walk hit, measured on master post-#2761). Cold miss is still ~13s.

**Applying this to future tool adoptions** — checklist:
1. Does the tool support an "I'll declare every input, don't walk" mode? (`--no-walk`, `--inputs-from`, an explicit input manifest, etc.) Use it.
2. Where does FastLED's source-change detection actually live? If it's not in the tool's view of the world (e.g. it hashes `.cpp` content but the tool only hashes build scripts), wire the gap via a sidecar file written by us and fed in as one more declared input — see `_write_zccache_input_sidecar` for the pattern.
3. Cache-key namespacing: confirm the tool keys empty-input-set distinctly from walked-input-set (or rotates its key-domain tag when its hashing rules change). The zccache `meson configure` wrapper guarantees this via `KEY_DOMAIN_TAG` rotation plus the empty `input_files` map for `--no-walk` mode — pinned upstream by `no_walk_is_keyed_distinctly_from_walked` in zackees/zccache#660.
4. Capability detection: probe the binary in the venv (e.g. `tool --help` grep for the flag name) rather than parsing a version string. Lets older binaries fall through to the previous code path silently — see `_get_zccache_meson_configure_path` returning `Optional[ZccacheCapability]` with a `supports_no_walk` flag.

**Counter-example — when auto-discovery is fine**: tools whose discovery surface is bounded by the project layout and unaffected by scratch dirs (e.g. compiler `--include-scan` resolving `#include` chains under explicit `-I`/`-isystem` dirs). The rule is about wholesale recursive walks of `--source-dir`, not bounded resolution of declared starting points.

## Meson Build System Standards
**Critical Information for Working with meson.build Files**:

1. **NO Embedded Python Scripts** - Meson supports inline Python via `run_command('python', '-c', '...')`, but this creates unmaintainable code
   - Bad: `run_command('python', '-c', 'import pathlib; print(...)')`
   - Good: Extract to standalone `.py` file in `ci/` or `tests/`, then call via `run_command('python', 'script.py')`
   - Rationale: External scripts can be tested, type-checked, and debugged independently

2. **Avoid Dictionary Subscript Assignment in Loops** - Meson does NOT support `dict[key] += value` syntax
   - Bad: `category_files[name] += files(...)`
   - Good: `existing = category_files.get(name); updated = existing + files(...); category_files += {name: updated}`
   - Limitation: Meson's assignment operators work on variables, not dictionary subscripts

3. **Configuration as Data** - Hardcoded values should live in Python config files, not meson.build
   - Bad: Lists of paths, patterns, or categories scattered throughout meson.build
   - Good: Define in `*_config.py`, import in Python scripts, call from Meson
   - Example: `tests/test_config.py` defines test categories and patterns

4. **Extract Complex Logic to Python** - Meson is a declarative build system, not a programming language
   - Meson is great for: Defining targets, dependencies, compiler flags
   - Python is better for: String manipulation, file discovery, categorization, conditional logic
   - Pattern: Use `run_command()` to call Python helpers that output Meson-parseable data
   - Example: `tests/organize_tests.py` outputs `TEST:name:path:category` format

5. **NO Global Error Suppression** - Meson/build errors MUST NOT be globally suppressed
   - FORBIDDEN: Filtering out all error messages matching a pattern (e.g., `if "error:" in line: continue`)
   - REQUIRED: Collect errors in a validation list with diagnostics about WHY they were suppressed
   - REQUIRED: Show suppressed errors when self-healing or fallback mechanisms trigger
   - Pattern: Store errors with context, cap at 5 entries, display only when needed for debugging
   - Example: `ci/meson/compile.py` stores "Can't invoke target" errors during quiet fallback, shows them only when ALL targets fail
   - Rationale: Silent error suppression hides critical diagnostic information needed to debug build failures

**Current Architecture** (after refactoring):
- `meson.build` (root): Source discovery + library compilation (still has duplication - needs refactoring)
- `tests/meson.build`: Uses `organize_tests.py` for test discovery (refactored)
- `examples/meson.build`: Host builds of the example DLLs
