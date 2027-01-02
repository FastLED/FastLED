"""Meson compilation utilities."""

import math
import os
import re
import signal
import sys
import time
from collections import deque
from collections.abc import Callable, Generator, Sequence
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING, Optional, cast

from running_process import RunningProcess

from ci.compile_pch import is_stale_pch_error, purge_pch_artifacts
from ci.early_exit_cache import native_source_content_hash
from ci.meson.cache_utils import (
    check_ninja_skip,
    save_ninja_skip_state,
)
from ci.meson.compiler import get_meson_executable
from ci.meson.link_retry import (
    is_link_permission_denied_error,
    kill_stale_runner_processes,
)
from ci.meson.native_input_guard import (
    NativeInputState,
    prepare_native_inputs,
    save_native_inputs,
)
from ci.meson.output import print_banner
from ci.meson.zccache_retry import (
    find_zccache_transient_failures,
    format_zccache_transient_message,
    is_zccache_transient_failure,
)
from ci.util.cpu_count import effective_cpu_count
from ci.util.global_interrupt_handler import handle_keyboard_interrupt
from ci.util.host_load import load_scale
from ci.util.output_formatter import TimestampFormatter
from ci.util.tee import StreamTee
from ci.util.timestamp_print import ts_print as _ts_print


if TYPE_CHECKING:
    import psutil


# Maximum number of retries when ld.lld fails with 'permission denied' on
# runner.exe / example_runner.exe (Windows-only transient failure; see #2268).
# Each retry waits ``0.5 * (attempt + 1)`` seconds and is preceded by a
# best-effort kill of any stale runner process under the build directory.
_LLD_PERM_DENIED_MAX_RETRIES = 3

# Maximum number of retries when zccache returns exit 113 (daemon overloaded
# or unhealthy) with no compiler diagnostic. Each retry waits
# ``2.0 * (attempt + 1)`` seconds to let the daemon drain its queue. See #4132.
_ZCCACHE_TRANSIENT_MAX_RETRIES = 2

# The cold full-debug/ASan build in #4529 took 1130.84s. Leave headroom for
# slower hosted runners, but keep an absolute bound inside the 45-minute job.
_COMPILE_HARD_TIMEOUT_SECONDS = 1800
# The deadline only ends a build that is no longer progressing (#5398): past
# it, a build still printing build steps keeps running until it goes silent
# for the stall window (scaled by host load) or reaches
# ``_COMPILE_MAX_DEADLINE_FACTOR`` times the deadline.
_COMPILE_STALL_SECONDS = 600.0
_COMPILE_MAX_DEADLINE_FACTOR = 5.0
# Hosted CI jobs time out at 45 minutes; end the build first so the failure
# carries the process-tree diagnostics instead of a bare runner cancellation.
_COMPILE_CI_ABSOLUTE_CAP_SECONDS = 2400.0
_COMPILE_QUIET_WARNING_SECONDS = 300.0
_COMPILE_QUIET_DUMP_SECONDS = 600.0
_COMPILE_POLL_SECONDS = 1.0
# How long to wait for killed compilers to disappear.
_COMPILE_KILL_WAIT_SECONDS = 3.0


class _CompileDeadlineExceeded(RuntimeError):
    """A non-retryable build failure, even when fuzzy targets are available."""


def _absolute_compile_cap(deadline_seconds: float) -> float:
    """Total time a still-progressing build may run past its deadline."""
    cap = deadline_seconds * _COMPILE_MAX_DEADLINE_FACTOR
    if os.environ.get("CI"):
        cap = min(cap, max(deadline_seconds, _COMPILE_CI_ABSOLUTE_CAP_SECONDS))
    return cap


def _compile_process_tree(pid: int | None) -> str:
    """Describe Meson and its compiler children while they are still alive."""
    if pid is None:
        return "Process tree unavailable: no child PID"
    import psutil  # noqa: PLC0415 - diagnostic-only import

    try:
        parent = psutil.Process(pid)
        lines: list[str] = []
        for process in [parent, *parent.children(recursive=True)]:
            try:
                lines.append(
                    f"PID {process.pid}: {process.status()} "
                    f"CPU={process.cpu_times()} CMD={process.cmdline()}"
                )
            except (psutil.NoSuchProcess, psutil.AccessDenied):
                lines.append(f"PID {process.pid}: exited or inaccessible")
        return "\n".join(lines)
    except (psutil.NoSuchProcess, psutil.AccessDenied) as exc:
        return f"Process tree unavailable for PID {pid}: {exc}"


def _suspend_compile_tree(
    parent: "psutil.Process", compilers: "list[psutil.Process]"
) -> None:
    """Suspend the tree and add its processes to ``compilers``.

    Until all are suspended, Ninja can still start another compiler, so look
    again until nothing new turns up.
    """
    import psutil  # noqa: PLC0415 - failure path only

    found = [parent]
    while found:
        for process in found:
            try:
                process.suspend()
            except (psutil.NoSuchProcess, psutil.AccessDenied):
                pass
        known = set(compilers)
        found = [p for p in parent.children(recursive=True) if p not in known]
        compilers.extend(found)


def _kill_processes(
    parent: "psutil.Process", compilers: "list[psutil.Process]"
) -> None:
    """Kill the given processes and the process groups that they lead."""
    import psutil  # noqa: PLC0415 - failure path only

    groups: set[int] = set()
    # Missing on Windows, which has no process groups of this kind.
    getpgid: Callable[[int], int] | None = getattr(os, "getpgid", None)
    killpg: Callable[[int, int], None] | None = getattr(os, "killpg", None)
    sigkill: int | None = getattr(signal, "SIGKILL", None)
    if getpgid is not None:
        tree = {process.pid for process in compilers}
        for compiler in compilers:
            try:
                group = getpgid(compiler.pid)
            except ProcessLookupError:
                continue
            # Only groups led from inside the tree, never our own.
            if group in tree:
                groups.add(group)
    for process in [parent, *compilers]:
        try:
            process.kill()
        except (psutil.NoSuchProcess, psutil.AccessDenied):
            pass
    if killpg is not None and sigkill is not None:
        for group in groups:
            try:
                killpg(group, sigkill)
            except (ProcessLookupError, PermissionError):
                pass


