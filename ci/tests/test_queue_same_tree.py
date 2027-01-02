"""The merge queue may skip its tests only for a tree that passed them today."""

import copy
from collections.abc import Callable
from pathlib import Path
from typing import cast

import pytest

from ci import queue_same_tree as gate
from ci.ci_skip import CHECKS
from ci.queue_same_tree import MustTest, Queue, check, is_source
from ci.tests.test_native_ci_modes import native_steps, workflow
from ci.util.json_types import JsonObject, JsonValue


REPO = "FastLED/FastLED"
BASE, HEAD, PR_HEAD, MERGE = "b" * 40, "a" * 40, "c" * 40, "d" * 40
TREE, OTHER_TREE = "1" * 40, "2" * 40
TODAY = "2027-01-02"
QUEUE = Queue(REPO, 7, BASE, HEAD)

COMPARE = f"repos/{REPO}/compare/{BASE}...{HEAD}"
PULL = f"repos/{REPO}/pulls/7"
RUNS = (
    f"repos/{REPO}/actions/workflows/unit_test_linux.yml/runs"
    f"?event=pull_request&head_sha={PR_HEAD}&per_page=100"
)
CACHES = f"repos/{REPO}/actions/caches?ref=refs/pull/7/merge&per_page=1"
JOBS = f"repos/{REPO}/actions/runs/99/jobs?filter=latest&per_page=100"
QUEUE_COMMIT = f"repos/{REPO}/git/commits/{HEAD}"
TESTED_COMMIT = f"repos/{REPO}/git/commits/{MERGE}"

Answers = dict[str, JsonValue]


def passing() -> Answers:
    """GitHub's answers for a PR that passed today on the queue's tree."""
    return {
        COMPARE: {
            "merge_base_commit": {"sha": BASE},
            "files": [{"filename": "src/fl/math.h"}],
        },
        PULL: {"head": {"sha": PR_HEAD}},
        CACHES: {"total_count": 0},
        RUNS: {
            "workflow_runs": [
                {
                    "id": 99,
                    "path": gate.WORKFLOW,
                    "event": "pull_request",
                    "head_sha": PR_HEAD,
                    "status": "completed",
                    "conclusion": "success",
                    "created_at": f"{TODAY}T10:00:00Z",
                    "head_repository": {"full_name": REPO},
                    "referenced_workflows": [
                        {
                            "path": f"{REPO}/{gate.TEMPLATE}@{MERGE}",
                            "sha": MERGE,
                            "ref": "refs/pull/7/merge",
                        }
                    ],
                }
            ]
        },
        JOBS: {
            "jobs": [
                {
                    "name": gate.JOB,
                    "conclusion": "success",
                    "started_at": f"{TODAY}T10:01:00Z",
                    "steps": [
                        {"name": name, "conclusion": "success"}
                        for name in gate.REQUIRED_STEPS
                    ],
                }
            ]
        },
        QUEUE_COMMIT: {"tree": {"sha": TREE}},
        TESTED_COMMIT: {"tree": {"sha": TREE}},
    }


def run_check(answers: Answers, today: str = TODAY) -> str:
    return check(lambda path: copy.deepcopy(answers[path]), QUEUE, today)


def first(answers: Answers, path: str, key: str) -> JsonObject:
    items = cast(JsonObject, answers[path])[key]
    return cast(JsonObject, cast("list[JsonValue]", items)[0])


def set_run(key: str, value: JsonValue) -> Callable[[Answers], None]:
    return lambda answers: first(answers, RUNS, "workflow_runs").update({key: value})


def set_job(key: str, value: JsonValue) -> Callable[[Answers], None]:
    return lambda answers: first(answers, JOBS, "jobs").update({key: value})


def set_file(name: str, previous: str = "") -> Callable[[Answers], None]:
    change: JsonObject = {"filename": name}
    if previous:
        change["previous_filename"] = previous
    return lambda answers: first(answers, COMPARE, "files").update(change)


def set_answer(path: str, value: JsonValue) -> Callable[[Answers], None]:
    return lambda answers: answers.update({path: value})


def newer_failure(answers: Answers) -> None:
    runs = cast(JsonObject, answers[RUNS])
    old = first(answers, RUNS, "workflow_runs")
    newer = old | {"conclusion": "failure", "created_at": f"{TODAY}T11:00:00Z"}
    runs["workflow_runs"] = [old, newer]


def skipped_step(answers: Answers) -> None:
    job = first(answers, JOBS, "jobs")
    job["steps"] = [
        {
            "name": name,
            "conclusion": "skipped" if name == "Run Native Unit Smoke" else "success",
        }
        for name in gate.REQUIRED_STEPS
    ]


def test_a_pass_on_the_same_tree_counts() -> None:
    assert TREE in run_check(passing())


