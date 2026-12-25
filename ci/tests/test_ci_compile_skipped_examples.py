"""`bash compile` must not report success when @filter skipped every named example."""

from __future__ import annotations

import importlib.util
import sys
from collections.abc import Callable
from pathlib import Path
from typing import cast

import pytest

from ci.boards import Board
from ci.compiler import compilation_orchestrator
from ci.compiler.compilation_orchestrator import BoardCompilationResult
from ci.compiler.compiler import SketchResult


PROJECT_ROOT = Path(__file__).parents[2]
SKIP_REASON = "doesn't match required board=esp32s3"


def _run(monkeypatch: pytest.MonkeyPatch, *args: str) -> int:
    spec = importlib.util.spec_from_file_location(
        "ci_compile_skips_under_test", PROJECT_ROOT / "ci" / "ci-compile.py"
    )
    assert spec is not None
    assert spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    monkeypatch.setattr(sys, "argv", ["ci-compile.py", *args])
    main = cast(Callable[[], int], getattr(module, "main"))
    return main()


def _build_only(monkeypatch: pytest.MonkeyPatch, built: set[tuple[str, str]]) -> None:
    """Replace the compiler: build the given (board, example) pairs, skip the rest."""

    def fake(
        board: Board, examples: list[str], **_kwargs: object
    ) -> BoardCompilationResult:
        chosen = [ex for ex in examples if (board.board_name, ex) in built]
        return BoardCompilationResult(
            ok=True,
            sketch_results=[
                SketchResult(success=True, output="", build_dir=Path("."), example=ex)
                for ex in chosen
            ],
            skipped_examples=[(ex, SKIP_REASON) for ex in examples if ex not in chosen],
        )

    monkeypatch.setattr(compilation_orchestrator, "compile_board_examples", fake)


def test_named_example_skipped_by_its_real_filter_fails(
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    # AutoResearch does not list esp32c3 in its @filter, so nothing is built.
    assert _run(monkeypatch, "esp32c3", "--examples", "AutoResearch") != 0
    out = capsys.readouterr().out
    assert "completed successfully" not in out
    summary = out[out.index("ERROR") :]
    assert "esp32c3" in summary
    assert "AutoResearch" in summary
    assert "required board=" in summary


def test_partly_skipped_run_passes_and_lists_the_skipped(
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    _build_only(monkeypatch, {("uno", "Blink")})
    assert _run(monkeypatch, "uno", "--examples", "Blink,AutoResearch") == 0
    summary = capsys.readouterr().out.split("completed successfully")[1]
    assert "uno: AutoResearch" in summary
    assert SKIP_REASON in summary
    assert "Blink" not in summary


def test_one_board_that_builds_is_enough(
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    _build_only(monkeypatch, {("esp32s3", "AutoResearch")})
    assert _run(monkeypatch, "uno,esp32s3", "--examples", "AutoResearch") == 0
    summary = capsys.readouterr().out.split("completed successfully")[1]
    assert "uno: AutoResearch" in summary
    assert "esp32s3: " not in summary


@pytest.mark.parametrize("keyword", ["all", "smoke"])
def test_sweep_that_skips_everything_still_passes(
    keyword: str, monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    _build_only(monkeypatch, set())
    assert _run(monkeypatch, "uno", "--examples", keyword) == 0
    out = capsys.readouterr().out
    assert "completed successfully" not in out
    assert "Nothing was built" in out


def test_skipped_example_does_not_copy_an_old_firmware(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    from ci.compiler import output_utils

    copied: list[str] = []

    def record_copy(*_args: object) -> bool:
        copied.append("copied")
        return True

    monkeypatch.setattr(output_utils, "copy_build_artifact", record_copy)
    _build_only(monkeypatch, set())
    out = str(tmp_path / "firmware.hex")
    assert _run(monkeypatch, "uno", "--examples", "Blink", "-o", out) != 0
    assert not copied