def _kill_compile_tree(pid: int) -> None:
    """Kill Meson and its compilers, and name those that do not go away.

    Not ``running_process.terminate_process_tree``: before and after its kill
    it reads arguments, environment and threads of every process on the host,
    and its timeout does not cover that.

    Ninja gives each command its own process group. That still finds a
    compiler whose wrapper has ended, which is no longer in the tree.
    """
    import psutil  # noqa: PLC0415 - failure path only

    compilers: list[psutil.Process] = []
    try:
        parent = psutil.Process(pid)
    except psutil.NoSuchProcess:
        return
    try:
        _suspend_compile_tree(parent, compilers)
    except psutil.NoSuchProcess:
        pass
    finally:
        # Also after an interrupt: nothing may stay behind suspended.
        _kill_processes(parent, compilers)
    _, alive = psutil.wait_procs(compilers, timeout=_COMPILE_KILL_WAIT_SECONDS)
    pids: list[str] = []
    for process in alive:
        try:
            # A zombie runs nothing; it only waits to be collected.
            if process.status() != psutil.STATUS_ZOMBIE:
                pids.append(f"PID {process.pid}")
        except psutil.NoSuchProcess:
            pass
    if pids:
        _ts_print(
            f"[BUILD] Still running after the kill: {', '.join(pids)}",
            file=sys.stderr,
        )


def _monitored_compile_lines(
    proc: RunningProcess,
    *,
    command: list[str],
    target: str | None,
    started: float,
    deadline_seconds: float | None = None,
) -> Generator[str, None, None]:
    """Drain output, ending the build only once it stops progressing.

    Past ``deadline_seconds`` the build is killed when it has printed nothing
    for the load-scaled stall window, or when it reaches
    ``_COMPILE_MAX_DEADLINE_FACTOR`` times the deadline. A silent hang still
    fails at the first deadline on an unloaded host.
    """
    if deadline_seconds is None:
        deadline_seconds = _COMPILE_HARD_TIMEOUT_SECONDS
    # Loaded while the build starts: on a slow disk the import takes seconds,
    # and during a hang it would hold up the deadline check.
    import psutil  # noqa: F401, PLC0415 - diagnostic-only import

    from ci.util.test_env import dump_thread_stacks  # noqa: PLC0415

    absolute_cap = _absolute_compile_cap(deadline_seconds)
    last_output = time.monotonic()
    last_milestone = "starting Meson compile"
    warned = False
    dumped = False
    extended = False
    stream_ended = False
    with proc.line_iter(timeout=_COMPILE_POLL_SECONDS) as lines:
        while True:
            now = time.monotonic()
            elapsed = now - started
            quiet = now - last_output
            context = (
                f"target={target or 'all'} pid={proc.pid} elapsed={elapsed:.0f}s "
                f"quiet={quiet:.0f}s last={last_milestone}"
            )
            stalled = False
            if elapsed >= deadline_seconds:
                stall_window = _COMPILE_STALL_SECONDS * load_scale()
                stalled = quiet >= stall_window
                if not stalled and not extended and elapsed < absolute_cap:
                    _ts_print(
                        f"[BUILD] Past the {deadline_seconds:.0f}s compile deadline "
                        f"but still progressing; continuing until "
                        f"{stall_window:.0f}s of silence or {absolute_cap:.0f}s "
                        f"total; {context}",
                        file=sys.stderr,
                    )
                    extended = True
            if stalled or elapsed >= absolute_cap:
                reason = "no build progress" if stalled else "absolute cap reached"
                _ts_print(
                    f"[BUILD] ERROR: Hard compilation deadline exceeded ({reason}); "
                    f"{context}; command={command}",
                    file=sys.stderr,
                )
                _ts_print(_compile_process_tree(proc.pid), file=sys.stderr)
                try:
                    if proc.pid is not None:
                        _kill_compile_tree(proc.pid)
                except KeyboardInterrupt as ki:
                    handle_keyboard_interrupt(ki)
                    raise
                except Exception as exc:
                    _ts_print(
                        f"[BUILD] Process-tree termination failed: {exc}",
                        file=sys.stderr,
                    )
                finally:
                    proc.kill()
                raise _CompileDeadlineExceeded(
                    f"Hard compilation deadline exceeded after {elapsed:.0f}s "
                    f"({reason}); {context}"
                )
            if quiet >= _COMPILE_QUIET_WARNING_SECONDS and not warned:
                _ts_print(
                    f"[BUILD] WARNING: Compiler still quiet; {context}; "
                    f"status={proc.poll()}",
                    file=sys.stderr,
                )
                warned = True
            dump_after = _COMPILE_QUIET_DUMP_SECONDS
            if (
                deadline_seconds >= _COMPILE_QUIET_DUMP_SECONDS
                and deadline_seconds - 5 > _COMPILE_QUIET_WARNING_SECONDS
            ):
                dump_after = min(dump_after, deadline_seconds - 5)
            if quiet >= dump_after and not dumped:
                _ts_print(
                    f"[BUILD] Sustained silence: process/tree diagnostic; {context}",
                    file=sys.stderr,
                )
                _ts_print(_compile_process_tree(proc.pid), file=sys.stderr)
                try:
                    dump_thread_stacks()
                except KeyboardInterrupt as ki:
                    handle_keyboard_interrupt(ki)
                    raise
                except Exception as exc:
                    _ts_print(
                        f"[BUILD] Stack diagnostic unavailable: {exc}",
                        file=sys.stderr,
                    )
                dumped = True
            if stream_ended:
                if proc.poll() is not None:
                    return
                time.sleep(_COMPILE_POLL_SECONDS)
                continue
            try:
                line = next(lines)
            except TimeoutError:
                continue
            except StopIteration:
                stream_ended = True
                continue
            last_output = time.monotonic()
            warned = False
            dumped = False
            stripped = line.strip()
            if stripped and ("[" in stripped or "Compiling" in stripped):
                last_milestone = stripped[-180:]
            yield line


@dataclass
class CompileResult:
    """Result of a Meson compilation."""

    success: bool
    error_output: str
    suppressed_errors: list[
        str
    ]  # Validation errors suppressed during quiet mode (max 5)

    # NEW: Path to full error log file (if compilation attempted)
    error_log_file: Optional[Path] = None

    # NEW: Extracted error snippet (key error lines with context)
    error_snippet: Optional[str] = None

    # A hard deadline is not a target-name resolution error and must not be
    # retried as a different fuzzy candidate.
    timed_out: bool = False


# Stale-build patterns matched ONLY against lines that begin with
# `ninja: error:`. The previous loose substring match misfired on routine
# compiler errors that happen to contain "file not found" / "does not exist",
# each false positive costing a ~20-30s full artifact wipe + reconfigure on
# the retry. See #3129 A2.
_NINJA_STALE_BUILD_PATTERNS = (
    "file not found",
    "no such file or directory",
    "missing and no known rule to make it",
    "does not exist",
    "target not found",  # e.g., all-with-examples missing after enable_examples config change
)

