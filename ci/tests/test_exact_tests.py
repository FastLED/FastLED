"""`./test --exact-tests`: one build, then every test by itself."""

import time
from dataclasses import dataclass
from pathlib import Path

import pytest

from ci.meson import sequential_runner
from ci.meson.build_timer import BuildTimer
from ci.meson.compile import CompileResult
from ci.meson.phase_tracker import PhaseTracker
from ci.meson.sequential_runner import DirectTestContext, run_exact_tests
from ci.meson.test_execution import MesonTestResult
from ci.util.test_args import parse_args


@dataclass(slots=True)
class Run:
    result: MesonTestResult
    builds: list[list[str]]
    ran: list[str]


def outcome(passed: int, failed: int) -> MesonTestResult:
    return MesonTestResult(
        success=passed > 0 and failed == 0,
        duration=0.0,
        num_tests_run=passed + failed,
        num_tests_passed=passed,
        num_tests_failed=failed,
    )


def run(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    results: dict[str, MesonTestResult],
    compiles: bool = True,
) -> Run:
    """Run with a stand-in compiler and stand-in tests."""
    builds: list[list[str]] = []
    ran: list[str] = []

    def compile_meson(
        build_dir: Path, *, targets: list[str], **_: object
    ) -> CompileResult:
        builds.append(targets)
        return CompileResult(compiles, "" if compiles else "boom", [], None)

    def run_direct_test(ctx: DirectTestContext) -> MesonTestResult:
        ran.append(ctx.meson_test_name)
        return results[ctx.meson_test_name]

    monkeypatch.setattr(sequential_runner, "compile_meson", compile_meson)
    monkeypatch.setattr(sequential_runner, "run_direct_test", run_direct_test)
    timer = BuildTimer()
    timer.start()
    result = run_exact_tests(
        list(results),
        source_dir=tmp_path,
        build_dir=tmp_path,
        build_mode="debug-thin",
        verbose=False,
        log_failures=tmp_path / "failures",
        start_time=time.time(),
        build_timer=timer,
        phase_tracker=PhaseTracker(tmp_path, "debug-thin"),
    )
    return Run(result, builds, ran)


def test_builds_once_and_runs_every_test_in_order(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    done = run(tmp_path, monkeypatch, {"b": outcome(1, 0), "a": outcome(1, 0)})
    assert done.result.success
    assert (done.result.num_tests_run, done.result.num_tests_passed) == (2, 2)
    assert done.builds == [["tests/runner", "tests/b", "tests/a"]]
    assert done.ran == ["b", "a"]
    printed = capsys.readouterr().out.splitlines()
    assert "passed: a" in printed and "passed: b" in printed


@pytest.mark.parametrize("bad", [outcome(0, 1), outcome(0, 0)])
def test_one_bad_test_fails_the_run_but_hides_no_other(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    capsys: pytest.CaptureFixture[str],
    bad: MesonTestResult,
) -> None:
    done = run(tmp_path, monkeypatch, {"a": bad, "b": outcome(1, 0)})
    assert not done.result.success
    assert done.result.failed_test_names == ["a"]
    assert done.ran == ["a", "b"]
    printed = capsys.readouterr().out.splitlines()
    assert "FAILED: a" in printed and "passed: a" not in printed


def test_a_failed_build_runs_nothing(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    done = run(tmp_path, monkeypatch, {"a": outcome(1, 0)}, compiles=False)
    assert not done.result.success
    assert done.ran == []
    assert list((tmp_path / "failures").iterdir())


def test_option_selects_a_cpp_unit_run() -> None:
    args = parse_args(["--exact-tests", "fastled_core", "channel_driver_uart"])
    assert args.exact_tests == ["fastled_core", "channel_driver_uart"]
    assert args.cpp and args.unit and args.test is None


@pytest.mark.parametrize(
    "argv",
    [
        ["--exact-tests"],
        ["--exact-tests", "a", "a"],
        ["--exact-tests", ""],
        ["fastled_core", "--exact-tests", "a"],
        ["--py", "--exact-tests", "a"],
        ["--exact-tests", "a", "--examples"],
        ["--exact-tests", "a", "--integration"],
        # These exit 0 without running a unit test.
        ["--exact-tests", "a", "--setup-only"],
        ["--exact-tests", "a", "--list-tests"],
        ["--exact-tests", "a", "--run", "uno"],
    ],
)
def test_option_rejects_what_it_cannot_run(argv: list[str]) -> None:
    with pytest.raises(SystemExit) as error:
        parse_args(argv)
    assert error.value.code == 2
