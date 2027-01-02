# Lint Module

Python implementation of the FastLED comprehensive linting suite.

## Overview

This module replaced the 589-line bash `./lint` script with a Python implementation following the trampoline pattern (similar to `./test` → `test.py`).

## Architecture

### Trampoline Pattern

The root `./lint` script is a short bash trampoline (`lint`): it runs `uv sync`
only when `.venv` is missing, then runs `PYTHONPATH=. uv run --no-sync ci/lint.py "$@"`.

All logic is implemented in Python under `ci/lint/` (entry point `ci/lint.py`).

### Module Structure

```
ci/lint/
├── __init__.py              # Package initialization
├── args_parser.py           # CLI argument parsing
├── banned_build_tools.py    # Repo-wide ban on the non-fbuild board build tool
├── banned_linkers.py        # Only reld may be the linker for host builds
├── blink_lockdown.py        # Freezes examples/Blink/Blink.ino
├── check_size_thresholds.py # Freezes size-check workflow thresholds
├── clang_tidy/              # clang-tidy support (noexcept_platforms.py)
├── duration_tracker.py      # Timing and summary table generation
├── knowledge_base.py        # docs/knowledge/ frontmatter and index list
├── orchestrator.py          # Parallel execution engine
├── output_capture.py        # Thread-safe output buffering
├── pch_strict_flags.py      # PCH builds keep strict validation flags
├── pyrighter_any.py         # Bans Any / untyped dict access in ci/ Python
├── root_project_ini_lockdown.py # Justification comments on root platformio.ini
├── stage_impls.py           # Stage implementation (C++, JS, Python)
├── stages.py                # LintStage dataclass definition
└── workflow_uv_python.py    # Workflow Python invocations must use uv run
```

### Core Classes

**LintStage** (`stages.py`):
- Dataclass representing a single lint stage
- Contains: name, display_name, run_fn, timeout, dependencies

**DurationTracker** (`duration_tracker.py`):
- Tracks start/end times for each stage
- Generates formatted summary table matching bash output

**LintOrchestrator** (`orchestrator.py`):
- Manages parallel execution with `ThreadPoolExecutor`
- Starts all stages at once (`LintStage.dependencies` is not enforced yet)
- Captures and replays stage output
- Handles timeouts and Ctrl-C cleanup

**LintArgs** (`args_parser.py`):
- Parsed command-line arguments
- Flags (`ci/lint/args_parser.py`): `--js`, `--cpp`, `--no-fingerprint`, `--full`, `--iwyu`, `--strict`, `--tidy`, `--rust` / `--no-rust` (default `--rust`), `--fix`, `--skip-meson`, plus optional file arguments

### Stage Implementations

**Python Pipeline** (sequential within one stage, `run_python_pipeline` in `stage_impls.py`):
1. **ruff**: Linting and formatting
2. **ty**: Fast type checking
3. **pyrighter**: Bans `Any` / untyped dict access (always on)
4. **pyright**: Strict type checking (only with `--strict`)

**C++ Linting** (`run_cpp_and_iwyu` in `ci/lint.py`):
1. Fingerprint cache check
2. clang-format (the folder list in `stage_impls.py` is empty; the per-folder runs are commented out)
3. Unified C++ checker: the Rust `fastled-lint` binary (`ci/lint_cpp_rs`) by default, or the Python path `ci/lint_cpp/run_all_checkers.py` with `--no-rust`. `--no-rust` is not equivalent: it omits every check that lives only in the Rust binary, including the unity-build checks. A passing `--no-rust` run also marks the shared C++ lint cache as successful, so a later default run can skip those checks until a C++ file changes
4. IWYU pragma check and IWYU analysis (IWYU analysis runs with `--full`, `--iwyu`, or `--strict`)
5. clang-tidy (only with `--tidy`)
6. ESP `FL_NO_EXCEPT` check (see the section at the end of this file)

**JavaScript Linting**:
1. Auto-setup ESLint if needed
2. Run fast JS linting (Node.js + ESLint)

## Execution Modes

### Parallel Mode (2+ stages)

When running multiple stages (e.g., `bash lint`):
- All stages start simultaneously in separate threads
- Python pipeline runs ruff → ty → pyrighter → pyright (pyright only with `--strict`) sequentially
- C++ and JS run independently
- Output captured and replayed after completion
- Summary table shows all durations

### Inline Mode (single stage)

When running a single stage (e.g., `bash lint --js`):
- Stage runs in main thread
- Output printed immediately
- No parallelization overhead

## Fingerprint Caching

Stages use fingerprint caching to skip unchanged files:
- **C++ linting**: `ci.cpp_lint_cache.py`
- **Python linting** (pyright): `ci.python_lint_cache.py`
- **JavaScript linting**: `ci.js_lint_cache.py`

Cache behavior:
- `check_*_files_changed()` → True if linting needed
- `mark_*_lint_success()` → Mark cache success (JavaScript: `mark_lint_success()`)
- `invalidate_*_cache()` → Invalidate on failure (JavaScript: `invalidate_cache()`)
- `--no-fingerprint` bypasses all caches

