"""The routine native smoke inventory must never silently become a full sweep."""

import io
import os
import re
import sys
from pathlib import Path
from typing import cast

import pytest
import yaml
from running_process import CompletedProcess, RunningProcess

from ci.cross_build import TARGETS
from ci.native_ci import CPP_SMOKE, PY_SMOKE, main


ROOT = Path(__file__).resolve().parents[2]
WORKFLOWS = ROOT / ".github" / "workflows"


def workflow(name: str) -> dict:
    return yaml.load((WORKFLOWS / name).read_text(), Loader=yaml.BaseLoader)


def test_smoke_manifest_sources_exist_and_is_small() -> None:
    assert 1 <= len(CPP_SMOKE) <= 5
    # Keep master's driver-define checker and add the hermetic issue-sanitizer
    # policy tests as the 11th entry (~0.3s, no network or API key).
    assert 1 <= len(PY_SMOKE) <= 11
    for target, source in CPP_SMOKE.items():
        assert target
        assert (ROOT / source).is_file(), target
    for source in PY_SMOKE:
        assert (ROOT / source).is_file(), source
    assert "fastled_core" in CPP_SMOKE
    assert "channel_driver_uart" in CPP_SMOKE
    # HTTPS certificate checks must not go back to full runs only.
    assert "fl_net_http_native_tls" in CPP_SMOKE
    assert "ci/tests/test_color_reference_corpus.py" in PY_SMOKE


def test_smoke_cli_emits_binary_lf_for_windows_bash_mapfile(monkeypatch) -> None:
    class WindowsTextStream:
        def __init__(self) -> None:
            self.buffer = io.BytesIO()

        def write(self, value: str) -> int:
            self.buffer.write(value.replace("\n", "\r\n").encode())
            return len(value)

    output = WindowsTextStream()
    monkeypatch.setattr(sys, "stdout", output)
    monkeypatch.setattr(sys, "argv", ["native_ci.py", "cpp"])
    assert main() == 0
    assert output.buffer.getvalue() == ("\n".join(CPP_SMOKE) + "\n").encode()


def test_full_label_retriggers_exact_sha_native_suites() -> None:
    data = workflow("unit_test_linux.yml")
    assert {"labeled", "unlabeled", "synchronize"} <= set(
        data["on"]["pull_request"]["types"]
    )
    # The job also runs the examples, so a push that changes one starts it.
    assert "examples/**" in data["on"]["push"]["paths"]
    unit = workflow("unit_test_linux.yml")["jobs"]["test"]["with"]
    assert "ci-full" in unit["full-suite"]


def test_no_workflow_uses_a_windows_machine() -> None:
    """Windows is compiled on Linux by ci/cross_build.py."""
    for path in sorted(WORKFLOWS.glob("*.yml")):
        for line in path.read_text(encoding="utf-8").splitlines():
            code = line.split("#", 1)[0]
            assert not re.search(r"\bwindows-(latest|\d)", code), (path.name, line)


# Beside the native build, and after it. Each run uses exactly one of the two.
WINDOWS_BESIDE = "Compile the tests for Windows"
WINDOWS_AFTER = "Compile the tests for Windows after the native build"


def test_linux_job_compiles_for_windows() -> None:
    for path in WORKFLOWS.glob("*.yml"):
        if "compile-for-windows: false" in path.read_text(encoding="utf-8"):
            # A sanitizer backstop: it finds run-time faults, not build breaks.
            assert path.name == "full_sanitizer_linux.yml"
    for name in (WINDOWS_BESIDE, WINDOWS_AFTER):
        step = native_steps()[name]
        assert "runner.os == 'Linux' && inputs.compile-for-windows" in step["if"]
        assert "continue-on-error" not in step
        assert step["run"].strip() == "uv run ci/cross_build.py $CROSS_SCOPE"
        # No target may be left out by hand.
        assert "--target" not in str(step)
    # The full suite compiles everything.
    assert "inputs.full-suite && '--full'" in str(native_steps()[WINDOWS_AFTER])
    assert set(TARGETS) == {"windows-x64"}


