"""Tests for the attest-platform-fix skill's attestation checker."""

import importlib.util
import json
from collections import Counter
from collections.abc import Callable
from pathlib import Path
from typing import cast

import pytest


SCRIPT = (
    Path(__file__).resolve().parents[2]
    / ".agents/skills/attest-platform-fix/scripts/check_attestation.py"
)
SPEC = importlib.util.spec_from_file_location("check_attestation", SCRIPT)
assert SPEC is not None and SPEC.loader is not None
checker = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(checker)
Files = list[dict[str, str]]
check = cast(
    Callable[[dict[str, object], Files, int, list[str], set[str]], list[str]],
    checker.problems,
)
failures = cast(Callable[[str], list[str]], checker.failures)
failed_attempts = cast(Callable[[str], Counter[str]], checker.failed_attempts)
is_maintainer = cast(Callable[[str], bool], checker.is_maintainer)
without_infra = cast(
    Callable[[list[str], list[str], Counter[str]], list[str]], checker.without_infra
)
unexcused_failures = cast(
    Callable[[str, list[str]], list[str]], checker.unexcused_failures
)
FIELDS = cast(tuple[str, ...], checker.FIELDS)

HEAD = "a" * 40


def attestation(commit: str = HEAD, tree: str = "clean") -> str:
    values = {name: "text" for name in FIELDS}
    values |= {"Commit": commit, "Tree": tree}
    lines = [f"{name}: {value}" for name, value in values.items()]
    return "\n".join(["## Hardware attestation", *lines])


def comments(
    *bodies: str,
    author: str = "maintainer",
    editor: str | None = None,
    association: str = "MEMBER",
) -> dict[str, object]:
    nodes = [
        {
            "author": {"login": author},
            "authorAssociation": association,
            "editor": {"login": editor} if editor else None,
            "body": body,
        }
        for body in bodies
    ]
    return {"comments": {"nodes": nodes}}


DRIVER: Files = [{"filename": "src/platforms/esp/32/driver.h"}]


def problems(
    changes: dict[str, object] | None = None,
    files: Files = DRIVER,
    behind_by: int = 0,
    failed: tuple[str, ...] = (),
) -> list[str]:
    pr: dict[str, object] = {
        "state": "OPEN",
        "isDraft": False,
        "isCrossRepository": False,
        "baseRefName": "master",
        "headRefOid": HEAD,
        "mergeable": "MERGEABLE",
        "reviewDecision": "APPROVED",
        "changedFiles": len(files),
        "reviewThreads": {"pageInfo": {"hasNextPage": False}, "nodes": []},
        **comments(attestation()),
        **(changes or {}),
    }
    return check(pr, files, behind_by, list(failed), {"maintainer"})


def test_a_complete_attestation_passes() -> None:
    assert problems() == []


@pytest.mark.parametrize(
    "changes",
    [
        {"isDraft": True},
        {"state": "MERGED"},
        {"isCrossRepository": True},
        {"baseRefName": "other"},
        {"headRefOid": "b" * 40},
        {"mergeable": "CONFLICTING"},
        {"reviewDecision": "CHANGES_REQUESTED"},
        {
            "reviewThreads": {
                "pageInfo": {"hasNextPage": False},
                "nodes": [{"isResolved": False}],
            }
        },
        {"changedFiles": 101},
        comments(),
        comments(attestation(), author="member"),
        comments(attestation(), editor="member"),
        comments(attestation(), association="NONE"),
        comments(attestation(tree="dirty")),
        comments(f"## Hardware attestation\nCommit: {HEAD}\nTree: clean"),
        comments(attestation(), attestation(commit="b" * 40)),
    ],
)
def test_each_broken_rule_blocks_the_merge(changes: dict[str, object]) -> None:
    assert problems(changes) != []


def test_an_edited_attestation_does_not_revive_the_older_one() -> None:
    older, newer = comments(attestation()), comments(attestation(), editor="member")
    nodes = [
        cast(dict[str, list[object]], c["comments"])["nodes"][0] for c in (older, newer)
    ]
    assert problems({"comments": {"nodes": nodes}}) != []


