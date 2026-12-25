"""The native tests may be skipped only when nothing the build read has changed."""

import ast
import json
import re
from collections.abc import Callable
from pathlib import Path
from typing import cast

import pytest

from ci import ci_skip, native_inputs
from ci.ci_skip import CHECKS, PROJECT_ROOT, Check, Record, decide
from ci.meson.meson_setup_phases import MarkerPaths
from ci.native_inputs import Inputs
from ci.util.meson_example_runner import is_unit_test_build


READ = "src/read.h"
UNREAD = "src/platforms/other.h"


@pytest.fixture
def tree(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    """A repository whose native build has passed and read only src/read.h."""
    root = tmp_path / "repo"
    files = {
        READ: "a",
        UNREAD: "b",
        "tests/unit/a.cpp": "t",
        "tests/data/a.gif": "d",
        "examples/Blink/Blink.ino": "e",
        "examples/Blink/notes.md": "n",
        "ci/meson/build.py": "import ci.helper\n",
        "ci/helper.py": "",
        "meson.build": "flags",
        "tools.toml": "x",
        "system/stdio.h": "s",
    }
    for name, text in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    system = root / "system/stdio.h"
    python = native_inputs.python_files(root)
    assert "ci/helper.py" in python
    found = Inputs(sorted({READ, *python}), {str(system): native_inputs.digest(system)})

    def collect(_root: Path) -> Inputs:
        return found

    monkeypatch.setattr(native_inputs, "collect", collect)
    monkeypatch.setattr(ci_skip, "SHARED_INPUTS", ("tools.toml",))
    rules = (
        "meson.build",
        "ci/meson/**",
        "tests/**",
        "examples/**/*.ino",
    )
    assert set(rules) <= set(native_inputs.RULES)
    monkeypatch.setitem(CHECKS, "native_tests", Check(rules, native=True))
    assert not skips(root)
    assert Record("native_tests", root / "records").native_passed(
        root, CHECKS["native_tests"]
    )
    return root


def skips(root: Path, event: str = "pull_request") -> bool:
    skip, reason = decide(
        "native_tests", root=root, records=root / "records", event=event, full=False
    )
    print(reason)
    return skip


def write(name: str) -> Callable[[Path], object]:
    return lambda root: (root / name).write_text("changed")


def add_package(root: Path) -> None:
    (root / "ci/helper").mkdir()
    (root / "ci/helper/__init__.py").write_text("")


def test_nothing_changed(tree: Path) -> None:
    assert skips(tree)
    assert skips(tree, "merge_group")
    assert not skips(tree, "schedule")


@pytest.mark.parametrize("name", [UNREAD, "examples/Blink/notes.md"])
def test_a_file_the_build_never_read_does_not_matter(tree: Path, name: str) -> None:
    assert write(name)(tree)
    assert skips(tree)


@pytest.mark.parametrize(
    "change",
    [
        write(READ),
        write("tests/unit/a.cpp"),
        write("tests/data/a.gif"),
        write("examples/Blink/Blink.ino"),
        write("meson.build"),
        write("ci/meson/build.py"),
        write("tools.toml"),
        write("system/stdio.h"),
        # A new file can shadow an include or join a glob.
        write("src/platforms/read.h"),
        lambda root: (root / UNREAD).unlink(),
        lambda root: (root / UNREAD).rename(root / "src/platforms/renamed.h"),
        lambda root: (root / "system/stdio.h").unlink(),
        # A package wins over a module of the same name.
        add_package,
    ],
)
def test_a_changed_input_runs(tree: Path, change: Callable[[Path], object]) -> None:
    change(tree)
    assert not skips(tree)


@pytest.mark.parametrize("text", ["", "{}", '{"names": "x"}', "[1"])
def test_a_damaged_input_list_runs(tree: Path, text: str) -> None:
    (inputs,) = (tree / "records").glob("*.inputs")
    inputs.write_text(text)
    try:
        assert not skips(tree)
    except ValueError:
        pass  # `plan` turns this into "run".


@pytest.mark.parametrize("system", [None, [], {}, "x"])
def test_a_record_without_system_files_runs(tree: Path, system: object) -> None:
    (inputs,) = (tree / "records").glob("*.inputs")
    data = cast(dict[str, object], json.loads(inputs.read_text()))
    assert data.pop("system")
    inputs.write_text(json.dumps(data))
    assert not skips(tree)
    inputs.write_text(json.dumps({**data, "system": system}))
    assert not skips(tree)


def test_another_machine_runs(tree: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    def machine() -> list[str]:
        return ["another processor"]

    monkeypatch.setattr(native_inputs, "machine", machine)
    assert not skips(tree)


def test_a_missing_tool_file_is_covered_by_the_tool_version(tmp_path: Path) -> None:
    inside = Path("~/.soldr/not-unpacked-yet/stddef.h").expanduser()
    assert native_inputs.changed_system_file({str(inside): "x"}) is None
    outside = str(tmp_path / "gone.h")
    assert native_inputs.changed_system_file({outside: "x"}) == outside


def test_no_answer_without_a_build(tmp_path: Path) -> None:
    with pytest.raises(RuntimeError):
        native_inputs.collect(tmp_path)


def test_the_real_scripts_are_inputs() -> None:
    files = native_inputs.python_files(PROJECT_ROOT)
    assert {
        "test.py",
        "ci/cross_build.py",
        "ci/native_ci.py",
        "ci/meson/runner.py",
        "ci/util/meson_example_runner.py",
        "ci/compile_pch.py",
        "ci/__init__.py",
    } <= files
    assert not [name for name in files if name.startswith("ci/tests/")]


def test_scripts_started_by_name_are_inputs() -> None:
    """A script that runs in its own process is imported by nobody."""
    # Named by the native scripts, but started only for boards and WASM.
    other = {
        "ci/ci-compile.py",
        "ci/wasm_build.py",
        "ci/wasm_build_library.py",
        "ci/wasm_compile.py",
    }
    files = native_inputs.python_files(PROJECT_ROOT)
    started: set[str] = set()
    for name in files:
        tree = ast.parse((PROJECT_ROOT / name).read_text(encoding="utf-8"))
        for node in ast.walk(tree):
            if isinstance(node, ast.Constant) and isinstance(node.value, str):
                text = node.value
                if text.startswith("ci.") and " " not in text:  # python -m ci.x
                    text = text.replace(".", "/") + ".py"
                if text.endswith(".py") and (PROJECT_ROOT / text).is_file():
                    started.add(text)
    assert "ci/util/meson_example_runner.py" in started
    # `ci-native py` prints the Python tests; the native step does not run them.
    missing = {name for name in started - files - other if "/tests/" not in name}
    assert not missing


def test_scripts_that_meson_starts_are_inputs() -> None:
    files = native_inputs.python_files(PROJECT_ROOT)
    builds = [
        PROJECT_ROOT / "meson.build",
        *(PROJECT_ROOT / "tests").rglob("meson.build"),
        PROJECT_ROOT / "examples/meson.build",
        *(PROJECT_ROOT / "ci/meson").rglob("meson.build"),
    ]
    known = {Path(name).name for name in files}
    started: set[str] = set()
    for build in builds:
        for line in build.read_text(encoding="utf-8").splitlines():
            code = line.split("#")[0]
            started.update(re.findall(r"[/']([\w-]+\.py)'", code))
    assert "discover_profile_tests.py" in started
    # These build boards and WASM only.
    other = {"ci-compile.py", *(name for name in started if name.startswith("wasm_"))}
    assert started - known - other == set()


def test_files_that_no_compiler_reports_are_inputs() -> None:
    def covered(check: str, name: str) -> bool:
        path = PROJECT_ROOT / name
        assert path.is_file()
        rules = CHECKS[check].include
        return any(path in ci_skip._expand(rule, PROJECT_ROOT) for rule in rules)

    assert covered("native_tests", "tests/profile/meson.build")
    assert covered("native_tests", "tests/lsan_suppressions.txt")
    assert covered("native_tests", "tests/data/codec/file.gif")
    assert covered("windows_sources", "ci/tools/array_param_baseline.txt")


def test_the_build_directories_are_the_ones_ci_uses() -> None:
    text = (PROJECT_ROOT / ".github/workflows/ci-labels.yml").read_text("utf-8")
    mode = text.split("template_unit_test.yml")[1].split("build-mode: ")[1].split()[0]
    assert f".build/meson-{mode}" in native_inputs.BUILD_DIRS
    cross = (PROJECT_ROOT / "ci/cross_build.py").read_text("utf-8")
    assert 'PROJECT_ROOT / ".build" / f"cross-{name}"' in cross


def test_the_example_gate_reuses_only_a_complete_unit_test_build(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setenv("GITHUB_ACTIONS", "true")
    assert not is_unit_test_build(tmp_path)
    (tmp_path / "build.ninja").touch()
    markers = MarkerPaths.for_build_dir(tmp_path)
    options = (
        markers.enable_unit_tests,
        markers.enable_examples,
        markers.enable_full_examples,
    )
    for path in options:
        assert not is_unit_test_build(tmp_path)
        path.write_text("True")
    assert is_unit_test_build(tmp_path)
    monkeypatch.delenv("GITHUB_ACTIONS")
    assert not is_unit_test_build(tmp_path)
    monkeypatch.setenv("GITHUB_ACTIONS", "true")
    for damaged in (b"False", b"\xff"):
        options[0].write_bytes(damaged)
        assert not is_unit_test_build(tmp_path)