## Error Handling

### KeyboardInterrupt

All exception handlers follow the KBI linter pattern:
```python
except KeyboardInterrupt:
    _thread.interrupt_main()
    raise
```

### Timeout Handling

Each stage has a timeout (`LintStage.timeout`, default 300s in `ci/lint/stages.py`; the Python pipeline uses 480s, C++ 600s, JavaScript 120s, meson 30s):
- ThreadPoolExecutor enforces timeouts via `future.result(timeout=...)`
- On timeout: stage marked as failed, execution continues

### Cleanup Guarantees

Temp directories cleaned up via `try/finally`:
```python
try:
    self.tmpdir = Path(tempfile.mkdtemp(prefix="fastled_lint_"))
    # ... run stages ...
finally:
    if self.tmpdir and self.tmpdir.exists():
        shutil.rmtree(self.tmpdir, ignore_errors=True)
```

## Platform Compatibility

### Windows Shell Handling

JavaScript linting uses `shell=True` on Windows to properly invoke bash scripts:
```python
if sys.platform in ("win32", "cygwin", "msys"):
    result = subprocess.run("bash ci/lint-js-fast", shell=True, ...)
else:
    result = subprocess.run(["bash", "ci/lint-js-fast"], ...)
```

### Cross-Platform Paths

All paths use `pathlib.Path` for cross-platform compatibility.

## Testing

Test directory `tests/ci/lint/` currently contains only package stubs (`__init__.py`, `helpers/__init__.py`); there is no `conftest.py` and no test modules yet:
- Future: Dual-execution tests (bash vs Python parity)
- Future: Flag combination tests
- Future: Parallel safety tests

## Migration from Bash

### What Changed

**Before** (bash script):
- 589 lines of complex bash
- Manual background job management (`&`, `wait $!`)
- Temp file parsing for metadata
- Complex parallel coordination

**After** (Python implementation):
- Python modules under `ci/lint/`
- ThreadPoolExecutor for parallel execution
- Proper exception handling
- Type-safe with dataclasses

### Preserved Behavior

All functionality preserved:
- ✅ Exact CLI flags and help text
- ✅ Parallel execution (3 stages: Python, C++, JS)
- ✅ Fingerprint caching
- ✅ Duration tracking and summary table
- ✅ Exit codes (0=success, 1=failure, 130=interrupt)
- ✅ Output format (headers, emojis, AI hints)

### Performance

Comparable performance to bash:
- Parallel mode: ~2s for all stages (with cache hits)
- Python overhead: <100ms
- ThreadPoolExecutor: efficient I/O-bound parallelism

## Future Enhancements

Planned improvements (not in scope for initial refactor):
- [ ] Comprehensive test suite (dual-execution parity tests)
- [ ] Dependency-aware scheduling (currently all stages start immediately)
- [ ] Real-time streaming output (currently buffered)
- [ ] Progress bars for long-running stages
- [ ] Configurable timeouts per stage
- [ ] HTML/JSON output formats for CI integration

## Maintenance

### Adding a New Lint Stage

1. Add function to `stage_impls.py`:
   ```python
   def run_my_linter() -> bool:
       result = subprocess.run([...], capture_output=False)
       return result.returncode == 0
   ```

2. Create stage in `lint.py`:
   ```python
   stages.append(
       LintStage(
           name="my_linter",
           display_name="MY LINTER",
           run_fn=run_my_linter,
           timeout=120.0,
       )
   )
   ```

### Modifying Cache Behavior

Cache modules are in `ci/*_lint_cache.py`:
- Modify `get_*_files()` to change monitored files
- Adjust cache key in `TwoLayerFingerprintCache(cache_dir, "cache_name")` (e.g. `ci/js_lint_cache.py:29`, `"js_lint"`)

## References

- Entry point: `ci/lint.py`
- Module: `ci/lint/`
- Tests: `tests/ci/lint/`
- Similar pattern: `test.py` (test suite trampoline)
# ESP exception annotations

`./lint --cpp` includes the Rust `EspNoexceptChecker`; it also runs with normal
`./lint` and single-file lint. It needs no ESP SDK provisioning or separate CI
workflow. The checker parses source under `src/platforms/esp/` before
preprocessing, so inactive branches and implementation files are checked too.
The optional SD adapters in `src/fl/fs/sd/` are included as well, covering
both Arduino SD and SdFat exception contracts from #4826.

Add `FL_NO_EXCEPT` to matching declarations and definitions. Destructors,
defaulted/deleted functions, function pointer types, and external C declarations
are excluded. A necessary exception requires a signature comment such as
`// ok no noexcept: vendor override contract` with a concrete reason.
Unrecognized syntax is an error; extend the parser's explicit macro
normalization rather than adding a file exemption. Prefer brace initialization
for local objects whose parenthesized syntax resembles a function declaration.

This enforces source annotations. The existing host AST checks and target
compiler builds still validate exception specification compatibility and types.
