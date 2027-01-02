"""The Windows build that CI makes on Linux."""

import re
from pathlib import Path

import pytest

from ci import cross_build
from ci.cross_build import TARGETS, Toolchain, ninja_goals, render_cross_file
from ci.lint_cpp import run_all_checkers
from ci.native_ci import CPP_SMOKE
from ci.tools import check_noexcept
from ci.util.check_files import CheckerResults


TOOLS = Toolchain(cc=["/t/clang"], cxx=["/t/clang++", "--target=x"], ar=["/t/ar"])


@pytest.mark.parametrize("name", TARGETS)
def test_smoke_goals_build_runner_tests_and_examples(name: str) -> None:
    target = TARGETS[name]
    goals = ninja_goals(target, full=False)
    for test in CPP_SMOKE:
        assert f"tests/{test}{target.library_suffix}" in goals
    exe = ".exe" if target.system == "windows" else ""
    assert f"tests/runner{exe}" in goals
    assert f"ci/meson/compile_tests/compile-tests{exe}" in goals


@pytest.mark.parametrize("name", TARGETS)
def test_cross_file_never_describes_the_build_machine(name: str) -> None:
    text = render_cross_file(TARGETS[name], TOOLS)
    assert f"system = '{TARGETS[name].system}'" in text
    assert "needs_exe_wrapper = true" in text
    assert "native" not in text


def test_a_path_that_would_break_the_cross_file_is_refused() -> None:
    bad = Toolchain(cc=["/it's/clang"], cxx=["/t/clang++"], ar=["/t/ar"])
    with pytest.raises(RuntimeError, match="cannot quote"):
        _ = render_cross_file(TARGETS["windows-x64"], bad)


def test_full_goals_name_every_test_that_no_alias_builds() -> None:
    root = Path(__file__).resolve().parents[2]
    source = (root / "tests" / "meson.build").read_text(encoding="utf-8")
    goals = " ".join(ninja_goals(TARGETS["windows-x64"], full=True))
    # One-off targets have a literal name; the test loops are in the aliases.
    pattern = r"= (?:executable|shared_library)\('(\w+)',(.*?)\n\)"
    lone = [
        target.group(1)
        for target in re.finditer(pattern, source, re.S)
        if "build_by_default: false" in target.group(2)
        and f"test('{target.group(1)}'" in source
    ]
    assert len(lone) >= 3
    for name in lone:
        assert f"tests/{name}." in goals


def test_parsed_lint_can_read_the_windows_branches(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(cross_build, "mingw_clang_flags", lambda: ["--target=win"])
    monkeypatch.setenv(check_noexcept.AST_TARGET_ENV, "windows")
    assert check_noexcept._compiler_args(["-std=c++17"]) == [
        "-std=c++17",
        "--target=win",
    ]


@pytest.mark.parametrize(
    "name",
    ["noexcept", "array_param", "dynamic_init", "constant_globals", "associative"],
)
def test_source_check_fails_on_findings_only(
    monkeypatch: pytest.MonkeyPatch, name: str
) -> None:
    lists = {
        key: CheckerResults()
        for key in (
            "noexcept",
            "array_param",
            "dynamic_init",
            "constant_globals",
            "associative",
        )
    }
    lists[name].add_violation("src/x.cpp", 7, "why")
    monkeypatch.setattr(
        run_all_checkers,
        "run_combined_ast_check",
        lambda: run_all_checkers.CombinedAstResults(**lists),
    )
    if name == "constant_globals":  # Proven constants, not findings.
        cross_build.check_sources()
    else:
        with pytest.raises(RuntimeError, match="src/x.cpp:7: why"):
            cross_build.check_sources()