# Ninja-graph-level phrases that always indicate stale build state regardless
# of which line prefix they appear on.
_NINJA_GRAPH_STALE_PHRASES = (
    "manifest contains a cycle",
    "failed: regen",
)

# Backwards-compat re-export. Tests or external scripts that imported the old
# name still see the same iterable.
STALE_BUILD_PATTERNS = list(_NINJA_STALE_BUILD_PATTERNS) + [
    "has been modified since the precompiled header",
]


def is_stale_build_error(output: str) -> bool:
    """Check if compilation output indicates a stale build state error.

    A line counts as a stale-build trigger only if EITHER:
    - it starts with ``ninja: error:`` and contains one of the
      ``_NINJA_STALE_BUILD_PATTERNS`` keywords, OR
    - it matches one of ``_NINJA_GRAPH_STALE_PHRASES`` (ninja-graph cycle,
      regen failure), OR
    - it contains ``has been modified since the precompiled header`` — a
      clang PCH-staleness error that survives without ninja's prefix.

    Narrowing to ninja's own error output stops the previous loose substring
    match from misfiring on legitimate compiler errors that happen to contain
    routine phrases like "file not found" or "does not exist". See #3129 A2.
    """
    for raw_line in output.splitlines():
        line_lower = raw_line.strip().lower()
        if not line_lower:
            continue
        if "has been modified since the precompiled header" in line_lower:
            return True
        if any(phrase in line_lower for phrase in _NINJA_GRAPH_STALE_PHRASES):
            return True
        if line_lower.startswith("ninja: error:") and any(
            pattern in line_lower for pattern in _NINJA_STALE_BUILD_PATTERNS
        ):
            return True
    return False


def _is_compilation_error(line: str) -> bool:
    """Detect if a line contains a compilation error pattern.

    Returns:
        True if the line contains an error indicator
    """
    line_lower = line.lower()
    return any(
        pattern in line_lower
        for pattern in [
            "error:",  # Compiler errors
            "note:",  # Compiler diagnostic notes (CRITICAL for context!)
            "warning:",  # Compiler warnings
            "failed:",  # Build system failures
            "fatal error:",  # Catastrophic failures
            "undefined reference",  # Linker errors
            "no such file",  # Missing headers
            "ld returned 1 exit status",  # Linker failure
        ]
    )


def _invalidate_stale_pchs(build_dir: Path) -> None:
    """Find and invalidate any stale PCH files in the build directory."""
    from ci.compile_pch import invalidate_stale_pch

    for pch_file in build_dir.rglob("*.pch"):
        invalidate_stale_pch(pch_file)


# Sidecar marker recording the build.ninja mtime as of the last successful
# pre-compile pass (PCH invalidation + zccache strict-path normalize). When
# build.ninja hasn't changed since that mtime, the pre-compile work is a
# guaranteed no-op and can be skipped. See #3129 A5.
_PRECOMPILE_MTIME_MARKER = ".last-precompile-build-ninja-mtime"


def _read_precompile_mtime_marker(build_dir: Path) -> "float | None":
    """Read the saved build.ninja mtime from the sidecar marker.

    Returns None if the marker is missing or unreadable — caller should
    treat that as "run the pre-compile passes".
    """
    marker = build_dir / _PRECOMPILE_MTIME_MARKER
    try:
        return float(marker.read_text(encoding="utf-8").strip())
    except (OSError, ValueError):
        return None


def _write_precompile_mtime_marker(build_dir: Path, mtime: float) -> None:
    """Persist the current build.ninja mtime to the sidecar marker.

    Best-effort: write failures are non-fatal — worst case is the next
    compile redoes the (idempotent) pre-compile work.
    """
    marker = build_dir / _PRECOMPILE_MTIME_MARKER
    try:
        marker.write_text(f"{mtime}", encoding="utf-8")
    except OSError:
        pass


def _precompile_passes_can_be_skipped(build_dir: Path) -> bool:
    """Return True iff build.ninja mtime matches the marker.

    When True, both ``_invalidate_stale_pchs`` and the strict-path
    normalize call are no-ops by construction (no meson reconfigure has
    rewritten build.ninja since they last ran), and the ~5-20 ms cost
    can be skipped. See #3129 A5.
    """
    build_ninja = build_dir / "build.ninja"
    if not build_ninja.exists():
        return False
    saved = _read_precompile_mtime_marker(build_dir)
    if saved is None:
        return False
    try:
        current = build_ninja.stat().st_mtime
    except OSError:
        return False
    return abs(current - saved) < 1e-6


@dataclass(slots=True)
class _RetryOutcome:
    """Result of ``_retry_ninja``.

    ``output`` accumulates every attempt so downstream diagnostics keep the
    full context; ``latest`` is the output of the last attempt alone so a
    subsequent classifier is not confused by failures that an earlier
    attempt already recovered from.
    """

    returncode: int
    output: str
    latest: str


def _run_precompile_passes(build_dir: Path) -> NativeInputState:
    """Run the passes that must happen before Ninja is invoked.

    The PCH staleness check runs on **every** compile. A PCH is stale when a
    header it was built from changes, and editing a header does not touch
    ``build.ninja`` -- so gating this on build.ninja's mtime (as #3129 A5 did)
    skipped it in exactly the case it exists for, and a build after a header
    edit died with "file ... has been modified since the precompiled header
    was built" until ``--clean``. Ninja does not reliably track the PCH's
    header deps here, which is why the explicit check exists at all.

    The strict-path normalize is different: it repairs what a meson
    reconfigure writes into ``build.ninja``, so it is a genuine no-op while
    build.ninja is unchanged, and keeps the A5 mtime shortcut.
    """
    # Check for stale PCH before invoking Ninja.  Compilers on Windows
    # emit absolute backslash paths in depfiles which Ninja may fail to
    # track correctly, leaving the PCH stale even though headers changed.
    _invalidate_stale_pchs(build_dir)
    native_inputs = prepare_native_inputs(
        build_dir, Path(__file__).resolve().parents[2]
    )
    if native_inputs.invalidated:
        _ts_print(
            f"[MESON] Invalidated {native_inputs.invalidated} ordinary objects "
            "whose changed input content is hidden by timestamps"
        )
    if _precompile_passes_can_be_skipped(build_dir):
        return native_inputs

    # Re-normalize strict-path include flags before every compile (#2378).
    # Meson setup already normalizes once, but ninja can regenerate
    # build.ninja silently when meson.build files change — that
    # regeneration re-introduces the relative + backslash
    # `-Ici/meson/native\fastled.dll.p` form that zccache's
    # --strict-paths=absolute rejects. Running the normalizer here costs
    # ~5-20 ms and is idempotent when nothing changed.
    from ci.meson.build_config import normalize_meson_private_include_paths

    normalize_succeeded = False
    try:
        normalize_meson_private_include_paths(build_dir)
        normalize_succeeded = True
    except KeyboardInterrupt as ki:
        # Ctrl-C during normalization — propagate cleanly so the watchdog
        # and signal-handler chain runs to completion (KBI001).
        handle_keyboard_interrupt(ki)
        raise
    except Exception as e:
        # Non-fatal: if the normalizer fails for any reason, fall through
        # to the compile — the worst case is the original zccache strict-
        # paths error surfaces, which is still better than silently
        # breaking the build at the normalize step.
        _ts_print(
            f"[MESON] ⚠️  Pre-compile normalize_meson_private_include_paths failed: {e}"
        )

    # Persist the marker only when the normalize succeeded -- otherwise the
    # next compile retries it. The marker gates the normalize alone.
    if normalize_succeeded:
        build_ninja = build_dir / "build.ninja"
        try:
            _write_precompile_mtime_marker(build_dir, build_ninja.stat().st_mtime)
        except OSError:
            pass
    return native_inputs


