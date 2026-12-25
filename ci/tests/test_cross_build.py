"""The Windows and macOS builds that CI makes on Linux."""

import pytest

from ci.cross_build import TARGETS, Toolchain, ninja_goals, render_cross_file
from ci.native_ci import CPP_SMOKE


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
        _ = render_cross_file(TARGETS["macos-arm64"], bad)
