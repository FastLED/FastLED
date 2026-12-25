"""master takes over what the merge queue has tested, and nothing else."""

from pathlib import PurePosixPath

from ci import ci_skip
from ci.ci_skip import CHECKS, PROJECT_ROOT
from ci.lint_cpp.rust_binary_cache import _binary_candidate_paths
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


def test_the_cached_linter_is_where_the_build_puts_it() -> None:
    template = (WORKFLOWS / "template_unit_test.yml").read_text(encoding="utf-8")
    paths, _key = _cache_entry(template, "Restore the Rust C++ linter binary")
    # Without a target triple it is target/debug/fastled-lint, as in CI.
    for path in _binary_candidate_paths():
        name = PurePosixPath(path.relative_to(PROJECT_ROOT).as_posix())
        assert any(name.match(pattern) for pattern in paths), name
    # The larger cache is the fallback whenever the binary itself is missing.
    fallback = template.split("- name: Cache Rust C++ linter build\n")[1]
    condition = fallback.split("        if: ")[1].splitlines()[0]
    binaries = [path for path in paths if path.endswith("/fastled-lint")]
    assert condition == f"hashFiles({', '.join(map(repr, binaries))}) == ''"
