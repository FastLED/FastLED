"""The first configure must record the test list for the next run."""

import os
import shutil
import sys
from collections.abc import Callable
from pathlib import Path
from types import SimpleNamespace

import pytest
from running_process import RunningProcess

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
    before = path.parent.stat().st_mtime
    path.write_text('#include "test.h"\nFL_TEST_CASE("x") {}\n')
    later = max(before, path.stat().st_mtime) + 5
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


def test_unreadable_test_config_does_not_stop_setup(tmp_path: Path, configure) -> None:
    (tmp_path / "tests" / "test_config.py").write_text("raise ImportError('x')\n")
    assert configure(lambda: True)
    assert not (tmp_path / "build" / "test_list_cache.txt").exists()


def test_interrupt_during_discovery_stops_setup(
    tmp_path: Path, configure, monkeypatch: pytest.MonkeyPatch
) -> None:
    def interrupt(_: Path) -> list[str]:
        raise KeyboardInterrupt

    monkeypatch.setattr(build_config, "discover_test_list", interrupt)
    with pytest.raises(KeyboardInterrupt):
        configure(lambda: True)


def test_list_is_utf8_in_any_locale(tmp_path: Path) -> None:
    """``PYTHONUTF8=0`` with the C locale stands in for a cp1252 system."""
    script = (
        "from pathlib import Path\n"
        "from ci.meson.meson_setup_phases import write_test_list\n"
        f"write_test_list(Path({str(tmp_path)!r}), ['unit/\\u6e2c.cpp'], 1.0)\n"
    )
    env = {**os.environ, "PYTHONUTF8": "0", "PYTHONCOERCECLOCALE": "0", "LC_ALL": "C"}
    RunningProcess.run([sys.executable, "-c", script], cwd=_REPO, env=env, check=True)
    text = (tmp_path / "test_list_cache.txt").read_text(encoding="utf-8")
    assert "unit/\u6e2c.cpp" in text


def test_list_in_another_encoding_is_replaced(tmp_path: Path, configure) -> None:
    """A list from before UTF-8 must not force a configure on every run."""
    assert configure(lambda: True)
    (tmp_path / "build" / "test_list_cache.txt").write_bytes(b"unit/\xe9.cpp\n")
    _add_test(tmp_path, "two")
    assert _changed(tmp_path)
    assert not _changed(tmp_path)