def native_steps() -> dict[str, dict[str, str]]:
    steps = workflow("template_unit_test.yml")["jobs"]["build"]["steps"]
    return {step["name"]: step for step in steps if "name" in step}


def test_only_macos_installs_clang_query() -> None:
    """Linux lint takes it from soldr; an installed one would go unused."""
    steps = native_steps()
    provision = steps.pop("Provision clang-query for macOS AST lint")
    assert provision["if"] == "runner.os == 'macOS'"
    for name, step in steps.items():
        run = step.get("run", "")
        assert "clang-query" not in run and "clang-tools" not in run, name


@pytest.mark.skipif(sys.platform == "win32", reason="runs a CI step in bash")
@pytest.mark.parametrize(
    ("lint", "passes"),
    [
        ("echo 'AST lint tool: clang-query (LLVM version 21.1.5)'", True),
        ("printf 'Finished in 1.77s'; echo 'AST lint tool: clang-query (x)'", True),
        ("echo 'AST lint tool: clang-query (LLVM version 21.1.5)'; exit 1", False),
        ("echo 'C++ linting skipped (no changes)'", False),
    ],
)
def test_cpp_lint_step_fails_without_the_ast_checks(
    tmp_path: Path, lint: str, passes: bool
) -> None:
    """Run the real step with a stand-in for the `lint` script."""
    (tmp_path / "lint").write_text(lint + "\n", encoding="utf-8")
    script = native_steps()["C++ lint (Rust path)"]["run"]
    result = RunningProcess.run(
        ["bash", "--noprofile", "--norc", "-eo", "pipefail", "-c", script],
        cwd=str(tmp_path),
        env={**os.environ, "RUNNER_TEMP": str(tmp_path)},
        check=False,
        timeout=60,
    )
    assert (result.returncode == 0) is passes


def test_a_failing_unit_test_does_not_hide_the_examples() -> None:
    steps = native_steps()
    names = list(steps)
    gate = "Compile and run the example gate"
    # After the unit tests, whose library it reuses.
    assert names.index("Run Native Unit Smoke") < names.index(gate)
    assert names.index("Run All Unit Tests") < names.index(gate)
    condition = steps[gate]["if"]
    assert "!cancelled()" in condition
    assert "run_smoke" not in condition and "run_tests" not in condition
    assert "continue-on-error" not in steps[gate]
    report = steps["Results by part"]
    assert "!cancelled()" in report["if"]
    assert {"UNIT", "EXAMPLES", "WINDOWS"} <= set(report["env"])


def test_checks_beside_the_build_still_fail_the_job() -> None:
    """A background step fails the job at the next wait, not by itself."""
    steps = workflow("template_unit_test.yml")["jobs"]["build"]["steps"]
    names = [step.get("name", "") for step in steps]
    checks = {
        step["id"]: step
        for step in steps
        if "background" in step and step["id"] != "fetch_linker"
    }
    assert set(checks) == {
        "python_lint",
        "js_lint",
        "rust_lint_tests",
        "cpp_lint",
        "doc_budget",
        "python_smoke",
        "prerequisites",
        "run_windows_beside",
    }
    # GitHub runs at most ten background steps at once.
    assert sum("background" in step for step in steps) <= 10
    small = names.index("Let the checks finish first on a small runner")
    assert steps[small]["if"] == "runner.environment == 'github-hosted'"
    for name, step in checks.items():
        assert "continue-on-error" not in step, name
        assert step["shell"] == "bash ci/background_check.sh {0}", name
        assert steps.index(step) < small < names.index("Run Native Unit Smoke")
    # Exactly one wait, for all of them, after the native parts.
    waits = [i for i, step in enumerate(steps) if "wait-all" in step or "wait" in step]
    assert len(waits) == 1 and "wait-all" in steps[waits[0]]
    assert "continue-on-error" not in steps[waits[0]]
    assert names.index(WINDOWS_AFTER) < waits[0]
    # A background step's outcome is known only after the wait.
    assert waits[0] < names.index("Record the native pass")
    assert waits[0] < names.index("Record the Windows source check")
    assert waits[0] < names.index("Results by part")
    assert all(i < waits[0] for i, step in enumerate(steps) if "background" in step)
    # No two of them may change the Python environment at the same time.
    sync = next(step for step in steps if step.get("id") == "sync")
    assert "UV_NO_SYNC=1" in sync["run"]
    report = steps[names.index("Results by part")]["env"].values()
    for name, step in checks.items():
        if name == "run_windows_beside":
            continue  # Two steps share one result; tested on its own below.
        # A skipped background step has no outcome, so each one that can be
        # skipped on Linux needs the reason of its `if` spelled out.
        condition = step.get("if", "").removeprefix("runner.os == 'Linux'")
        condition = condition.removeprefix(" && ")
        skips = {
            "": "",
            "!inputs.full-suite": "inputs.full-suite",
            f"steps.plan.outputs.{name} != 'skip'": (
                f"steps.plan.outputs.{name} == 'skip'"
            ),
        }
        reason = skips[condition]
        fallback = f" || ({reason} && 'skipped')" if reason else ""
        assert f"${{{{ steps.{name}.outcome{fallback} }}}}" in report, name


