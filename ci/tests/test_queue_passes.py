"""master takes over what the merge queue has tested, and nothing else."""

import os
import shutil
from pathlib import Path

import pytest
from running_process import RunningProcess

from ci import ci_skip
from ci.ci_skip import CHECKS
from ci.lint_cpp.rust_binary_cache import RUST_BINARY_NAME, RUST_CRATE_DIR
from ci.tests.test_native_ci_modes import WORKFLOWS, workflow


def _cache_entry(text: str, name: str) -> tuple[list[str], str]:
    """Paths and key of the cache step called `name`."""
    step = text.split(f"- name: {name}\n")[1].split("\n      - name: ")[0]
    paths = step.split("path: ")[1].split("key: ")[0]
    lines = [line.strip() for line in paths.splitlines()]
    return [line for line in lines if line not in ("", "|")], (
        step.split("key: ")[1].splitlines()[0]
    )


def test_master_takes_only_the_passes_of_a_queue_run_of_the_same_commit() -> None:
    jobs = workflow("unit_test_linux.yml")["jobs"]
    take = jobs["take-queue-passes"]
    assert take["if"] == "github.event_name == 'push'"
    assert take["permissions"] == {"contents": "read", "actions": "read"}
    find = take["steps"][1]["run"]
    assert '.event == "merge_group" and .head_sha == $sha' in find
    assert ".head_repository.full_name == $repo" in find
    # The day is read last. Saving a cache can fail without failing its step.
    decide = take["steps"][-1]
    assert decide["if"] == "steps.confirm.outputs.cache-hit == 'true'"
    assert f'"$(cat {ci_skip.COMPLETE})" = "$(date -u +%F)"' in decide["run"]
    assert take["outputs"] == {"taken": "${{ steps.decide.outputs.taken == 'true' }}"}
    # Without them, or after any error, the commit is tested as before.
    for step in take["steps"][1:]:
        assert "true" in step["continue-on-error"], step["name"]
    for name in ("reserve-runner", "test"):
        assert "take-queue-passes" in jobs[name]["needs"]
        condition = jobs[name]["if"]
        assert condition.startswith("!cancelled()")
        assert "needs.take-queue-passes.outputs.taken != 'true'" in condition

    # GitHub finds a cache only by the same paths and the start of its key.
    text = (WORKFLOWS / "unit_test_linux.yml").read_text(encoding="utf-8")
    template = (WORKFLOWS / "template_unit_test.yml").read_text(encoding="utf-8")
    linter = _cache_entry(text, "Save the Rust C++ linter binary")
    assert linter == _cache_entry(template, "Restore the Rust C++ linter binary")
    saved = _cache_entry(text, "Save the passes")
    assert saved == _cache_entry(text, "Confirm the passes")
    paths, own = _cache_entry(template, "Save passes recorded on master")
    assert saved[0] == paths
    start = "ci-passes-v1-${{ runner.os }}-"
    assert f"restore-keys: {start}\n" in template
    assert saved[1].startswith(start) and own.startswith(start)
    # A second save under the same key fails, and the test's own passes count.
    assert saved[1] != own
    kept = template.split("name: queue-passes\n")[1].split("include-hidden-files")[0]
    for path in linter[0]:
        assert path in kept
    assert f"{ci_skip.RECORDS}\n" in kept
    assert f"{ci_skip.COMPLETE}\n" in kept

    # The queue's job looks for every check, after the last one is recorded.
    before, after = template.split("ci.ci_skip complete\n")
    assert after.splitlines()[0].split() == list(CHECKS)
    assert "ci.ci_skip passed" not in after
    assert "name: queue-passes" not in before


def test_the_linter_cache_covers_both_places_cargo_can_put_it() -> None:
    """A wrong path here cached 228 bytes and no linter, without an error."""
    template = (WORKFLOWS / "template_unit_test.yml").read_text(encoding="utf-8")
    paths, _ = _cache_entry(template, "Restore the Rust C++ linter binary")
    target = f"{RUST_CRATE_DIR.relative_to(WORKFLOWS.parents[1]).as_posix()}/target"
    assert f"{target}/debug/{RUST_BINARY_NAME}" in paths
    assert f"{target}/*/debug/{RUST_BINARY_NAME}" in paths


def test_a_restored_linter_is_made_executable(tmp_path: Path) -> None:
    """Every merge was tested again on master because this step failed."""
    steps = workflow("unit_test_linux.yml")["jobs"]["take-queue-passes"]["steps"]
    script = next(s["run"] for s in steps if s.get("id") == "linter")
    bash = shutil.which("bash")
    if bash is None:
        pytest.skip("needs bash")
    for name, code in (("none", 1), ("debug", 0), ("x86_64-linux/debug", 0)):
        root = tmp_path / name.replace("/", "-")
        target = root / "ci" / "lint_cpp_rs" / "target"
        target.mkdir(parents=True)
        binary = target / name / RUST_BINARY_NAME
        if code == 0:
            binary.parent.mkdir(parents=True)
            binary.write_bytes(b"x")
            binary.chmod(0o644)
        done = RunningProcess.run(
            [bash, "-ec", script], cwd=str(root), check=False, timeout=60
        )
        assert (done.returncode != 0) == (code != 0), name
        assert code != 0 or os.access(binary, os.X_OK)


def test_the_queue_run_is_looked_up_again_when_the_listing_lacks_it(
    tmp_path: Path,
) -> None:
    """The listing once lacked a finished queue run right after the merge."""
    steps = workflow("unit_test_linux.yml")["jobs"]["take-queue-passes"]["steps"]
    script = next(s["run"] for s in steps if s.get("id") == "find")
    bash = shutil.which("bash")
    if bash is None or shutil.which("jq") is None:
        pytest.skip("needs bash and jq")
    found = (
        '{"workflow_runs":[{"id":7,"path":".github/workflows/ci-labels.yml",'
        '"event":"merge_group","head_sha":"abc",'
        '"head_repository":{"full_name":"o/r"}}]}'
    )
    # gh answers with the run from call number `at` on. Before that, its answer
    # has no run, or it fails.
    cases = (
        (1, "return 0", "7", 1),
        (3, "return 0", "7", 3),
        (3, "return 1", "7", 3),
        (9, "echo '{\"workflow_runs\":[]}'", "", 4),
        (9, "return 1", "", 4),
    )
    for case, (at, early, run, calls) in enumerate(cases):
        root = tmp_path / str(case)
        root.mkdir()
        fakes = f"""
export GITHUB_REPOSITORY=o/r GITHUB_SHA=abc
export GITHUB_OUTPUT=output GITHUB_STEP_SUMMARY=summary
gh() {{
  echo call >> calls
  if [ "$(wc -l < calls)" -ge {at} ]; then echo '{found}'; else {early}; fi
}}
sleep() {{ echo "$1" >> waits; }}
"""
        done = RunningProcess.run(
            [bash, "-ec", fakes + script], cwd=str(root), check=False, timeout=60
        )
        assert done.returncode == 0, (at, early)
        assert (root / "output").read_text() == f"run={run}\n", (at, early)
        assert len((root / "calls").read_text().splitlines()) == calls
        waits = root / "waits"
        slept = waits.read_text().splitlines() if waits.exists() else []
        assert slept == ["10"] * (calls - 1)
