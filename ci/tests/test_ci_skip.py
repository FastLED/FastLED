"""CI may skip a check only when nothing it reads has changed since a pass."""

import os
import re
import shutil
import sys
from collections.abc import Callable
from datetime import datetime, timezone, tzinfo
from pathlib import Path
from typing import cast

import pytest
from running_process import PIPE, RunningProcess, TimeoutExpired

from ci import ci_skip
from ci.ci_skip import CHECKS, PROJECT_ROOT, SHARED_INPUTS, Check, decide


WORKFLOW = PROJECT_ROOT / ".github" / "workflows" / "template_unit_test.yml"


@pytest.fixture
def tree(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> Path:
    """A small repository in which the `demo` check has passed once."""
    root = tmp_path / "repo"
    files = {
        "src/a.h": "a",
        "src/b.h": "b",
        "src/.config": "c",
        "data/table.bin": "1",
        "docs/note.md": "n",
        "tools.toml": "flags",
    }
    for name, text in files.items():
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)
    monkeypatch.setattr(ci_skip, "SHARED_INPUTS", ("tools.toml",))
    demo = Check(("src/**", "src/.config", "data/**"), ("**/built/**",))
    monkeypatch.setitem(CHECKS, "demo", demo)
    assert not skips(root)
    assert ci_skip.Record("demo", root / "records").passed()
    return root


def skips(root: Path, event: str = "pull_request", *, full: bool = False) -> bool:
    records = root / "records"
    skip, reason = decide("demo", root=root, records=records, event=event, full=full)
    print(reason)
    return skip


def test_unchanged_inputs_skip(tree: Path) -> None:
    assert skips(tree)
    (tree / "docs/note.md").write_text("edited")
    (tree / "src/built").mkdir()
    (tree / "src/built/out.o").write_text("output")
    assert skips(tree)


CHANGES: dict[str, Callable[[Path], object]] = {
    "edited header": lambda root: (root / "src/a.h").write_text("A"),
    "added file": lambda root: (root / "src/c.h").write_text("c"),
    "deleted file": lambda root: (root / "src/b.h").unlink(),
    "renamed file": lambda root: (root / "src/b.h").rename(root / "src/d.h"),
    "hidden config": lambda root: (root / "src/.config").write_text("C"),
    "data file": lambda root: (root / "data/table.bin").write_text("2"),
    "shared input": lambda root: (root / "tools.toml").write_text("other flags"),
    "input is gone": lambda root: (root / "data/table.bin").unlink(),
}


@pytest.mark.parametrize("change", CHANGES.values(), ids=CHANGES.keys())
def test_any_input_change_runs(tree: Path, change: Callable[[Path], object]) -> None:
    change(tree)
    assert not skips(tree)


def busy_checks(monkeypatch: pytest.MonkeyPatch, times: int) -> None:
    """Make the next ``times`` checks end as zccache-fp does on a busy host."""
    real = ci_skip.Record._run
    left = [times]

    def run(record: ci_skip.Record, *args: str) -> int:
        if "check" in args and left[0]:
            left[0] -= 1
            return 2
        return real(record, *args)

    monkeypatch.setattr(ci_skip.Record, "_run", run)
    monkeypatch.setattr(ci_skip, "RETRY_PAUSE_SECONDS", 0.0)