@pytest.mark.skipif(sys.platform == "win32", reason="runs a CI step in bash")
@pytest.mark.parametrize(
    ("script", "code"),
    [("true", 0), ("false; true", 1), ("false | true", 1), ("exit 3", 3)],
)
def test_the_background_shell_keeps_the_result(
    tmp_path: Path, script: str, code: int
) -> None:
    (tmp_path / "step.sh").write_text(
        f'ls "$RUNNER_TEMP/checks" | grep -q . || exit 9\n{script}\n', encoding="utf-8"
    )
    shell = WORKFLOWS.parents[1] / "ci" / "background_check.sh"
    result = RunningProcess.run(
        ["bash", str(shell), str(tmp_path / "step.sh")],
        cwd=str(tmp_path),
        env={**os.environ, "RUNNER_TEMP": str(tmp_path)},
        check=False,
        timeout=60,
    )
    assert result.returncode == code
    assert not list((tmp_path / "checks").iterdir()), "the marker was left behind"


@pytest.mark.skipif(sys.platform == "win32", reason="runs a CI step in bash")
@pytest.mark.parametrize("outcome", ["success", "skipped", "failure", ""])
def test_the_result_step_reports_every_part(tmp_path: Path, outcome: str) -> None:
    step = native_steps()["Results by part"]
    summary = tmp_path / "summary.md"
    parts = dict.fromkeys(step["env"], "success") | {"CPP_LINT": outcome}
    result = RunningProcess.run(
        ["bash", "--noprofile", "--norc", "-eo", "pipefail", "-c", step["run"]],
        cwd=str(tmp_path),
        env={**os.environ, **parts, "GITHUB_STEP_SUMMARY": str(summary)},
        check=False,
        timeout=60,
    )
    assert (result.returncode == 0) is (outcome in ("success", "skipped"))
    lines = summary.read_text(encoding="utf-8").splitlines()
    assert f"| C++ lint | {outcome or 'none'} |" in lines
    # The parts after the failed one are still listed.
    assert "| CI prerequisites | success |" in lines


def _evaluate(expr: str, context: dict[str, object], ok: bool = True) -> object:
    """Evaluate a GitHub expression; ``ok`` is what ``success()`` would say.

    Covers what this workflow uses: names, strings, ``==``, ``!=``, ``!``,
    ``&&`` and ``||``. A name that is not in the context is empty, as on GitHub.
    """
    text = " ".join(expr.removeprefix("${{").removesuffix("}}").split())
    # Without a status function, GitHub adds "success() &&" to an `if`.
    if not ok and not re.search(r"\b(cancelled|always|failure|success)\(\)", text):
        return False

    def term(found: re.Match[str]) -> str:
        word = found.group(0)
        if word.startswith("'"):
            return word
        if word == "cancelled()":
            return "False"
        operator = {"&&": " and ", "||": " or ", "!": " not "}.get(word)
        if operator:
            return operator
        return repr(context.get(word, ""))

    python = re.sub(r"'[^']*'|cancelled\(\)|&&|\|\||!(?!=)|[A-Za-z][\w.-]*", term, text)
    return cast(object, eval(python.strip(), {"__builtins__": {}}))


