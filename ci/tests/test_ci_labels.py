"""Regression checks for the generated board CI selector."""

import copy
from pathlib import Path

import pytest
import yaml

from ci.ci_labels import ROOT, board_jobs, catalog, expand, rendered, select
from ci.ci_labels import test_jobs as registered_test_jobs


JOBS = board_jobs() | registered_test_jobs()
LABELS = catalog(JOBS)


def pr_event(labels: list[str], *, fork: bool = False) -> dict:
    return {
        "repository": {"full_name": "FastLED/FastLED"},
        "pull_request": {
            "head": {
                "sha": "a" * 40,
                "repo": {"full_name": "outside/fork" if fork else "FastLED/FastLED"},
            },
            "labels": [{"name": name} for name in labels],
        },
    }


def test_default_and_label_removal_do_not_run_boards() -> None:
    event = pr_event([])
    assert select("pull_request", event, LABELS).mode == "minimal"
    assert select("pull_request", event, LABELS).cells == []
    selected = select("pull_request", pr_event(["ci-platform:esp*"]), LABELS)
    assert selected.sha == "a" * 40
    assert selected.cells
    assert select("pull_request", event, LABELS).cells == []
    assert select("push", {"after": "b" * 40}, LABELS).cells == []


def test_merge_group_runs_the_minimal_set_at_the_queue_sha() -> None:
    event = {"merge_group": {"head_sha": "c" * 40}}
    selection = select("merge_group", event, LABELS)
    assert selection.cells == []
    assert selection.sha == "c" * 40


def test_full_covers_every_board_job_and_overrides_selectors() -> None:
    full = select("pull_request", pr_event(["ci-full", "ci-platform:teensy41"]), LABELS)
    assert full.mode == "full"
    assert set(full.cells) == {
        f"{workflow}/{job}" for workflow, entries in JOBS.items() for job in entries
    }
    assert select("workflow_dispatch", {"after": "a" * 40}, LABELS).cells == []


def test_prefix_exact_companion_and_union() -> None:
    esp = set(expand("ci-platform:esp*", LABELS))
    teen = set(expand("ci-platform:teensy41", LABELS))
    assert "build_esp32s3.yml/build" in esp
    assert "check_esp32_size.yml/build" in esp
    assert "build_teensy41.yml/build" in teen
    assert "check_teensy41_size.yml/build" in teen
    union = select(
        "pull_request", pr_event(["ci-platform:esp*", "ci-platform:teensy41"]), LABELS
    )
    assert set(union.cells) == esp | teen


def test_test_family_selector_is_separate_from_board_selector() -> None:
    qemu = set(expand("ci-test:qemu*", LABELS))
    assert "qemu_esp32c3_test.yml/esp32c3_qemu_test" in qemu
    assert "qemu_esp32s3_test.yml/esp32s3_qemu_lcd" in qemu
    assert qemu <= set(expand("ci-platform:esp*", LABELS))
    assert "bloat_regression_esp32s3.yml/bloat_regression" in expand(
        "ci-platform:esp32s3", LABELS
    )
    assert "avr8js_uno_test.yml/uno_avr8js_test" in expand("ci-platform:uno", LABELS)
    assert "build_wasm.yml/build" in expand("ci-platform:wasm", LABELS)
    selected = select(
        "pull_request", pr_event(["ci-test:qemu*", "ci-platform:teensy41"]), LABELS
    )
    assert set(selected.cells) == qemu | set(expand("ci-platform:teensy41", LABELS))


def test_invalid_labels_fail_and_forks_are_blocked() -> None:
    with pytest.raises(ValueError, match="unknown CI labels"):
        select("pull_request", pr_event(["ci-platform:imaginary*"]), LABELS)
    with pytest.raises(ValueError, match="unknown or empty"):
        expand("ci-platform:imaginary", LABELS)
    assert (
        select("pull_request", pr_event(["ci-full"], fork=True), LABELS).mode
        == "fork-blocked"
    )
    assert select("pull_request", pr_event(["ci-full"], fork=True), LABELS).cells == []


def test_generated_guards_do_not_drift() -> None:
    for workflow, entries in JOBS.items():
        path = ROOT / ".github" / "workflows" / workflow
        source = path.read_text(encoding="utf-8")
        assert rendered(path, entries, LABELS) == source, workflow
        data = yaml.load(source, Loader=yaml.BaseLoader)
        assert {"labeled", "unlabeled", "synchronize"} <= set(
            data["on"]["pull_request"]["types"]
        )


def test_checkouts_use_the_commit_the_workflow_comes_from() -> None:
    """GitHub reads a PR's workflows from its merge commit. Checking out the PR
    head instead pairs them with older scripts whenever the branch is behind."""
    pinned: list[str] = []
    for path in sorted((ROOT / ".github" / "workflows").glob("*.yml")):
        for line in path.read_text(encoding="utf-8").splitlines():
            if line.strip().startswith("ref:"):
                pinned.append(f"{path.name}: {line.strip()}")
    # A release tags the exact commit its manual run was given.
    assert set(pinned) == {"release.yml: ref: ${{ inputs.candidate_sha }}"}


def test_registry_change_requires_regenerating_guards(tmp_path: Path) -> None:
    original = ROOT / ".github" / "workflows" / "build_teensy41.yml"
    target = tmp_path / original.name
    target.write_text(
        original.read_text(encoding="utf-8").replace(
            "ci-platform:teensy*", "ci-platform:wrong*"
        ),
        encoding="utf-8",
    )
    assert rendered(
        target, copy.deepcopy(JOBS[original.name]), LABELS
    ) != target.read_text(encoding="utf-8")


def test_ci_platforms_wasm_selects_only_the_wasm_tests() -> None:
    wasm = set(expand("ci-platforms-wasm", LABELS))
    assert wasm == set(expand("ci-test:wasm", LABELS))
    assert wasm and all(cell.startswith("build_wasm") for cell in wasm)
    selected = select("pull_request", pr_event(["ci-platforms-wasm"]), LABELS)
    assert set(selected.cells) == wasm


def test_ci_platforms_unit_test_is_host_only() -> None:
    # A known host-mode label is accepted but selects no board/QEMU/bloat/WASM cell.
    selected = select("pull_request", pr_event(["ci-platforms-unit-test"]), LABELS)
    assert selected.mode == "minimal"
    assert selected.cells == []
    for path in (ROOT / ".github" / "workflows").glob("*.yml"):
        text = path.read_text(encoding="utf-8")
        if "Generated by bash ci-labels sync" in text:
            assert "ci-platforms-unit-test" not in text, path.name


def test_unknown_ci_platforms_label_fails() -> None:
    with pytest.raises(ValueError, match="unknown CI labels"):
        select("pull_request", pr_event(["ci-platforms-typo"]), LABELS)


@pytest.mark.parametrize("needs", ["reserve-runner", "[reserve-runner]"])
def test_reserved_board_runs_when_its_selector_is_skipped(
    tmp_path: Path, needs: str
) -> None:
    filename = "build_esp32c6.yml"
    source = (ROOT / ".github" / "workflows" / filename).read_text(encoding="utf-8")
    path = tmp_path / filename
    path.write_text(
        source.replace("needs: reserve-runner", f"needs: {needs}"), encoding="utf-8"
    )

    rendered_workflow = yaml.load(
        rendered(path, JOBS[filename], LABELS), Loader=yaml.BaseLoader
    )

    assert rendered_workflow["jobs"]["build"]["if"].startswith("!cancelled() &&")


def test_deliberate_failure() -> None:
    assert False, "deliberate failure for #6000"
