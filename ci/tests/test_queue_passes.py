"""master takes over what the merge queue has tested, and nothing else."""

from ci import ci_skip
from ci.ci_skip import CHECKS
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
    # Incomplete or old records must not take the key that the test saves under.
    steps = {step.get("id", step.get("name")): step for step in take["steps"][1:]}
    accept = steps["accept"]["run"]
    assert f'"$(cat {ci_skip.COMPLETE})" = "$(date -u +%F)"' in accept
    accepted = "steps.accept.outputs.accepted == 'true'"
    assert steps["Save the Rust C++ linter binary"]["if"] == accepted
    assert steps["save"]["if"] == accepted
    # Saving a cache can fail without failing its step.
    assert steps["confirm"]["if"] == "steps.save.outcome == 'success'"
    taken = "${{ steps.confirm.outputs.cache-hit == 'true' }}"
    assert take["outputs"] == {"taken": taken}
    # Without them, or after any error, the commit is tested as before.
    for step in take["steps"][1:]:
        assert "true" in step["continue-on-error"], step["name"]
    for name in ("reserve-runner", "test"):
        assert "take-queue-passes" in jobs[name]["needs"]
        condition = jobs[name]["if"]
        assert condition.startswith("!cancelled()")
        assert "needs.take-queue-passes.outputs.taken != 'true'" in condition

    # GitHub finds a cache only by the same paths and the same key.
    text = (WORKFLOWS / "unit_test_linux.yml").read_text(encoding="utf-8")
    template = (WORKFLOWS / "template_unit_test.yml").read_text(encoding="utf-8")
    for here, there in (
        ("Save the Rust C++ linter binary", "Restore the Rust C++ linter binary"),
        ("Save the passes", "Save passes recorded on master"),
        ("Confirm the passes", "Save passes recorded on master"),
    ):
        assert _cache_entry(text, here) == _cache_entry(template, there)
    kept = template.split("name: queue-passes\n")[1].split("include-hidden-files")[0]
    for path in _cache_entry(text, "Save the Rust C++ linter binary")[0]:
        assert path in kept
    assert f"{ci_skip.RECORDS}\n" in kept
    assert f"{ci_skip.COMPLETE}\n" in kept

    # The queue's job looks for every check, after the last one is recorded.
    before, after = template.split("ci.ci_skip complete\n")
    assert after.splitlines()[0].split() == list(CHECKS)
    assert "ci.ci_skip passed" not in after
    assert "name: queue-passes" not in before