def _part_value(expr: str, context: dict[str, object]) -> str:
    """What GitHub puts in one env value of "Results by part"."""
    value = _evaluate(expr, context)
    return str(value).lower() if isinstance(value, bool) else str(value)


def _context(
    outcomes: dict[str, str],
    *,
    hosted: bool = False,
    full: bool = False,
    windows: bool = True,
    plan: dict[str, str] | None = None,
) -> dict[str, object]:
    context: dict[str, object] = {
        "runner.os": "Linux",
        "runner.environment": "github-hosted" if hosted else "self-hosted",
        "inputs.full-suite": full,
        "inputs.compile-for-windows": windows,
    }
    context |= {f"steps.plan.outputs.{k}": v for k, v in (plan or {}).items()}
    context |= {f"steps.{k}.outcome": v for k, v in outcomes.items()}
    return context


def _report(tmp_path: Path, context: dict[str, object]) -> tuple[int, str]:
    step = native_steps()["Results by part"]
    parts = {k: _part_value(v, context) for k, v in step["env"].items()}
    summary = tmp_path / "summary.md"
    summary.unlink(missing_ok=True)
    result = RunningProcess.run(
        ["bash", "--noprofile", "--norc", "-eo", "pipefail", "-c", step["run"]],
        cwd=str(tmp_path),
        env={**os.environ, **parts, "GITHUB_STEP_SUMMARY": str(summary)},
        check=False,
        timeout=60,
    )
    return result.returncode, summary.read_text(encoding="utf-8")


@pytest.mark.skipif(sys.platform == "win32", reason="runs a CI step in bash")
def test_only_a_skipped_background_step_may_lack_a_result(tmp_path: Path) -> None:
    """A skipped background step has no outcome; that failed job 165110071592."""
    steps = workflow("template_unit_test.yml")["jobs"]["build"]["steps"]
    report = native_steps()["Results by part"]
    ids = {step["id"] for step in steps if "id" in step}
    assert set(re.findall(r"steps\.(\w+)\.", str(report["env"]))) <= ids
    passed = dict.fromkeys(ids, "success") | {"run_windows": "skipped"}
    linters = {"js_lint": "skip", "rust_lint_tests": "skip"}

    def run(outcomes: dict[str, str], plan: dict[str, str]) -> tuple[int, str]:
        return _report(tmp_path, _context(outcomes, plan=plan))

    skipped = passed | {"js_lint": "", "rust_lint_tests": ""}
    code, table = run(skipped, linters)
    assert code == 0, table
    assert "| JavaScript lint | skipped |" in table
    assert "| C++ linter's own tests | skipped |" in table
    # Without the reason to skip it, a missing result fails.
    assert run(skipped, {})[0] != 0
    background = [s["id"] for s in steps if "background" in s]
    for step in background:
        if step != "fetch_linker":
            for outcome in ("failure", "cancelled"):
                assert run(passed | {step: outcome}, linters)[0] != 0, step
    for step in ("run_smoke", "run_examples", "run_windows_beside"):
        assert run(passed | {step: ""}, linters)[0] != 0, step


# Runner and mode, and the id of the Windows step that mode uses.
WINDOWS_MODES = [
    pytest.param(False, False, "run_windows_beside", id="own-server"),
    pytest.param(True, False, "run_windows", id="small-runner"),
    pytest.param(False, True, "run_windows", id="full-suite"),
    pytest.param(True, True, "run_windows", id="small-runner-full-suite"),
]
NEEDED = [
    {"native_tests": "run", "windows_sources": "run"},
    {"native_tests": "skip", "windows_sources": "run"},
    {"native_tests": "run", "windows_sources": "skip"},
    {},  # The plan step died: everything runs.
]
NOT_NEEDED = {"native_tests": "skip", "windows_sources": "skip"}


