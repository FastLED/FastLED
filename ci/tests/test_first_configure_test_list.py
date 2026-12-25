"""The first configure must record the test list for the next run."""

import os
import shutil
from collections.abc import Callable
from pathlib import Path
from types import SimpleNamespace

import pytest

from ci.meson import build_config
from ci.meson.meson_setup_phases import (
    CompilerDetection,
    detect_test_file_changes,
    get_max_dir_mtime,
)


_REPO = Path(__file__).resolve().parents[2]


@pytest.fixture
def configure(tmp_path: Path, monkeypatch: pytest.MonkeyPatch):
    """Run the real first setup; ``during`` replaces the Meson process."""
    tests = tmp_path / "tests"
    (tests / "unit").mkdir(parents=True)
    for name in ("discover_tests.py", "test_config.py"):
        shutil.copy(_REPO / "tests" / name, tests / name)
    _add_test(tmp_path, "one")

    results: dict[str, object] = {
        "resolve_native_linker": ("reld", "reld"),
        "check_obsolete_zig_wrappers": None,
        "detect_compiler_and_cache": CompilerDetection("", "", "", None, None, "", ""),
        "write_meson_native_file": None,
        "build_setup_env": {},
        "build_meson_setup_cmd": ["setup"],
        "compute_source_hashes": SimpleNamespace(
            max_tests_dir_mtime=get_max_dir_mtime(tests)
        ),
    }
    for name, result in results.items():
        monkeypatch.setattr(build_config, name, lambda *_, _r=result, **__: _r)

    def run(during: Callable[[], bool]) -> bool:
        monkeypatch.setattr(
            build_config, "run_meson_setup_command", lambda **_: during()
        )
        return build_config.setup_meson_build(
            tmp_path, tmp_path / "build", build_mode="quick"
        )

    return run


def _add_test(root: Path, name: str) -> None:
    path = root / "tests" / "unit" / f"{name}.cpp"
    path.write_text('#include "test.h"\nFL_TEST_CASE("x") {}\n')
    later = path.stat().st_mtime + 5
    os.utime(path.parent, (later, later))


def _changed(root: Path) -> bool:
    return detect_test_file_changes(
        root, root / "build", get_max_dir_mtime(root / "tests")
    )


def test_second_run_sees_no_test_changes(tmp_path: Path, configure) -> None:
    assert configure(lambda: True)
    assert not _changed(tmp_path)


def test_file_added_during_configure_is_not_missed(tmp_path: Path, configure) -> None:
    def add_during() -> bool:
        _add_test(tmp_path, "two")
        return True

    assert configure(add_during)
    assert _changed(tmp_path)


def test_failed_configure_records_nothing(tmp_path: Path, configure) -> None:
    assert not configure(lambda: False)
    assert _changed(tmp_path)
