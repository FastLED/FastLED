"""Tests for the attest-platform-fix skill's attestation checker."""

import importlib.util
import json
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
    Callable[[dict[str, object], Files, list[str], list[str]], list[str]],
    checker.problems,
)
FIELDS = cast(tuple[str, ...], checker.FIELDS)

HEAD = "a" * 40


def attestation(commit: str = HEAD, tree: str = "clean") -> str:
    values = {name: "text" for name in FIELDS}
    values |= {"Commit": commit, "Tree": tree}
    lines = [f"{name}: {value}" for name, value in values.items()]
    return "\n".join(["## Hardware attestation", *lines])


def comments(*bodies: str, author: str = "MEMBER") -> dict[str, object]:
    nodes = [{"authorAssociation": author, "body": body} for body in bodies]
    return {"comments": {"nodes": nodes}}


DRIVER: Files = [{"filename": "src/platforms/esp/32/driver.h"}]


def problems(
    changes: dict[str, object] | None = None,
    files: Files = DRIVER,
    master: tuple[str, ...] = (),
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
    return check(pr, files, list(master), list(failed))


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
        comments(attestation(), author="NONE"),
        comments(attestation(tree="dirty")),
        comments(f"## Hardware attestation\nCommit: {HEAD}\nTree: clean"),
        comments(attestation(), attestation(commit="b" * 40)),
    ],
)
def test_each_broken_rule_blocks_the_merge(changes: dict[str, object]) -> None:
    assert problems(changes) != []


def test_a_failed_check_blocks_the_merge() -> None:
    assert problems(failed=("unit tests",)) != []


@pytest.mark.parametrize(
    "path",
    [
        "examples/AutoResearch/AutoResearch.ino",
        "ci/autoresearch/phases.py",
        "ci/tests/test_phases.py",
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
        {"filename": "src/moved.py", "previous_filename": "ci/moved.py"},
    ],
)
def test_other_files_use_the_merge_queue(changed: dict[str, str]) -> None:
    assert problems(files=[*DRIVER, changed]) != []


def test_a_change_without_library_code_is_refused() -> None:
    assert problems(files=[{"filename": "tests/a.cpp"}]) != []


def test_newer_master_changes_to_the_same_code_need_a_retest() -> None:
    assert problems(master=("src/platforms/esp/32/other.h",)) != []
    assert problems(master=("src/platforms/avr/other.h",)) == []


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
    answers = iter([json.dumps([{"check_runs": []}]), json.dumps(pages)])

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
    assert checker.failures(HEAD) == expected


def test_only_a_single_failure_can_be_excused() -> None:
    assert checker.without_infra(["build", "lint"], ["build"]) == ["lint"]
    assert checker.without_infra(["build", "build"], ["build"]) == ["build", "build"]


def test_a_missing_status_stops_the_check(monkeypatch: pytest.MonkeyPatch) -> None:
    status_pages(monkeypatch, "pending", total=3)
    with pytest.raises(SystemExit):
        checker.failures(HEAD)