def _windows_steps(context: dict[str, object], ok: bool = True) -> list[str]:
    steps = native_steps()
    return [
        steps[name]["id"]
        for name in (WINDOWS_BESIDE, WINDOWS_AFTER)
        if _evaluate(steps[name]["if"], context, ok)
    ]


def test_windows_compiles_beside_the_build_only_on_our_own_servers() -> None:
    steps = native_steps()
    names = list(steps)
    beside, after = steps[WINDOWS_BESIDE], steps[WINDOWS_AFTER]
    assert beside["id"] == "run_windows_beside" and after["id"] == "run_windows"
    assert beside["background"] == "true" and "background" not in after
    assert beside["shell"] == "bash ci/background_check.sh {0}"
    assert names.index(WINDOWS_BESIDE) < names.index("Run Native Unit Smoke")
    assert names.index("Compile and run the example gate") < names.index(WINDOWS_AFTER)


@pytest.mark.parametrize(("hosted", "full", "used"), WINDOWS_MODES)
def test_exactly_one_windows_step_runs(hosted: bool, full: bool, used: str) -> None:
    passed = {"sync": "success"}
    for plan in NEEDED:
        context = _context(passed, hosted=hosted, full=full, plan=plan)
        assert _windows_steps(context) == [used], plan
        # An earlier failure does not take the Windows result away.
        assert _windows_steps(context, ok=False) == [used], plan
    for context in (
        _context(passed, hosted=hosted, full=full, plan=NOT_NEEDED),
        _context(passed, hosted=hosted, full=full, windows=False),
        _context({"sync": "failure"}, hosted=hosted, full=full),
    ):
        assert _windows_steps(context) == []


@pytest.mark.skipif(sys.platform == "win32", reason="runs a CI step in bash")
@pytest.mark.parametrize(("hosted", "full", "used"), WINDOWS_MODES)
@pytest.mark.parametrize("outcome", ["success", "failure", "cancelled", ""])
def test_only_a_passed_windows_compile_passes_and_is_recorded(
    tmp_path: Path, hosted: bool, full: bool, used: str, outcome: str
) -> None:
    ids = {step["id"] for step in native_steps().values() if "id" in step}
    outcomes = dict.fromkeys(ids, "success")
    # The step that did not run: no outcome in the background, else `skipped`.
    outcomes |= {"run_windows_beside": "", "run_windows": "skipped"}
    outcomes[used] = outcome
    context = _context(outcomes, hosted=hosted, full=full)
    code, table = _report(tmp_path, context)
    assert (code == 0) is (outcome == "success"), table
    if outcome != "success":
        row = next(line for line in table.splitlines() if "Windows build" in line)
        assert "success" not in row and "skipped" not in row, row
    native = native_steps()["Record the native pass"]["if"]
    sources = native_steps()["Record the Windows source check"]["if"]
    assert bool(_evaluate(native, context)) is (outcome == "success")
    assert bool(_evaluate(sources, context)) is (outcome == "success" and not full)
    # A failed check elsewhere fails the wait; what did pass is still recorded.
    assert bool(_evaluate(native, context, ok=False)) is (outcome == "success")


@pytest.mark.skipif(sys.platform == "win32", reason="runs a CI step in bash")
@pytest.mark.parametrize(("hosted", "full", "used"), WINDOWS_MODES)
def test_a_windows_compile_that_should_have_run_never_reads_skipped(
    tmp_path: Path, hosted: bool, full: bool, used: str
) -> None:
    """Neither step ran, and no `if` gives a reason: say so, do not pass it."""
    ids = {step["id"] for step in native_steps().values() if "id" in step}
    outcomes = dict.fromkeys(ids, "success")
    outcomes |= {"run_windows_beside": "", "run_windows": "skipped"}
    code, table = _report(tmp_path, _context(outcomes, hosted=hosted, full=full))
    row = next(line for line in table.splitlines() if "Windows build" in line)
    assert code != 0 and "skipped" not in row, used


