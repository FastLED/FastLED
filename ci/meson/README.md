# Meson Build System Integration Package

This directory contains the complete Meson build system integration for FastLED, refactored from the monolithic `ci/util/meson_runner.py` into focused modules for better maintainability.

## Package Structure

The `ci.meson` package is organized into focused modules following a tier-based dependency hierarchy:

### Tier 1: Leaf Modules (No Internal Dependencies)

- **`output.py`** - Output formatting and colored printing
  - Functions: `print_success()`, `print_error()`, `print_warning()`, `print_info()`, `print_banner()`

- **`io_utils.py`** - Safe file I/O operations
  - Functions: `atomic_write_text()`, `write_if_different()`

- **`compiler.py`** - Compiler detection and Meson executable resolution
  - Functions: `get_meson_executable()`, `check_meson_installed()`, `get_compiler_version()`

### Tier 2: Basic Operations

- **`test_discovery.py`** - Test discovery and fuzzy matching
  - Functions: `get_fuzzy_test_candidates()`, `get_source_files_hash()`

### Tier 3: Core Operations

- **`build_config.py`** - Build configuration orchestrator + re-exports
  - Functions: `setup_meson_build()`, `perform_ninja_maintenance()`
  - Backed by smaller modules: `native_launchers.py`, `path_normalization.py`,
    `meson_markers.py`, `meson_cleanup.py`, `meson_setup_phases.py`,
    `meson_setup_execute.py`