@pytest.mark.parametrize(
    "body",
    [
        attestation().replace("attestation", "attestation (withdrawn)", 1),
        attestation() + "\nDeploy: failed on the second board",
    ],
)
def test_a_withdrawn_or_contradictory_attestation_does_not_count(body: str) -> None:
    assert problems(comments(body)) != []


@pytest.mark.parametrize(
    "title",
    [
        "## Hardware attestation (withdrawn)",
        "## Withdrawn hardware attestation",
        "### Hardware Attestation",
    ],
)
def test_a_retitled_attestation_does_not_revive_the_older_one(title: str) -> None:
    newer = attestation().replace("## Hardware attestation", title, 1)
    assert problems(comments(attestation(), newer)) != []


def test_a_removed_heading_does_not_revive_the_older_attestation() -> None:
    older = comments(attestation())
    newer = comments("Do not merge this yet.", editor="member")
    nodes = [
        cast(dict[str, list[object]], c["comments"])["nodes"][0] for c in (older, newer)
    ]
    assert problems({"comments": {"nodes": nodes}}) != []


def test_an_author_may_correct_an_attestation() -> None:
    assert problems(comments(attestation(), editor="maintainer")) == []


def test_a_failed_check_blocks_the_merge() -> None:
    assert problems(failed=("unit tests",)) != []


@pytest.mark.parametrize(
    "path",
    [
        "examples/AutoResearch/AutoResearch.ino",
        "tests/fl/driver.cpp",
    ],
)
def test_tests_may_change_with_the_fix(path: str) -> None:
    assert problems(files=[*DRIVER, {"filename": path}]) == []


@pytest.mark.parametrize(
    "changed",
    [
        {"filename": "examples/Blink/Blink.ino"},
        {"filename": ".github/workflows/x.yml"},
        {"filename": "library.properties"},
        {"filename": "tests/meson.build"},
        {"filename": "ci/native_ci.py"},
        {"filename": "src/CMakeLists.txt"},
        {"filename": "src/third_party/cq_kernel/Makefile"},
        {"filename": "src/fl/build/fl.math+.cpp"},
        {"filename": "src/platforms/wasm/compiler/build_flags.toml"},
        {"filename": "tests/fbuild_qemu_smoke/platformio.ini"},
        {"filename": "src/a.h", "previous_filename": "tests/old/platformio.ini"},
        {"filename": "src/a.h", "previous_filename": "src/fl/build/old+.cpp"},
        {"filename": "src/a.h", "previous_filename": "src/component.mk"},
        {"filename": "src/platforms/esp/32/_build.cpp.hpp"},
        {"filename": "src/platforms/wasm/compiler/package.json"},
        {"filename": "src/a.h", "previous_filename": "src/extra.cmake"},
        {"filename": "test"},
        {"filename": "ci/autoresearch/phases.py"},
        {"filename": "ci/tests/test_phases.py"},
        {"filename": "src/moved.h", "previous_filename": "ci/moved.h"},
        {"filename": "src/platforms/wasm/compiler/build.py"},
        {"filename": "tests/discover_tests.py"},
    ],
)
def test_other_files_use_the_merge_queue(changed: dict[str, str]) -> None:
    assert problems(files=[*DRIVER, changed]) != []


def test_a_branch_without_the_newest_master_is_refused() -> None:
    assert problems(behind_by=1) != []


def test_a_change_without_library_code_is_refused() -> None:
    assert problems(files=[{"filename": "tests/a.cpp"}]) != []


def test_a_missing_check_run_stops_the_check(monkeypatch: pytest.MonkeyPatch) -> None:
    runs = [{"name": "build", "conclusion": "success"}]

    def answer(path: str, *_args: str) -> str:
        if "/status" in path:
            return json.dumps([{"state": "pending", "total_count": 0, "statuses": []}])
        return json.dumps([{"total_count": 2, "check_runs": runs}])

    monkeypatch.setattr(checker, "gh", answer)
    with pytest.raises(SystemExit):
        failures(HEAD)