@pytest.mark.skipif(sys.platform == "win32", reason="runs a CI step in bash")
def test_a_windows_compile_with_nothing_to_do_reads_skipped(tmp_path: Path) -> None:
    ids = {step["id"] for step in native_steps().values() if "id" in step}
    outcomes = dict.fromkeys(ids, "success")
    outcomes |= {"run_windows_beside": "", "run_windows": "skipped"}
    for context in (
        _context(outcomes, plan=NOT_NEEDED),
        _context(outcomes, windows=False),
        _context(outcomes, hosted=True, plan=NOT_NEEDED),
        _context(outcomes, full=True, windows=False),
    ):
        code, table = _report(tmp_path, context)
        assert code == 0 and "| Windows build | skipped |" in table, table


def test_a_native_pass_needs_all_three_parts() -> None:
    steps = native_steps()
    record = steps["Record the native pass"]
    assert record["run"].endswith("ci.ci_skip passed native_tests")
    for part in ("run_smoke", "run_examples", "run_windows", "run_windows_beside"):
        assert f"steps.{part}.outcome == 'success'" in record["if"]
    assert "always()" not in record["if"]
    passed = dict.fromkeys(
        ("run_smoke", "run_examples", "run_windows_beside"), "success"
    )
    for part in passed:
        for outcome in ("failure", "cancelled", "skipped", ""):
            context = _context(passed | {part: outcome})
            assert not _evaluate(record["if"], context), (part, outcome)


def test_reusable_unit_template_has_distinct_full_and_smoke_paths() -> None:
    source = (WORKFLOWS / "template_unit_test.yml").read_text()
    assert "full-suite" in source
    assert "bash ci-native py" in source
    assert "bash ci-native cpp" in source
    assert "uv run test.py --py --clean" in source
    assert "./test --clang --no-parallel --unit" in source


def test_esp32s3_full_sweep_has_bounded_timeout_headroom() -> None:
    template = workflow("build_template.yml")
    esp32s3 = workflow("build_esp32s3.yml")
    assert (
        template["on"]["workflow_call"]["inputs"]["timeout-minutes"]["default"] == "45"
    )
    assert (
        template["jobs"]["build"]["timeout-minutes"] == "${{ inputs.timeout-minutes }}"
    )
    assert esp32s3["jobs"]["build"]["with"]["timeout-minutes"] == "60"


def test_ci_platforms_unit_test_opens_every_host_suite() -> None:
    # Full native unit (+ Linux Python) suites and host example suites on all
    # OSes, exactly where ci-full opens them -- and nowhere else.
    host = {
        "unit_test_linux.yml": ("test", "full-suite"),
    }
    for name, (job, key) in host.items():
        assert "ci-platforms-unit-test" in workflow(name)["jobs"][job]["with"][key]
    for name in ("unit_test_macos.yml", "example_test_macos.yml"):
        jobs = workflow(name)["jobs"]
        assert all("ci-platforms-unit-test" in job["if"] for job in jobs.values()), name


SMOKE_STEPS = ("Python smoke tests", "Run Native Unit Smoke")


def run_smoke_step(
    tmp_path: Path, name: str, inventory: str, test_exit: int = 0, omit: str = "-"
) -> tuple[int, list[str]]:
    """Run a real smoke step with stub commands; return its exit code and tests.

    `inventory` is the body of the stub `ci-native`. The stub test commands log
    their arguments, then exit with `test_exit`. They report no pass for `omit`.
    """
    steps = workflow("template_unit_test.yml")["jobs"]["build"]["steps"]
    script = next(step["run"] for step in steps if step.get("name") == name)
    bin_dir = tmp_path / "bin"
    runner_temp = tmp_path / "runner temp"
    bin_dir.mkdir()
    runner_temp.mkdir()
    log = tmp_path / "ran.txt"
    # Like the real runner, name each test that passed.
    runner = (
        f'#!/usr/bin/env bash\necho "$@" >> "{log}"\n'
        f"[ {test_exit} = 0 ] || exit {test_exit}\n"
        f'for arg in "$@"; do [ "$arg" = "{omit}" ] || echo "passed: $arg"; done\n'
    )
    (tmp_path / "ci-native").write_text(inventory)
    for stub in (tmp_path / "test", bin_dir / "uv"):
        stub.write_text(runner)
        stub.chmod(0o755)
    env = {
        **os.environ,
        "PATH": f"{bin_dir}{os.pathsep}{os.environ['PATH']}",
        "RUNNER_TEMP": str(runner_temp),
        "FASTLED_BUILD_MODE": "debug",
    }
    # The flags GitHub uses for `shell: bash`.
    result = RunningProcess.run(
        ["bash", "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", script],
        cwd=tmp_path,
        env=env,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )
    return result.returncode, log.read_text().splitlines() if log.exists() else []