- **`native_launchers.py`** - ctc-* native launcher resolution + zccache discovery
- **`path_normalization.py`** - zccache strict-path normalization (issue #2378)
- **`meson_markers.py`** - per-build marker files + AR optimization patches
- **`meson_cleanup.py`** - build artifact cleanup + LLVM tool detection
- **`meson_setup_phases.py`** - source hashes, marker reconfigure detection, file-change detection
- **`meson_setup_execute.py`** - compiler detect, native file, meson setup execution

- **`compile.py`** - Compilation execution with IWYU support
  - Functions: `compile_meson()` (the error-context filter is `_create_error_context_filter()` in `testlog_parser.py`)

- **`test_execution.py`** - Individual test execution
  - Types: `MesonTestResult` dataclass
  - Functions: `run_meson_test()`

### Tier 4: Advanced Operations

- **`streaming.py`** - Streaming compilation followed by parallel testing
  - Functions: `stream_compile_and_run_tests()`

### Tier 5: Orchestration

- **`runner.py`** - Main orchestration and CLI entry point
  - Functions: `run_meson_build_and_test()`, `main()`
  - Backed by: `runner_helpers.py`, `streaming_runner.py`, `sequential_runner.py`

- **`runner_helpers.py`** - Timing, recovery, cleanup, failure logs
- **`streaming_runner.py`** - Compile-then-run parallel test execution
- **`sequential_runner.py`** - Per-target compile + direct test invocation

## Migration Guide

The old `ci.util.meson_runner` module is now a backward compatibility shim that shows a deprecation warning. Update your imports as follows:

```python
# OLD (deprecated)
from ci.util.meson_runner import MesonTestResult
from ci.util.meson_runner import run_meson_build_and_test
from ci.util.meson_runner import setup_meson_build
from ci.util.meson_runner import print_banner

# NEW (modular imports)
from ci.meson.test_execution import MesonTestResult
from ci.meson.runner import run_meson_build_and_test
from ci.meson.build_config import setup_meson_build
from ci.meson.output import print_banner

# OR use package-level exports for common functions
from ci.meson import (
    MesonTestResult,
    run_meson_build_and_test,
    setup_meson_build,
    check_meson_installed,
    get_meson_executable,
    perform_ninja_maintenance,
    print_banner,
)
```

### Updated Client Files

The following files have been migrated to the new module structure:
- ✅ `ci/util/meson_example_runner.py`
- ✅ `ci/util/test_args.py`
- ✅ `ci/util/test_runner.py`

## Public API

The `ci.meson` package exports these public APIs:

| Export | Source Module | Description |
|--------|---------------|-------------|
| `MesonTestResult` | `test_execution` | Test result dataclass with success/duration/counts |
| `run_meson_build_and_test()` | `runner` | Main build and test orchestration function |
| `setup_meson_build()` | `build_config` | Set up Meson build directory with configuration |
| `perform_ninja_maintenance()` | `build_config` | Periodic Ninja dependency database optimization |
| `check_meson_installed()` | `compiler` | Check if Meson is installed and accessible |
| `get_meson_executable()` | `compiler` | Resolve Meson executable path (venv preferred) |
| `check_meson_version_compatibility()` | `compiler` | Check the installed Meson version |
| `get_meson_version()` | `compiler` | Return the installed Meson version |
| `print_banner()` | `output` | Print section separator banner |

## Dependency Graph

```
runner.py (Tier 5)
  ├─> streaming.py (Tier 4)
  │   ├─> compile.py (Tier 3)
  │   ├─> test_execution.py (Tier 3)
  │   ├─> compiler.py (Tier 1)
  │   └─> output.py (Tier 1)
  ├─> build_config.py (Tier 3)
  │   ├─> test_discovery.py (Tier 2)
  │   │   └─> compiler.py (Tier 1)
  │   ├─> io_utils.py (Tier 1)
  │   ├─> compiler.py (Tier 1)
  │   └─> output.py (Tier 1)
  ├─> compile.py (Tier 3)
  ├─> test_execution.py (Tier 3)
  └─> test_discovery.py (Tier 2)
```

## Helper Scripts

This directory also contains Python helper scripts used by the Meson build system for file discovery and source organization.

## Active Scripts

### `rglob.py` - Recursive File Pattern Matching

Platform-agnostic recursive glob utility for discovering source files.

**Usage:**
```bash
uv run python ci/meson/rglob.py <directory> <pattern> [exclude_path]
```

**Arguments:**
- `directory`: Root directory to search from
- `pattern`: Glob pattern to match (e.g., `*.cpp`, `*.h`)
- `exclude_path`: Optional path substring to exclude from results

**Output:**
- One file path per line (using forward slashes for cross-platform compatibility)

**Example (from meson.build):**
```meson
# Discover all .cpp files in src/, excluding platforms/shared
discovered_sources = run_command(
  uv_prog, 'run', 'python', 'ci/meson/rglob.py', 'src', '*.cpp', 'platforms/shared',
  check: true,
  capture: true
)
fastled_sources = files(discovered_sources.stdout().strip().split('\n'))
```

**Why this uses Python:** File discovery is an **imperative** operation (search filesystem), not declarative configuration. Meson has no native recursive glob, so Python is the appropriate tool.

## Build Flag Configuration (Centralized in meson.build)

The compiler and linker flags are defined in `ci/meson/native/meson.build`
(the per-mode blocks are at lines 105-140). The top-level `meson.build` reads the
`build_mode` option (`meson.build:96`) and only adds a check for `debug-thin`
(`meson.build:99`). Shared no-exception flags come from `ci/meson/shared/meson.build:5`.

### Build Mode Flags (ci/meson/native/meson.build:105-140)

Build mode is selected via the `build_mode` option (defined in `meson.options:10-11`):

| Mode | Optimization | Debug Info | Sanitizers | Use Case |
|------|-------------|-----------|-----------|----------|
| `quick` (default) | `-O0` | `-g0` | None | Fast compilation for iteration; keeps frame pointers |
| `debug` | `-Og` | `-g3` (full) | ASan + UBSan | Deep debugging with memory error detection |
| `debug-thin` | `-O0` (as `quick`) | minimal | Linux core-only | Sanitizer variant, see `meson.build:99` |
| `release` | `-O3`, `-DNDEBUG`, `-flto=thin` | None | None | Production builds; no stack-trace flags |
| `profile` | `-O1` | `-g`, DWARF4 | None | Callgrind profiling |

**Common flags (all modes, `ci/meson/native/meson.build:88-93`):**
- `-std=gnu++11` - GNU C++11 standard (ABI compatibility)
- `-fno-exceptions`, `-fno-rtti` - from `ci/meson/shared/meson.build:5`
- `-Wall -Wextra -Werror` - every warning in the host build is an error
- `-fno-strict-aliasing` - Prevent strict aliasing optimizations

**Stack-trace flags** (`ci/meson/native/meson.build:95-98`, used by every mode except `release`):
- `-fno-omit-frame-pointer` - Keep frame pointers for stack traces
- `-fno-optimize-sibling-calls` - Preserve tail call frames

**Selecting build mode:** Agents run the build through the bash wrappers, not
meson directly (see `AGENTS.md`, "FORBIDDEN"):
```bash
bash test --examples Blink          # quick mode
bash test --examples Blink --debug  # debug mode (sanitizers)
```

Meson's own option spelling is `-Dbuild_mode=<mode>` (`meson.options:10`).
Direct `meson setup` is for maintainers debugging the build system only.

### Link Flags and Compile-Argument Groups (ci/meson/native/meson.build)

Link arguments differ per target kind (`dll_link_args`,
`fastled_shared_link_args`, and the runner link args). On Windows they add the
Winsock and crash-handling libraries (`ws2_32`, `dbghelp`, `psapi`); elsewhere
DLLs get `-rdynamic` and executables `-pthread`.

Compile arguments are assembled from groups:

- `base_defines`: platform and feature macros (`-DSTUB_PLATFORM`, `-DARDUINO=10808`,
  `-DFASTLED_TESTING` which is ABI-critical, and others)
- `base_warnings`: warning policy
- `base_optimization`: mode-dependent code generation (see the table above)

```meson
base_compile_args = base_optimization + base_defines + base_warnings + windows_avx_workaround
unit_test_compile_args = base_compile_args + test_specific_args
example_compile_args = base_compile_args
```

## Best Practices

See also `agents/docs/build-system.md`:

1. **NO Embedded Python Scripts** - Extract to standalone files in `ci/meson/`
2. **Configuration as Data** - Define settings in Python config files, not meson.build
3. **Extract Complex Logic to Python** - Meson is declarative, Python handles logic
4. **Testable, Type-Checked Scripts** - All scripts should have type hints and be testable

## Testing

To verify the build system changes:
```bash
# Run all tests
bash test

# Run C++ tests only
bash test --cpp

# Compile specific examples
bash test --examples Blink DemoReel100
```