def _retry_ninja(
    cmd: list[str],
    output: str,
    max_retries: int,
    backoff_seconds: float,
    still_transient: Callable[[str], bool],
    describe: Callable[[str, int], str],
    before_retry: Callable[[], None] | None,
    label: str,
    started: float,
    deadline_seconds: float,
    env: dict[str, str] | None,
    output_formatter: TimestampFormatter | None,
) -> _RetryOutcome:
    """Re-invoke the same ninja command while a transient failure persists.

    Shared by the ld.lld permission-denied retry (#2268) and the zccache
    exit-113 retry (#4132). ``still_transient`` is evaluated on the output
    of the *latest* attempt only, so a real defect that surfaces on a retry
    stops the loop instead of being replayed. ``describe`` receives that
    latest output and the 1-based attempt number.

    See ``_RetryOutcome`` for what is returned.
    """
    returncode = -1
    latest = output
    for _attempt in range(max_retries):
        if time.monotonic() - started >= deadline_seconds:
            raise _CompileDeadlineExceeded(
                f"Hard compilation deadline exceeded before {label} retry; "
                f"command={cmd}"
            )
        _ts_print(f"[MESON] ⚠️  {describe(latest, _attempt + 1)}", file=sys.stderr)
        if before_retry is not None:
            before_retry()
        # Linear backoff: gives the daemon / OS / AV time to settle.
        time.sleep(backoff_seconds * (_attempt + 1))
        if time.monotonic() - started >= deadline_seconds:
            raise _CompileDeadlineExceeded(
                f"Hard compilation deadline exceeded before {label} retry; "
                f"command={cmd}"
            )
        try:
            retry_proc = RunningProcess(
                cmd,
                timeout=max(
                    1, math.ceil(deadline_seconds - (time.monotonic() - started))
                ),
                auto_run=True,
                check=False,
                env=env,
                output_formatter=output_formatter,
            )
            for _line in _monitored_compile_lines(
                retry_proc,
                command=cmd,
                target=label,
                started=started,
                deadline_seconds=deadline_seconds,
            ):
                pass
            retry_proc.wait(echo=False, timeout=_COMPILE_POLL_SECONDS)
            returncode = cast(int, retry_proc.returncode)
            latest = str(retry_proc.stdout)
            output = output + "\n" + latest
        except KeyboardInterrupt as ki:
            handle_keyboard_interrupt(ki)
            raise
        except _CompileDeadlineExceeded:
            raise
        except Exception as retry_error:
            _ts_print(
                f"[MESON] ⚠️  Retry invocation failed: {retry_error}",
                file=sys.stderr,
            )
            break

        if returncode == 0:
            _ts_print(
                f"[MESON] ✅ {label} retry succeeded on attempt {_attempt + 1}",
                file=sys.stderr,
            )
            break

        # A different failure means a real defect surfaced — stop retrying
        # and fall through to normal error handling.
        if not still_transient(latest):
            break
    return _RetryOutcome(returncode, output, latest)