posix_only = pytest.mark.skipif(os.name == "nt", reason="stubs are POSIX scripts")


@posix_only
@pytest.mark.parametrize("name", SMOKE_STEPS)
def test_smoke_step_runs_every_listed_test(tmp_path: Path, name: str) -> None:
    code, ran = run_smoke_step(tmp_path, name, "printf 'one\\ntwo\\n'\n")
    assert code == 0
    assert "one" in " ".join(ran) and "two" in " ".join(ran)


@posix_only
@pytest.mark.parametrize("name", SMOKE_STEPS)
def test_smoke_step_fails_when_a_test_fails(tmp_path: Path, name: str) -> None:
    code, ran = run_smoke_step(tmp_path, name, "echo one\n", test_exit=3)
    assert code == 3
    assert len(ran) == 1


@posix_only
def test_native_smoke_fails_when_a_listed_test_reports_no_pass(tmp_path: Path) -> None:
    code, ran = run_smoke_step(
        tmp_path, "Run Native Unit Smoke", "printf 'one\\ntwo\\n'\n", omit="two"
    )
    assert code != 0
    assert len(ran) == 1  # One command for the whole list.
    assert "--exact-tests one two" in ran[0]


@posix_only
@pytest.mark.parametrize("name", SMOKE_STEPS)
@pytest.mark.parametrize("inventory", ["true\n", "exit 7\n", "echo one\nexit 7\n"])
def test_smoke_step_fails_on_an_empty_or_broken_inventory(
    tmp_path: Path, name: str, inventory: str
) -> None:
    code, ran = run_smoke_step(tmp_path, name, inventory)
    assert code != 0
    assert ran == []


def test_workflows_do_not_read_process_substitution() -> None:
    # `mapfile < <(cmd)` drops cmd's exit status, and is the likely
    # trigger of a Git Bash crash (FastLED #5778). Write to a file first.
    files = [p for p in (ROOT / ".github").rglob("*") if p.suffix in (".yml", ".yaml")]
    assert files
    offenders = [
        str(path.relative_to(ROOT))
        for path in files
        if re.search(r"<\s*<\(", path.read_text(encoding="utf-8"))
    ]
    assert offenders == []


@posix_only
@pytest.mark.parametrize(
    ("full", "smoke", "passed"),
    [
        ("skipped", "success", True),
        ("success", "skipped", True),
        ("skipped", "failure", False),
        ("skipped", "skipped", False),  # an earlier step, such as lint, failed
        ("skipped", "cancelled", False),
    ],
)
def test_summary_claims_a_pass_only_when_the_tests_ran(
    tmp_path: Path, full: str, smoke: str, passed: bool
) -> None:
    steps = workflow("template_unit_test.yml")["jobs"]["build"]["steps"]
    step = next(s for s in steps if s.get("name") == "Test summary and failure logs")
    assert step.get("env") == {
        "FULL_OUTCOME": "${{ steps.run_tests.outcome }}",
        "SMOKE_OUTCOME": "${{ steps.run_smoke.outcome }}",
    }
    result: CompletedProcess[str] = RunningProcess.run(
        ["bash", "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", step["run"]],
        cwd=tmp_path,
        env={**os.environ, "FULL_OUTCOME": full, "SMOKE_OUTCOME": smoke},
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )
    assert result.returncode == 0
    assert ("ALL UNIT TESTS PASSED" in result.stdout) is passed