def test_a_check_that_ends_early_is_asked_again(
    tree: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    busy_checks(monkeypatch, ci_skip.CHECK_ATTEMPTS - 1)
    assert skips(tree)


def test_a_check_that_keeps_failing_runs(
    tree: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    busy_checks(monkeypatch, ci_skip.CHECK_ATTEMPTS)
    assert not skips(tree)


def test_a_failing_check_runs_again(tree: Path) -> None:
    (tree / "src/a.h").write_text("broken")
    assert not skips(tree)
    # The check failed, so nothing recorded a pass.
    assert not skips(tree)


def test_new_tools_run(tree: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    def newer(name: str) -> str:
        return "newer-compiler"

    monkeypatch.setattr(ci_skip, "context", newer)
    assert not skips(tree)


def test_a_damaged_record_runs(tree: Path) -> None:
    ci_skip.Record("demo", tree / "records").file.write_text("garbage")
    assert not skips(tree)


@pytest.mark.parametrize("event", ["workflow_dispatch", "schedule", ""])
def test_full_events_never_skip(tree: Path, event: str) -> None:
    assert not skips(tree, event)


def test_the_full_suite_never_skips(tree: Path) -> None:
    assert not skips(tree, "push", full=True)


def test_plan_runs_on_an_error(tree: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    def broken(name: str) -> str:
        raise OSError("disk")

    output = tree / "output.txt"
    monkeypatch.setenv("GITHUB_OUTPUT", str(output))
    monkeypatch.setenv("GITHUB_EVENT_NAME", "pull_request")
    monkeypatch.setattr(ci_skip, "context", broken)
    ci_skip.plan(["demo"], root=tree, records=tree / "records", full=False)
    assert output.read_text() == "demo=run\n"


@pytest.mark.parametrize("name", sorted(CHECKS))
def test_real_inputs_exist(name: str) -> None:
    check = Check((*CHECKS[name].include, *SHARED_INPUTS))
    assert ci_skip._unmatched(check, PROJECT_ROOT) is None


def test_rust_inputs_cover_every_file_the_linter_tests_name() -> None:
    """A new `include_str!` of a repository file must become an input."""
    sources = PROJECT_ROOT / "ci/lint_cpp_rs/src"
    named: set[str] = set()
    for path in sources.rglob("*.rs"):
        text = path.read_text(encoding="utf-8")
        named.update(
            re.findall(r'include_str!\("(?:\.\./)+((?:src|tests)/[^"]+)', text)
        )
    assert named
    assert named <= set(CHECKS["rust_lint_tests"].include)


def test_only_a_push_to_master_saves_records() -> None:
    text = WORKFLOW.read_text(encoding="utf-8")
    steps = re.split(r"\n      - ", text)
    saves = [s for s in steps if "actions/cache/save@" in s and "ci-passes" in s]
    (save,) = saves
    assert "github.ref == 'refs/heads/master' && github.event_name == 'push'" in save
    assert "always()" not in save


@pytest.mark.parametrize("name", sorted(CHECKS))
def test_steps_run_unless_told_to_skip(name: str) -> None:
    text = WORKFLOW.read_text(encoding="utf-8")
    assert f"steps.plan.outputs.{name} != 'skip'" in text
    assert f"steps.plan.outputs.{name} == 'run'" not in text
    assert f"ci.ci_skip passed {name}" in text


def test_records_are_complete_only_when_every_check_would_skip(
    tree: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setenv("GITHUB_EVENT_NAME", "merge_group")
    monkeypatch.setitem(CHECKS, "other", Check(("docs/**",)))
    marker = tree / "complete"

    def complete(*names: str) -> bool:
        done = ci_skip.complete(
            [*names], root=tree, records=tree / "records", marker=marker
        )
        assert marker.exists() == done  # An earlier answer never stays.
        return done

    assert complete("demo")
    assert marker.read_text() == f"{datetime.now(timezone.utc).date()}\n"
    assert not complete("demo", "other")  # Passed, but nothing was recorded.
    assert complete("demo")
    (tree / "src/a.h").write_text("edited")  # An old record is not enough.
    assert not complete("demo")


def test_a_pass_is_portable_between_checkouts(tree: Path) -> None:
    """The next machine has another path and other file times."""
    other = tree.parent / "elsewhere"
    shutil.copytree(tree, other, copy_function=shutil.copyfile)
    assert skips(other)
    (other / "src/a.h").write_text("edited")
    assert not skips(other)


def test_a_pass_needs_a_plan(tmp_path: Path) -> None:
    assert not ci_skip.Record("js_lint", tmp_path).passed()


def test_an_edit_with_an_old_file_time_runs(tree: Path) -> None:
    header = tree / "src/a.h"
    before = header.stat()
    header.write_text("A")
    os.utime(header, ns=(before.st_atime_ns, before.st_mtime_ns))
    assert not skips(tree)


def test_an_unwritable_record_does_not_fail_a_check_that_passed(
    monkeypatch: pytest.MonkeyPatch, capsys: pytest.CaptureFixture[str]
) -> None:
    def no_answer(_: ci_skip.Record) -> bool:
        raise TimeoutExpired("zccache-fp", 60)

    monkeypatch.setattr(ci_skip.Record, "passed", no_answer)
    monkeypatch.setattr(sys, "argv", ["ci_skip", "passed", "js_lint"])
    assert ci_skip.main() == 0
    assert "pass not recorded" in capsys.readouterr().out


def test_a_pass_expires_with_the_day(monkeypatch: pytest.MonkeyPatch) -> None:
    today = {name: ci_skip.context(name) for name in CHECKS}

    class Tomorrow(datetime):
        @classmethod
        def now(cls, tz: tzinfo | None = None) -> "Tomorrow":
            return cls(2999, 1, 1, tzinfo=tz)

    monkeypatch.setattr(ci_skip, "datetime", Tomorrow)
    expired = {name for name in CHECKS if ci_skip.context(name) != today[name]}
    assert expired == set(CHECKS) - {"rust_lint_tests"}


def test_a_pass_that_does_not_expire_needs_a_pinned_rust() -> None:
    text = (PROJECT_ROOT / "rust-toolchain.toml").read_text(encoding="utf-8")
    assert re.search(r'^channel = "\d+\.\d+\.\d+"$', text, re.MULTILINE)


def test_js_inputs_cover_every_module_the_lint_command_imports() -> None:
    code = (
        "import sys, ci.lint, ci.js_lint_cache;"
        "print(*(m.__file__ for n, m in sys.modules.items()"
        " if n.startswith('ci.') and m.__file__), sep='\\n')"
    )
    result = RunningProcess.run(
        [sys.executable, "-c", code],
        cwd=PROJECT_ROOT,
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        encoding="utf-8",
        check=True,
        timeout=120,
    )
    known = {
        path.resolve()
        for pattern in (*CHECKS["js_lint"].include, *SHARED_INPUTS)
        for path in ci_skip._expand(pattern, PROJECT_ROOT)
    }
    imported = {Path(line).resolve() for line in cast(str, result.stdout).splitlines()}
    assert len(imported) > 5
    assert not {str(path) for path in imported - known}


def test_the_nightly_run_is_a_full_run() -> None:
    folder = WORKFLOW.parent
    nightly = (folder / "full_sanitizer_linux.yml").read_text(encoding="utf-8")
    assert "\n  schedule:\n" in nightly
    assert "uses: ./.github/workflows/template_unit_test.yml" in nightly
    # Only a caller can turn the full suite off, and the plan step passes it on.
    assert "full-suite" not in nightly
    template = WORKFLOW.read_text(encoding="utf-8")
    declared = template.split("      full-suite:\n")[1].split("description:")[0]
    assert "default: true" in declared
    assert '--full "${{ inputs.full-suite }}"' in template


def test_the_cpp_lint_step_always_runs() -> None:
    """`rust_lint_tests` ignores most of src/ because this step checks it."""
    text = WORKFLOW.read_text(encoding="utf-8")
    command = re.compile(r"^ +(?:run: )?bash lint --cpp$", re.MULTILINE)
    steps = [s for s in re.split(r"\n      - ", text) if command.search(s)]
    assert len(steps) == 1, "ci_skip.py needs one step that runs `bash lint --cpp`"
    keys = set(re.findall(r"^        ([\w-]+):", steps[0], re.MULTILINE))
    assert keys == {"id", "background", "run", "shell"}, (
        "no `if` and no `continue-on-error`"
    )
    assert "steps.plan" not in steps[0]
    # The step has to be in the job that skips the tests.
    assert text.count("\n    runs-on:") == 1


def test_the_cpp_lint_applies_every_rule_that_scans_src() -> None:
    """A new `real_tree` test needs a rule in the lint, or "src/**" as an input."""
    sources = PROJECT_ROOT / "ci/lint_cpp_rs/src"
    scanning: set[str] = set()
    production = ""
    for path in sources.rglob("*.rs"):
        code, _, tests = path.read_text(encoding="utf-8").partition("#[cfg(test)]")
        production += code
        if re.search(r"fn real_tree\w*\(", tests):
            scanning.add(path.stem)
    assert scanning == {"adl_barrier", "libc_backstop", "libc_mirror"}
    # Each rule is defined once and used at least once outside the tests.
    for rule in ("adl_barrier_pass(", "libc_backstop_pass(", "LibcMirrorChecker)"):
        uses = production.count(rule) - production.count(f"fn {rule}")
        assert uses >= 1, rule
