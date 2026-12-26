"""A lint stage that takes too long says so, and a cold linter build is not its fault."""

import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import Callable, Optional

import psutil
import pytest

from ci.lint import stage_impls
from ci.lint.duration_tracker import DurationTracker
from ci.lint.orchestrator import LintOrchestrator
from ci.lint.stages import LintStage


def _stage(
    name: str,
    seconds: float,
    timeout: float,
    prepare_fn: Optional[Callable[[], None]] = None,
) -> LintStage:
    def run() -> bool:
        time.sleep(seconds)
        return True

    return LintStage(
        name=name,
        display_name=name,
        run_fn=run,
        prepare_fn=prepare_fn,
        timeout=timeout,
    )


def test_a_late_stage_is_reported_with_its_name_and_limit(
    capsys: pytest.CaptureFixture[str],
) -> None:
    # Before Python 3.11 a future raises its own TimeoutError, not the built-in.
    stages = [_stage("slow_stage", 0.5, 0.05), _stage("fast_stage", 0.0, 5.0)]
    assert not LintOrchestrator(stages, DurationTracker()).run()
    output = capsys.readouterr().out
    assert "slow_stage TIMEOUT (>0.05s)" in output
    assert "ERROR" not in output
    assert "fast_stage completed" in output


def test_preparing_a_stage_does_not_count_against_its_limit(
    capsys: pytest.CaptureFixture[str],
) -> None:
    prepared = _stage("prepared", 0.0, 0.3, prepare_fn=lambda: time.sleep(0.8))
    stages = [prepared, _stage("other", 0.0, 5.0)]
    assert LintOrchestrator(stages, DurationTracker()).run()
    assert "prepared completed" in capsys.readouterr().out


@pytest.mark.parametrize("parallel", [True, False])
def test_a_failed_preparation_fails_only_its_own_stage(
    parallel: bool, capsys: pytest.CaptureFixture[str]
) -> None:
    def fail() -> None:
        raise RuntimeError("linter build failed")

    stages = [_stage("other", 0.0, 5.0), _stage("broken", 0.0, 5.0, prepare_fn=fail)]
    assert not LintOrchestrator(stages, DurationTracker(), parallel).run()
    output = capsys.readouterr().out
    assert "broken FAILED: Exception: linter build failed" in output
    assert not parallel or "other completed" in output


@dataclass
class _Result:
    returncode: int


@pytest.mark.parametrize(
    ("no_fingerprint", "use_rust", "changed", "builds"),
    [
        (False, True, True, 1),
        (True, True, False, 1),
        (False, True, False, 0),  # The checks are skipped, so no build either.
        (False, False, True, 0),
    ],
)
def test_the_linter_is_built_only_for_checks_that_run(
    monkeypatch: pytest.MonkeyPatch,
    no_fingerprint: bool,
    use_rust: bool,
    changed: bool,
    builds: int,
) -> None:
    limits: list[float] = []

    def run(
        cmd: list[str], *, capture_output: bool, timeout: float, on_timeout: object
    ) -> _Result:
        assert cmd[-1] == "ci.lint_cpp.rust_binary_cache"
        assert not capture_output and on_timeout is not None
        limits.append(timeout)
        return _Result(0)

    monkeypatch.setattr(stage_impls, "check_cpp_files_changed", lambda: changed)
    monkeypatch.setattr(stage_impls.RunningProcess, "run", run)
    stage_impls.build_cpp_linter(no_fingerprint, use_rust)
    assert limits == [stage_impls.LINTER_BUILD_TIMEOUT] * builds


def test_a_failed_linter_build_is_an_error(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(stage_impls.RunningProcess, "run", lambda *_a, **_k: _Result(1))
    with pytest.raises(RuntimeError, match="linter could not be built"):
        stage_impls.build_cpp_linter(no_fingerprint=True, use_rust_cpp_lint=True)


def test_a_stuck_linter_build_is_stopped_with_everything_it_started(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    # Like uv, soldr and the compiler, the process that hangs is not the direct child.
    pid_file = tmp_path / "pid"
    compiler = (
        "import os, pathlib, time;"
        f"pathlib.Path({str(pid_file)!r}).write_text(str(os.getpid())); time.sleep(60)"
    )
    build = (
        f"import subprocess, sys; subprocess.run([sys.executable, '-c', {compiler!r}])"
    )
    monkeypatch.setattr(
        stage_impls, "LINTER_BUILD_COMMAND", [sys.executable, "-c", build]
    )
    monkeypatch.setattr(stage_impls, "LINTER_BUILD_TIMEOUT", 3.0)
    with pytest.raises(RuntimeError, match="took more than 3s"):
        stage_impls.build_cpp_linter(no_fingerprint=True, use_rust_cpp_lint=True)
    compiler_pid = int(pid_file.read_text())
    for _ in range(50):
        if not psutil.pid_exists(compiler_pid):
            break
        time.sleep(0.1)
    assert not psutil.pid_exists(compiler_pid)