def compile_meson(
    build_dir: Path,
    target: Optional[str] = None,
    quiet: bool = False,
    verbose: bool = False,
    build_mode: Optional[str] = None,
    targets: Sequence[str] = (),
) -> CompileResult:
    """
    Compile using Meson.

    Args:
        build_dir: Meson build directory
        target: Specific target to build (None = all)
        quiet: Suppress banner and progress output (used during target fallback retries)
        verbose: Enable verbose output with section banners
        build_mode: Build mode string for display (e.g., "quick", "debug", "release").
                    If None, derived from build directory name.
        targets: Several targets to build in one command, instead of `target`.

    Returns:
        CompileResult with success flag and error_output (empty on success).
    """
    cmd = [
        get_meson_executable(),
        "compile",
        "-C",
        str(build_dir),
        "-j",
        str(effective_cpu_count()),
    ]

    # Derive build mode from build directory name if not provided
    if build_mode is None:
        if "meson-quick" in str(build_dir):
            build_mode = "quick"
        elif "meson-debug-thin" in str(build_dir):
            build_mode = "debug-thin"
        elif "meson-debug" in str(build_dir):
            build_mode = "debug"
        elif "meson-release" in str(build_dir):
            build_mode = "release"
        else:
            build_mode = "unknown"

    # NINJA SKIP OPTIMIZATION: If target is up-to-date, skip the full ninja
    # startup (~2-3s) and return immediately.
    #
    # Conditions checked (~20-50ms total):
    #   1. build.ninja mtime unchanged      → no meson reconfiguration
    #   2. libfastled.a mtime unchanged     → no src/ code changes (proxy)
    #   3. tests/ max source file mtime ≤ saved → no test source modifications
    #   4. Output DLL/exe mtime unchanged   → not rebuilt externally or deleted
    #
    # Only applied to specific targets (not all-build).
    # Overhead: ~20-50ms (os.scandir over tests/ source files). Savings: ~2-3s.
    native_inputs = _run_precompile_passes(build_dir)
    native_source_hash = native_source_content_hash() if target else None
    if target and not native_inputs.changed and check_ninja_skip(build_dir, target):
        if not quiet:
            _ts_print(f"[BUILD] ✓ Target up-to-date (ninja skipped)")
        save_native_inputs(native_inputs)
        return CompileResult(
            success=True,
            error_output="",
            suppressed_errors=[],
            error_log_file=None,
        )

    if targets:
        assert target is None
        cmd.extend(targets)
        if not quiet:
            print_banner("Compile", "📦", verbose=verbose)
            print(f"Compiling: {', '.join(targets)}")
    elif target:
        cmd.append(target)
        if not quiet:
            print_banner("Compile", "📦", verbose=verbose)
            print(f"Compiling: {target}")
    else:
        if not quiet:
            print_banner("Compile", "📦", verbose=verbose)
            print("Compiling all targets...")

    # Show build stage banner (unless in quiet mode for fallback retries)
    # WARNING: Do NOT re-enable quiet mode here! quiet=False is required for:
    #   1. Build progress inspection (users need to see what's being built)
    #   2. Timing information (helps diagnose slow builds)
    #   3. Cache status reporting (shows when artifacts are up-to-date)
    if not quiet:
        _ts_print(f"[BUILD] Building FastLED engine ({build_mode} mode)...")

    # Create compile-errors directory for error logging
    compile_errors_dir = build_dir.parent / "compile-errors"
    compile_errors_dir.mkdir(exist_ok=True)

    # Generate log filename
    test_name_slug = target.replace("/", "_") if target else "all"
    error_log_path = compile_errors_dir / f"{test_name_slug}.log"

    # Pre-link safeguard (#2268): on Windows, kill any stale runner.exe /
    # example_runner.exe processes under this build_dir. Windows refuses to
    # overwrite a running .exe, so a leftover process from a prior invocation
    # will cause ld.lld to fail with "permission denied". This is a no-op on
    # non-Windows platforms.
    _killed = kill_stale_runner_processes(build_dir)
    if _killed:
        _ts_print(f"[MESON] 🧹 Killed {_killed} stale runner process(es) before link")

    # Create tee for error log capture (stdout + stderr merged)
    stderr_tee = StreamTee(error_log_path, echo=False)
    tee_closed = False
    last_error_lines: list[str] = []

    try:
        # Use RunningProcess for streaming output
        proc = RunningProcess(
            cmd,
            timeout=_COMPILE_HARD_TIMEOUT_SECONDS,
            auto_run=True,
            check=False,  # We'll check returncode manually
            output_formatter=TimestampFormatter(),
        )

        # Pattern to detect linking operations (same as streaming path)
        # Example: "[142/143] Linking target tests/test_foo.exe"
        # Note: TimestampFormatter already adds timestamp, so line comes with that prefix
        # We need to match after the TimestampFormatter's output (e.g., "7.11 3.14 [1/1] Linking...")
        link_pattern = re.compile(
            r"\[\d+/\d+\]\s+Linking (?:CXX executable|target)\s+(.+)$"
        )

        # Pattern to detect static library archiving
        archive_pattern = re.compile(r"\[\d+/\d+\]\s+Linking static target\s+(.+)$")

        # Pattern to detect PCH compilation
        # Example: "[1/1] Generating tests/test_pch with a custom command"
        pch_pattern = re.compile(r"\[\d+/\d+\]\s+Generating\s+\S*test_pch\b")

        # Validation error list for suppressed errors during quiet mode (max 5 entries)
        suppressed_errors: list[str] = []

        # Track build stages for progress reporting
        shown_tests_stage = False  # Track if we've shown "Building tests..." message

        # Track what we've seen during build for cache status reporting
        seen_libfastled = False
        seen_libcrash_handler = False
        seen_pch = False
        seen_any_test = False

        # Stream output line by line to rewrite Ninja paths
        # In quiet mode or non-verbose mode, suppress all output (errors shown via error filter)
        # In verbose mode, show full compilation output for detailed debugging
        compile_started = time.monotonic()
        for line in _monitored_compile_lines(
            proc, command=cmd, target=target, started=compile_started
        ):
            # Write to error log (captures both stdout and stderr)
            stderr_tee.write_line(line)

            # Track errors for smart detection
            if _is_compilation_error(line):
                last_error_lines.append(line)
                if len(last_error_lines) > 50:
                    last_error_lines.pop(0)

            # Filter out noisy Meson/Ninja INFO lines that clutter output
            # Note: TimestampFormatter may add timestamp prefix, so check contains not startswith
            stripped = line.strip()
            if " INFO:" in stripped or stripped.startswith("INFO:"):
                continue  # Skip Meson INFO lines
            if "Entering directory" in stripped:
                continue  # Skip Ninja directory change messages
            if "calculating backend command" in stripped.lower():
                continue  # Skip Meson backend calculation message
            # Note: "Can't invoke target" errors are NOT filtered here.
            # They are preserved in output for caller diagnostics (e.g., ambiguous target).
            # The caller controls whether to display them via the quiet parameter.
            if "ninja: no work to do" in stripped.lower():
                continue  # Skip no-work ninja message (already up to date)

            # Check for key build milestones (show even in quiet/non-verbose mode)
            is_key_milestone = False
            custom_message_shown = False

            # Check for library archiving (static libraries like libcrash_handler.a)
            archive_match = archive_pattern.search(stripped)
            if archive_match:
                if "libcrash_handler" in stripped:
                    is_key_milestone = True
                    custom_message_shown = True
                    lib_match = re.search(
                        r"(ci[\\/]meson[\\/]native[\\/]lib\S+\.a)", stripped
                    )
                    if lib_match:
                        rel_path = lib_match.group(1)
                        full_path = build_dir / rel_path
                        try:
                            display_path = full_path.relative_to(Path.cwd())
                        except ValueError:
                            display_path = full_path
                        _ts_print(f"[BUILD] ✓ Core library: {display_path}")
                        seen_libcrash_handler = True

            # Check for PCH compilation
            pch_match = pch_pattern.search(stripped)
            if pch_match:
                is_key_milestone = True
                custom_message_shown = True
                seen_pch = True  # Track that we've seen PCH compilation
                # Extract PCH path from the line
                # Format: "[1/1] Generating tests/test_pch with a custom command"
                pch_path_match = re.search(r"Generating\s+(\S+test_pch)\b", stripped)
                if pch_path_match:
                    rel_path = (
                        pch_path_match.group(1) + ".h.pch"
                    )  # Add extension for display
                    full_path = build_dir / rel_path
                    try:
                        display_path = full_path.relative_to(Path.cwd())
                    except ValueError:
                        display_path = full_path
                    _ts_print(f"[BUILD] ✓ Precompiled header: {display_path}")

            # Check for fastled shared library linking (fastled.dll/fastled.so)
            test_link_match = link_pattern.search(stripped)
            if test_link_match:
                _link_rel_path = test_link_match.group(1)
                _link_stem = Path(_link_rel_path).stem
                if _link_stem == "fastled" and Path(_link_rel_path).suffix.lower() in (
                    ".dll",
                    ".so",
                    ".dylib",
                ):
                    is_key_milestone = True
                    custom_message_shown = True
                    seen_libfastled = True
                    _link_full = build_dir / _link_rel_path
                    try:
                        _link_display = _link_full.relative_to(Path.cwd())
                    except ValueError:
                        _link_display = _link_full
                    _ts_print(f"[BUILD] ✓ Core library: {_link_display}")

            # Check for test/example linking
            if test_link_match:
                if (
                    "tests/" in stripped
                    or "tests\\" in stripped
                    or "examples/" in stripped
                    or "examples\\" in stripped
                ):
                    # Exclude test infrastructure (runner.exe is not a test)
                    # Extract test name from the stripped line
                    test_name_match = re.search(
                        r"[\\/](runner|test_runner|example_runner)\.", stripped
                    )
                    if not test_name_match:
                        seen_any_test = True  # Track that we've seen at least one test
                        # Show "Building tests..." stage message on first test
                        if not shown_tests_stage:
                            _ts_print("[BUILD] Building tests...")
                            shown_tests_stage = True
                        is_key_milestone = True

            # Suppress output unless verbose mode enabled
            # In quiet or non-verbose mode: still print error/failure lines to stderr
            # In verbose mode: show full compilation output for detailed debugging
            # WARNING: The milestone detection below (is_key_milestone) requires quiet=False!
            #   Do NOT suppress milestone messages - they provide essential build progress feedback.
            if quiet or not verbose:
                # Print error and failure lines so compiler errors are never silently swallowed
                # Exception: Store "Can't invoke target" errors in validation list (shown on self-healing)
                stripped_lower = stripped.lower()
                if "error:" in stripped_lower or "FAILED:" in stripped:
                    # In quiet mode, store "Can't invoke target" errors for later diagnostic use
                    # These are shown only when self-healing occurs (all targets fail)
                    if quiet and "can't invoke target" in stripped_lower:
                        # Cap at 5 errors to prevent list bloat
                        if len(suppressed_errors) < 5:
                            suppressed_errors.append(stripped)
                        continue
                    _ts_print(line, file=sys.stderr)
                    continue

                # Show key milestones even in quiet/non-verbose mode
                # But skip if we already printed a custom message (like library path)
                if is_key_milestone and not custom_message_shown:
                    _ts_print(f"[BUILD] {line}")

                continue

            # Rewrite Ninja paths to show full build-relative paths for clarity
            # Ninja outputs paths relative to build directory (e.g., "tests/fx_frame.exe")
            # Users expect to see full paths (e.g., ".build/meson-quick/tests/fx_frame.exe")
            display_line = line
            link_match = link_pattern.search(line)
            if link_match:
                rel_path = link_match.group(1)
                # Convert build-relative path to project-relative path
                full_path = build_dir / rel_path
                try:
                    # Make path relative to project root for cleaner display
                    display_path = full_path.relative_to(Path.cwd())
                    # Rewrite the line with full path
                    display_line = line.replace(rel_path, str(display_path))
                except ValueError:
                    # If path is outside project, show absolute path
                    display_line = line.replace(rel_path, str(full_path))

            # Echo the (possibly rewritten) line (only in verbose mode)
            _ts_print(display_line)

        returncode = cast(int, proc.wait(timeout=_COMPILE_POLL_SECONDS))

        # Write standardized footer to error log
        stderr_tee.write_footer(returncode)
        stderr_tee.close()
        tee_closed = True

        # Save last error snippet if compilation failed
        if returncode != 0 and last_error_lines:
            last_error_path = (
                build_dir.parent / "meson-state" / "last-compilation-error.txt"
            )
            last_error_path.parent.mkdir(exist_ok=True)

            with open(last_error_path, "w", encoding="utf-8") as f:
                f.write(f"# Target: {target or 'all'}\n")
                f.write(f"# Full log: {error_log_path}\n\n")
                f.write("--- Error Context ---\n\n")
                f.write("\n".join(last_error_lines))

        # Check for Meson version incompatibility
        # This appears as "Build directory has been generated with Meson version X.Y.Z, which is incompatible with the current version A.B.C"
        # When detected, suggest reconfiguration (setup_meson_build handles auto-healing)
        output = str(proc.stdout)  # RunningProcess combines stdout and stderr
        if (
            "build directory has been generated with meson version" in output.lower()
            and "incompatible" in output.lower()
        ):
            _ts_print(
                "[MESON] ⚠️  Detected Meson version incompatibility",
                file=sys.stderr,
            )
            _ts_print(
                "[MESON] 💡 Solution: Run 'uv run test.py --clean' to force reconfiguration",
                file=sys.stderr,
            )
            _ts_print(
                "[MESON] 💡 Or: setup_meson_build() will auto-heal on next run",
                file=sys.stderr,
            )
            # Return failure - caller should trigger reconfiguration
            return CompileResult(
                success=False,
                error_output=output,
                suppressed_errors=suppressed_errors,
                error_log_file=error_log_path,
            )

        # Check for Ninja dependency database corruption
        # This appears as "ninja: warning: premature end of file; recovering"
        # When detected, automatically repair the .ninja_deps file
        if "premature end of file" in output.lower():
            _ts_print(
                "[MESON] ⚠️  Detected corrupted Ninja dependency database (.ninja_deps)",
                file=sys.stderr,
            )
            _ts_print(
                "[MESON] 🔧 Auto-repairing: Running ninja -t recompact...",
                file=sys.stderr,
            )

            # Run ninja -t recompact to repair the dependency database
            try:
                repair_proc = RunningProcess(
                    ["ninja", "-C", str(build_dir), "-t", "recompact"],
                    timeout=60,
                    auto_run=True,
                    check=False,
                    env=os.environ.copy(),
                    output_formatter=TimestampFormatter(),
                )
                repair_returncode = repair_proc.wait(echo=False)

                if repair_returncode == 0:
                    _ts_print(
                        "[MESON] ✓ Dependency database repaired successfully",
                        file=sys.stderr,
                    )
                    _ts_print(
                        "[MESON] 💡 Next build should be fast (incremental)",
                        file=sys.stderr,
                    )
                else:
                    _ts_print(
                        "[MESON] ⚠️  Repair failed, but continuing anyway",
                        file=sys.stderr,
                    )
            except KeyboardInterrupt as ki:
                handle_keyboard_interrupt(ki)
                raise
            except Exception as repair_error:
                _ts_print(
                    f"[MESON] ⚠️  Repair failed with exception: {repair_error}",
                    file=sys.stderr,
                )

        # Windows ld.lld 'permission denied' retry (#2268).
        # If the link failed because runner.exe / example_runner.exe was
        # locked (stale runner process or antivirus handle), retry the ninja
        # invocation a few times with a short backoff. This is a no-op on
        # non-Windows platforms because ``is_link_permission_denied_error``
        # returns False off-Windows.
        latest_output = output
        if returncode != 0 and is_link_permission_denied_error(latest_output):

            def _describe_lld(_latest: str, attempt: int) -> str:
                return (
                    f"ld.lld permission denied on runner binary "
                    f"(attempt {attempt}/{_LLD_PERM_DENIED_MAX_RETRIES}) - "
                    f"killing stale runner processes and retrying"
                )

            def _before_lld_retry() -> None:
                _killed_retry = kill_stale_runner_processes(build_dir)
                if _killed_retry:
                    _ts_print(
                        f"[MESON] 🧹 Killed {_killed_retry} stale runner process(es)",
                        file=sys.stderr,
                    )

            _outcome = _retry_ninja(
                cmd,
                output,
                max_retries=_LLD_PERM_DENIED_MAX_RETRIES,
                backoff_seconds=0.5,
                still_transient=is_link_permission_denied_error,
                describe=_describe_lld,
                before_retry=_before_lld_retry,
                label="Link",
                started=compile_started,
                deadline_seconds=_COMPILE_HARD_TIMEOUT_SECONDS,
                env=None,
                output_formatter=TimestampFormatter(),
            )
            returncode = _outcome.returncode
            output = _outcome.output
            latest_output = _outcome.latest

        # zccache exit-113 retry (#4132).
        # zccache under load sometimes returns 113 without running the
        # compiler. That is a daemon problem, not a defect in the code being
        # built, so name it as such and re-invoke ninja: only the failed
        # objects rebuild, and the daemon has had a moment to drain.
        if returncode != 0 and is_zccache_transient_failure(latest_output):

            def _describe_zccache(latest: str, attempt: int) -> str:
                return (
                    format_zccache_transient_message(
                        find_zccache_transient_failures(latest)
                    )
                    + f"\n  Retrying the build "
                    f"(attempt {attempt}/{_ZCCACHE_TRANSIENT_MAX_RETRIES})"
                )

            _outcome = _retry_ninja(
                cmd,
                output,
                max_retries=_ZCCACHE_TRANSIENT_MAX_RETRIES,
                backoff_seconds=2.0,
                still_transient=is_zccache_transient_failure,
                describe=_describe_zccache,
                before_retry=None,
                label="zccache",
                started=compile_started,
                deadline_seconds=_COMPILE_HARD_TIMEOUT_SECONDS,
                env=None,
                output_formatter=TimestampFormatter(),
            )
            returncode = _outcome.returncode
            output = _outcome.output
            latest_output = _outcome.latest

        # Recover from Clang stale-header errors and explicit zccache rebuild
        # refusals, including legacy chained PCHs without import provenance.
        # Drop only PCH artifacts and retry once within the original deadline.
        if returncode != 0 and is_stale_pch_error(latest_output, build_dir):

            def _describe_pch(_latest: str, _attempt: int) -> str:
                return (
                    "STALE PCH DETECTED: compiler or zccache rejected a "
                    "precompiled header. Purging PCHs and retrying once."
                )

            def _before_pch_retry() -> None:
                removed = purge_pch_artifacts(build_dir)
                _ts_print(
                    f"[MESON] 🗑️  Purged {removed} PCH artifact(s)", file=sys.stderr
                )

            _outcome = _retry_ninja(
                cmd,
                output,
                max_retries=1,
                backoff_seconds=0.0,
                still_transient=lambda latest: is_stale_pch_error(latest, build_dir),
                describe=_describe_pch,
                before_retry=_before_pch_retry,
                label="Stale-PCH",
                started=compile_started,
                deadline_seconds=_COMPILE_HARD_TIMEOUT_SECONDS,
                env=None,
                output_formatter=TimestampFormatter(),
            )
            returncode = _outcome.returncode
            output = _outcome.output
            latest_output = _outcome.latest

        if returncode != 0:
            # In quiet mode, don't print failure messages (fallback retries handle this)
            if not quiet:
                _ts_print(
                    f"[MESON] Compilation failed with return code {returncode}",
                    file=sys.stderr,
                )

                # Show error context from compilation output
                error_filter: Callable[[str], None] = _create_error_context_filter(
                    context_lines=20
                )
                output_lines = output.splitlines()
                for line in output_lines:
                    error_filter(line)

                # Check for stale build cache error (missing files)
                if "missing and no known rule to make it" in output.lower():
                    _ts_print(
                        "[MESON] ⚠️  ERROR: Build cache references missing source files",
                        file=sys.stderr,
                    )
                    _ts_print(
                        "[MESON] 💡 TIP: Source files may have been deleted. Run with --clean to rebuild.",
                        file=sys.stderr,
                    )
                    _ts_print(
                        "[MESON] 💡 NOTE: Future builds should auto-detect this and reconfigure.",
                        file=sys.stderr,
                    )

            return CompileResult(
                success=False,
                error_output=output,
                suppressed_errors=suppressed_errors,
                error_log_file=error_log_path,
            )

        # Report cached artifacts (things we didn't see being built)
        # Only report if we saw at least one artifact being built (otherwise it's a no-op build)
        # Note: Show cached messages even in quiet mode - they provide useful build context
        if seen_libfastled or seen_libcrash_handler or seen_pch or seen_any_test:
            # Report cached core libraries
            cached_libs: list[str] = []
            if not seen_libfastled:
                cached_libs.append("fastled (shared)")
            if not seen_libcrash_handler:
                cached_libs.append("libcrash_handler.a")

            if cached_libs:
                _ts_print(
                    f"[BUILD] ✓ Core libraries: up-to-date (cached: {', '.join(cached_libs)})"
                )

            # Report cached PCH
            if not seen_pch:
                _ts_print(f"[BUILD] ✓ Precompiled header: up-to-date (cached)")

        # Don't print "Compilation successful" - the transition to Running phase implies success
        # This was previously conditional on quiet mode, but it's always redundant

        # Save ninja skip state so the next run can bypass ninja for this target.
        if target:
            save_ninja_skip_state(build_dir, target, source_hash=native_source_hash)
        save_native_inputs(native_inputs)

        return CompileResult(
            success=True,
            error_output="",
            suppressed_errors=suppressed_errors,
            error_log_file=None,  # Success - no error log needed
        )

    except _CompileDeadlineExceeded as exc:
        if tee_closed:
            # Retry failures occur after the initial attempt's tee is closed.
            with error_log_path.open("a", encoding="utf-8") as error_log:
                error_log.write(f"{exc}\n")
        else:
            stderr_tee.write_line(str(exc))
            stderr_tee.write_footer(-1)
            stderr_tee.close()
        return CompileResult(
            success=False,
            error_output=str(exc),
            suppressed_errors=[],
            error_log_file=error_log_path,
            timed_out=True,
        )
    except KeyboardInterrupt as ki:
        handle_keyboard_interrupt(ki)
        raise
    except Exception as e:
        _ts_print(f"[MESON] Compilation failed with exception: {e}", file=sys.stderr)
        return CompileResult(
            success=False,
            error_output=str(e),
            suppressed_errors=[],
            error_log_file=None,
        )