def status_pages(monkeypatch: pytest.MonkeyPatch, state: str, total: int) -> None:
    """Answer the checker's two requests: no check runs, then two status pages."""
    pages = [
        {
            "state": state,
            "total_count": total,
            "statuses": [{"context": name, "state": result}],
        }
        for name, result in (("lint", "success"), ("deploy", "pending"))
    ]
    answers = iter(
        [json.dumps([{"total_count": 0, "check_runs": []}]), json.dumps(pages)]
    )

    def answer(*_args: str) -> str:
        return next(answers)

    monkeypatch.setattr(checker, "gh", answer)


@pytest.mark.parametrize(
    ("state", "expected"), [("pending", []), ("failure", ["combined commit status"])]
)
def test_the_combined_status_counts(
    monkeypatch: pytest.MonkeyPatch, state: str, expected: list[str]
) -> None:
    status_pages(monkeypatch, state, total=2)
    assert failures(HEAD) == expected


def test_only_a_single_failure_can_be_excused() -> None:
    once, twice = Counter({"build": 1}), Counter({"build": 2})
    assert without_infra(["build", "lint"], ["build"], once) == ["lint"]
    assert without_infra(["build"], ["build"], twice) == ["build"]
    unknown: Counter[str] = Counter()
    assert without_infra(["build"], ["build"], unknown) == ["build"]


@pytest.mark.parametrize(
    ("results", "failed", "kept"),
    [
        (["success", "success"], [], []),
        (["failure", "success"], ["build"], []),
        (["failure", "failure"], ["build"], ["build"]),
        (["success", "failure"], ["build"], []),
    ],
)
def test_a_failure_that_a_later_run_replaced_still_counts(
    monkeypatch: pytest.MonkeyPatch,
    results: list[str],
    failed: list[str],
    kept: list[str],
) -> None:
    runs = [{"name": "build", "conclusion": result} for result in results]

    def answer(path: str, *_args: str) -> str:
        if "/statuses" in path:
            return json.dumps([[]])
        if "/status" in path:
            return json.dumps([{"state": "pending", "total_count": 0, "statuses": []}])
        chosen = runs if "filter=all" in path else runs[-1:]
        return json.dumps([{"total_count": len(chosen), "check_runs": chosen}])

    monkeypatch.setattr(checker, "gh", answer)
    newest, attempts = failures(HEAD), failed_attempts(HEAD)
    assert without_infra(newest, [], attempts) == failed
    assert without_infra(newest, ["build"], attempts) == kept


def test_a_retry_that_fails_during_the_check_is_not_excused(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    runs = [{"name": "build", "conclusion": "failure"}]

    def answer(path: str, *_args: str) -> str:
        if "/statuses" in path:
            return json.dumps([[]])
        if "/status" in path:
            return json.dumps([{"state": "pending", "total_count": 0, "statuses": []}])
        chosen = list(runs) if "filter=all" in path else runs[-1:]
        if len(runs) == 1:  # the retry ends after the checker's first request
            runs.append({"name": "build", "conclusion": "failure"})
        return json.dumps([{"total_count": len(chosen), "check_runs": chosen}])

    monkeypatch.setattr(checker, "gh", answer)
    assert unexcused_failures(HEAD, ["build"]) == ["build"]


@pytest.mark.parametrize(
    ("role", "trusted"),
    [("admin", True), ("maintain", True), ("write", False), ("read", False)],
)
def test_only_maintainer_roles_may_attest(
    monkeypatch: pytest.MonkeyPatch, role: str, trusted: bool
) -> None:
    def answer(*_args: str) -> str:
        return json.dumps({"role_name": role})

    monkeypatch.setattr(checker, "gh", answer)
    assert is_maintainer("someone") is trusted


def test_a_missing_status_stops_the_check(monkeypatch: pytest.MonkeyPatch) -> None:
    status_pages(monkeypatch, "pending", total=3)
    with pytest.raises(SystemExit):
        failures(HEAD)
