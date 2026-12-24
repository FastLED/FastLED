"""Failing ``lint`` and ``header-perf`` jobs must say what failed (#5693)."""

import json
from pathlib import Path

import pytest

from ci.perf.compile_perf import CompilePerfAnalyzer, check_thresholds
from ci.report_arduino_lint import main as report_arduino_lint
from ci.util.github_env import format_error_annotation


WORKFLOWS = Path(__file__).resolve().parents[2] / ".github" / "workflows"


def _github(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> Path:
    summary = tmp_path / "summary.md"
    monkeypatch.setenv("GITHUB_ACTIONS", "true")
    monkeypatch.setenv("GITHUB_STEP_SUMMARY", str(summary))
    return summary


def test_annotation_escapes_workflow_command_syntax() -> None:
    assert (
        format_error_annotation("a:b,c", "50% off\nnext")
        == "::error title=a%3Ab%2Cc::50%25 off%0Anext"
    )


def test_threshold_breach_reports_value_and_limit(
    monkeypatch: pytest.MonkeyPatch,
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
) -> None:
    summary = _github(monkeypatch, tmp_path)
    trace = tmp_path / "trace.json"
    trace.write_text(
        json.dumps({"traceEvents": [{"name": "ExecuteCompiler", "dur": 2130300}]})
    )
    thresholds = tmp_path / "thresholds.json"
    thresholds.write_text(json.dumps({"total_compile_time_ms": 2000}))

    assert not check_thresholds(CompilePerfAnalyzer(str(trace)), thresholds)

    expected = "Total compile time 2130.3ms exceeds threshold 2000ms"
    assert f"::error title=header-perf::{expected}" in capsys.readouterr().out
    assert expected in summary.read_text()


def test_arduino_lint_report_names_only_failed_error_rules(
    monkeypatch: pytest.MonkeyPatch,
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
) -> None:
    summary = _github(monkeypatch, tmp_path)
    # Shape written by arduino-lint 1.3.0 --report-file.
    rules = [
        {"ID": "LS001", "brief": "ok", "result": "pass", "level": "NOTICE"},
        {"ID": "LS004", "brief": "submodule", "result": "fail", "level": "WARNING"},
        {
            "ID": "LS005",
            "brief": "symlink",
            "result": "fail",
            "level": "ERROR",
            "message": "Symlink(s) found:\n  BAD.md",
        },
    ]
    report = tmp_path / "report.json"
    report.write_text(json.dumps({"projects": [{"path": "lib", "rules": rules}]}))

    assert report_arduino_lint([str(report)]) == 0

    out = capsys.readouterr().out
    assert (
        "::error title=arduino-lint LS005 (symlink)::"
        "lib: Symlink(s) found:%0A  BAD.md" in out
    )
    assert out.count("::error") == 1
    assert "LS005" in summary.read_text()


def test_missing_arduino_lint_report_is_still_named(
    monkeypatch: pytest.MonkeyPatch,
    tmp_path: Path,
    capsys: pytest.CaptureFixture[str],
) -> None:
    _github(monkeypatch, tmp_path)
    assert report_arduino_lint([str(tmp_path / "absent.json")]) == 0
    assert "::error title=arduino-lint::failed before" in capsys.readouterr().out


def test_workflows_annotate_their_failing_path() -> None:
    lint = (WORKFLOWS / "arduino_library_lint.yml").read_text(encoding="utf-8")
    assert "report-file: arduino-lint-report.json" in lint
    assert "-m ci.report_arduino_lint arduino-lint-report.json" in lint
    perf = (WORKFLOWS / "header-perf.yml").read_text(encoding="utf-8")
    assert "::error title=header-perf::Failed step:" in perf