def _create_error_context_filter(
    context_lines: int = 20, max_unique_errors: int = 3
) -> Callable[[str], None]:
    """
    Create a filter function that only shows output when errors are detected.

    The filter accumulates output in a circular buffer. When an error pattern
    is detected, it outputs the buffered context (lines before the error) plus
    the error line, and then continues outputting for context_lines after.

    This version is smart about duplicate errors - it shows the first few instances
    of each unique error, then summarizes the rest to prevent output truncation.

    Args:
        context_lines: Number of lines to show before and after error detection
        max_unique_errors: Maximum unique errors to show before summarizing.
                          Use 0 for unlimited (show all errors).

    Returns:
        Filter function that takes a line and returns None (consumes line)
    """
    # Context sizing: use caller's requested amount (default 20).
    # The max_unique_errors limit already prevents output explosion when many
    # errors occur; capping context_lines to 5 was hiding short compiler errors.

    # Circular buffer for context before errors
    pre_error_buffer: deque[str] = deque(maxlen=context_lines)

    # Counter for lines after error (to show context after error)
    post_error_lines = 0

    # Track if we've seen any errors
    error_detected = False

    # Track seen error signatures to avoid showing identical errors repeatedly
    seen_errors: set[str] = set()
    error_count = 0
    max_unique_errors_to_show = max_unique_errors  # 0 means show all

    # Track file context for better error reporting
    current_file: str | None = None

    # Error patterns (case-insensitive)
    error_patterns = [
        "error:",
        "failed",
        "failure",
        "FAILED",
        "ERROR",
        ": fatal",
        "assertion",
        "segmentation fault",
        "core dumped",
    ]

    def filter_line(line: str) -> None:
        """Process a line and print it if it's part of error context."""
        nonlocal post_error_lines, error_detected, error_count, current_file

        # Skip extremely long lines (>800 chars) - these are almost always compilation commands with no diagnostic value
        # Typical error lines are 50-200 chars; compilation commands are 1000-2000+ chars
        if len(line) > 800:
            return

        # Also skip lines that look like compilation commands (red ANSI code + quotes + flags)
        if "[91m" in line and '"' in line and ("-I" in line or "-D" in line):
            return

        # Track current file being compiled for context
        if "Compiling" in line or "Generating" in line:
            # Extract filename from compilation lines
            file_match = re.search(r"([^\\/]+\.(cpp|h|ino))", line)
            if file_match:
                current_file = file_match.group(1)

        # Check if this line contains an error pattern
        line_lower = line.lower()
        is_error_line = any(pattern.lower() in line_lower for pattern in error_patterns)

        if is_error_line:
            error_count += 1

            # Extract error signature (first 100 chars of error for deduplication)
            error_sig = line_lower[:100]

            # Check if we've seen this exact error before
            is_new_error = error_sig not in seen_errors
            if is_new_error:
                seen_errors.add(error_sig)

            # Only show first N unique errors to prevent truncation
            # max_unique_errors_to_show == 0 means unlimited (show all)
            should_show = (
                max_unique_errors_to_show == 0
                or len(seen_errors) <= max_unique_errors_to_show
            )

            if should_show:
                # Error detected! Output all buffered pre-context
                if not error_detected:
                    # First error - show header and pre-context
                    _ts_print(
                        "\n[MESON] ⚠️  Compilation errors detected - showing diagnostic output:"
                    )
                    _ts_print("-" * 80)
                    error_detected = True

                # Show which file this error is from if we have context
                if current_file and is_new_error:
                    _ts_print(f"\n[ERROR in {current_file}]")

                # Output buffered pre-context
                for buffered_line in pre_error_buffer:
                    _ts_print(buffered_line)

                # Output this error line with red color highlighting
                _ts_print(f"\033[91m{line}\033[0m")

                # Start counting post-error lines
                post_error_lines = context_lines

            elif (
                is_new_error
                and max_unique_errors_to_show > 0
                and len(seen_errors) == max_unique_errors_to_show + 1
            ):
                # First suppressed error - show summary (only when limit is active)
                _ts_print("\n" + "=" * 80)
                _ts_print(
                    f"[MESON] 📋 Showing first {max_unique_errors_to_show} unique errors - suppressing duplicates to prevent truncation"
                )
                _ts_print(
                    f"[MESON] 💡 Run with --verbose flag to see all compilation errors"
                )
                _ts_print("=" * 80)

            # Don't buffer this line (already handled)
            return

        if post_error_lines > 0:
            # We're in the post-error context window
            # Skip massive compilation command lines (they add 1000+ chars with no diagnostic value)
            if not (
                line.strip().startswith('"')
                and ("-I" in line or "-D" in line)
                and len(line) > 500
            ):
                _ts_print(line)
            post_error_lines -= 1
            return

        # No error detected yet - buffer this line for potential future context
        # Don't print anything - just accumulate in buffer
        # Skip massive compilation command lines from the buffer (they're noise in error context)
        # These lines typically start with a quoted path and contain many -I/-D flags
        if not (
            line.strip().startswith('"')
            and ("-I" in line or "-D" in line)
            and len(line) > 500
        ):
            pre_error_buffer.append(line)

    return filter_line