@pytest.mark.parametrize(
    "change",
    [
        # The tree differs: master has moved since the PR's run.
        set_answer(TESTED_COMMIT, {"tree": {"sha": OTHER_TREE}}),
        # A change that can decide how the tests are built or run.
        set_file("ci/native_ci.py"),
        set_file(".github/workflows/ci-labels.yml"),
        set_file("tests/meson.build"),
        set_file("src/fl/math.h", previous="ci/tests/math.h"),
        set_file("src/fl/stl/cstring.h"),
        set_file("src/platforms/wasm/compiler/index.md"),
        set_file("README.md"),
        set_file(""),
        # No clean pass of this very commit.
        set_run("conclusion", "failure"),
        set_run("status", "in_progress"),
        set_run("event", "workflow_dispatch"),
        set_run("path", ".github/workflows/other.yml"),
        set_run("head_sha", HEAD),
        set_run("head_repository", {"full_name": "someone/FastLED"}),
        newer_failure,
        skipped_step,
        set_job("conclusion", "failure"),
        set_job("name", "test / other"),
        set_job("steps", None),
        # From another day, or of an unknown one.
        set_job("started_at", "2027-01-01T23:59:59Z"),
        set_job("started_at", None),
        # GitHub does not say what the run tested.
        set_run("referenced_workflows", []),
        set_run("referenced_workflows", None),
        # Answers of an unexpected shape.
        set_answer(COMPARE, None),
        set_answer(
            COMPARE, {"merge_base_commit": {"sha": BASE}, "files": list[JsonValue]()}
        ),
        set_answer(
            COMPARE,
            {
                "merge_base_commit": {"sha": BASE},
                "files": [{"filename": "src/a.h"}] * gate.MAX_FILES,
            },
        ),
        set_answer(
            COMPARE,
            {"merge_base_commit": {"sha": HEAD}, "files": [{"filename": "src/a.h"}]},
        ),
        set_answer(PULL, {}),
        # An earlier push may have saved a stand-in for a tool.
        set_answer(CACHES, {"total_count": 1}),
        set_answer(CACHES, {"message": "Not Found"}),
        set_answer(CACHES, {"total_count": False}),
        set_answer(RUNS, {"workflow_runs": list[JsonValue]()}),
        set_answer(JOBS, {"message": "Not Found"}),
        set_answer(QUEUE_COMMIT, None),
    ],
)
def test_anything_else_runs_the_tests(change: Callable[[Answers], None]) -> None:
    answers = passing()
    change(answers)
    with pytest.raises(MustTest):
        run_check(answers)


def test_the_merge_ref_must_be_this_pull_requests() -> None:
    answers = passing()
    used = first(answers, RUNS, "workflow_runs")["referenced_workflows"]
    cast(JsonObject, cast("list[JsonValue]", used)[0])["ref"] = "refs/pull/8/merge"
    with pytest.raises(MustTest):
        run_check(answers)


@pytest.mark.parametrize(
    ("error", "expected"),
    [(None, "true"), (MustTest("no"), "false"), (ValueError("bug"), "false")],
)
def test_every_error_means_run(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    error: Exception | None,
    expected: str,
) -> None:
    def result(*_: object) -> str:
        if error:
            raise error
        return "same tree"

    monkeypatch.setattr(gate, "check", result)
    monkeypatch.setenv("GITHUB_OUTPUT", str(tmp_path / "output"))
    monkeypatch.setenv("GITHUB_STEP_SUMMARY", str(tmp_path / "summary"))
    ref = f"refs/heads/gh-readonly-queue/master/pr-7-{BASE}"
    argv = ["--repo", REPO, "--base", BASE, "--head", HEAD, "--ref"]
    assert gate.main([*argv, ref]) == 0
    assert gate.main([*argv, "refs/heads/master"]) == 0
    written = (tmp_path / "output").read_text(encoding="utf-8").splitlines()
    assert written == [f"tested={expected}", "tested=false"]


def test_lists_match_the_workflow_and_the_skip_rules() -> None:
    steps = native_steps()
    for name in gate.REQUIRED_STEPS:
        assert name in steps, name
    # A step that tests something is either required or has its inputs excluded.
    tested_elsewhere = {"JavaScript lint", "Rust C++ linter unit tests"}
    background = {
        name
        for name, step in steps.items()
        if "background" in step and name != "Fetch the linker"
    }
    assert background <= set(gate.REQUIRED_STEPS) | tested_elsewhere
    for check_name in ("js_lint", "rust_lint_tests"):
        for pattern in CHECKS[check_name].include:
            path = pattern.replace("/**", "/any.h").replace("*", "any")
            assert not is_source(path), pattern


def test_only_a_clear_yes_skips_the_queue_job() -> None:
    jobs = workflow("ci-labels.yml")["jobs"]
    look = jobs["queue-same-tree"]
    assert look["if"] == "github.event_name == 'merge_group'"
    assert look["permissions"] == {
        "actions": "read",
        "contents": "read",
        "pull-requests": "read",
    }
    for name in ("reserve-unit-linux", "queue-unit-linux"):
        assert "queue-same-tree" in jobs[name]["needs"]
        assert "!cancelled()" in jobs[name]["if"]
        wanted = "needs.queue-same-tree.outputs.tested != 'true'"
        assert wanted in jobs[name]["if"]
