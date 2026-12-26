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
    Callable[[dict[str, object], Files, list[str], list[str], set[str]], list[str]],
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
changed_on_master = cast(
    Callable[[dict[str, object]], list[str]], checker.changed_on_master
)
FIELDS = cast(tuple[str, ...], checker.FIELDS)

HEAD = "a" * 40
PYTHON_RUN = "lint passed; ci/tests: 10/10; ci/tests slow: 3/3"


def attestation(commit: str = HEAD, tree: str = "clean") -> str:
    values = {name: "text" for name in FIELDS}
    values |= {"Commit": commit, "Tree": tree, "Host checks": PYTHON_RUN}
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
    return check(pr, files, list(master), list(failed), {"maintainer"})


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


@pytest.mark.parametrize(
    "slow", ["", "; ci/tests slow: 2/3", "; ci/tests slow: 0/0", "; slow tests passed"]
)
def test_python_changes_need_a_run_of_the_slow_tests(slow: str) -> None:
    files = [*DRIVER, {"filename": "ci/autoresearch/args.py"}]
    body = attestation().replace("; ci/tests slow: 3/3", slow)
    assert problems(files=files) == []
    assert problems(comments(body), files=files) != []


def test_an_author_may_correct_an_attestation() -> None:
    assert problems(comments(attestation(), editor="maintainer")) == []


def test_python_changes_need_a_python_test_run() -> None:
    files: Files = [*DRIVER, {"filename": "ci/autoresearch/args.py"}]
    without = attestation().replace(PYTHON_RUN, "lint passed")
    assert problems(files=files) == []
    assert problems(comments(without), files=files) != []
    assert problems(comments(without)) == []


@pytest.mark.parametrize(
    "run",
    [
        "lint passed; ci/tests: 6 failed",
        "lint passed; ci/tests: 4/10",
        "lint passed; ci/tests: 0/0",
        "lint passed; ci/tests/test_check_attestation.py: 10/10",
        "ci/tests: 4/10; ci/tests: 10/10",
    ],
)
def test_partial_or_failed_python_runs_do_not_count(run: str) -> None:
    files: Files = [*DRIVER, {"filename": "ci/autoresearch/args.py"}]
    body = attestation().replace(PYTHON_RUN, run)
    assert problems(comments(body), files=files) != []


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
        {"filename": "ci/autoresearch/staging.py"},
        {"filename": "ci/autoresearch/spi_provider.py"},
        {"filename": "ci/autoresearch/embedded_fs.py"},
        {
            "filename": "ci/autoresearch/stage.py",
            "previous_filename": "ci/autoresearch/staging.py",
        },
        {"filename": "src/moved.py", "previous_filename": "ci/moved.py"},
        {"filename": "src/platforms/wasm/compiler/build.py"},
        {"filename": "tests/discover_tests.py"},
        {"filename": "ci/tests/conftest.py"},
    ],
)
def test_other_files_use_the_merge_queue(changed: dict[str, str]) -> None:
    assert problems(files=[*DRIVER, changed]) != []


def test_a_change_without_library_code_is_refused() -> None:
    assert problems(files=[{"filename": "tests/a.cpp"}]) != []


def test_newer_master_changes_to_the_same_code_need_a_retest() -> None:
    assert problems(master=("src/platforms/esp/32/other.h",)) != []
    assert problems(master=("src/fl/wdt/watchdog.h",)) != []
    assert problems(master=("src/platforms/shared/spi.h",)) != []
    assert problems(master=("src/platforms/spi.h",)) != []
    assert problems(master=("src/platforms/avr/other.h",)) == []
    assert problems(master=("docs/readme.md",)) == []


def test_a_shared_change_does_not_tell_which_platform_the_board_ran() -> None:
    shared = [{"filename": "src/fl/wdt/watchdog.h"}]
    for files in (shared, [*shared, *DRIVER]):
        assert problems(files=files) == []
        assert problems(files=files, master=("src/platforms/arm/lpc/a.h",)) != []


@pytest.mark.parametrize(
    "path",
    [
        "src/platforms/arduino/spi.h",
        "src/platforms/adafruit/clockless.h",
        "src/platforms/posix/thread.h",
    ],
)
def test_a_directory_that_several_platforms_include_counts_as_shared(path: str) -> None:
    assert problems(master=(path,)) != []


def test_teensy_files_belong_to_arm() -> None:
    teensy = [{"filename": "src/platforms/teensy/a.h"}]
    assert problems(files=teensy) == []
    assert problems(files=teensy, master=("src/platforms/arm/k20/a.h",)) != []


def test_a_python_run_is_outdated_when_master_changed_ci() -> None:
    python = [*DRIVER, {"filename": "ci/tests/test_a.py"}]
    assert problems(files=python) == []
    assert problems(files=python, master=("ci/lint/stages.py",)) != []
    assert problems(master=("ci/lint/stages.py",)) == []


@pytest.mark.parametrize(
    "path",
    [
        "ci/boards.py",
        "ci/compiler/project_ini.py",
        "ci/autoresearch/staging.py",
        "ci/autoresearch/phases.py",
        "ci/util/fbuild_runner.py",
        "ci/rpc_client.py",
        "autoresearch",
        "examples/AutoResearch/AutoResearch.ino",
        "platformio.ini",
        "pyproject.toml",
        "library.json",
    ],
)
def test_a_new_board_run_on_master_needs_a_retest(path: str) -> None:
    assert problems(master=(path,)) != []


def test_changed_tests_need_a_retest_with_the_tests_on_master() -> None:
    files = [*DRIVER, {"filename": "tests/a.cpp"}]
    assert problems(files=files, master=("tests/test.h",)) != []
    assert problems(master=("tests/test.h",)) == []


@pytest.mark.parametrize(
    "path",
    [
        ".agents/skills/attest-platform-fix/scripts/check_attestation.py",
        ".github/workflows/build.yml",
        "AGENTS.md",
    ],
)
def test_a_python_run_is_outdated_when_any_file_it_may_read_changed(path: str) -> None:
    files = [*DRIVER, {"filename": "ci/tests/test_check_attestation.py"}]
    assert problems(files=files) == []
    assert problems(files=files, master=(path,)) != []
    assert problems(master=(path,)) == []


def test_documentation_in_src_needs_no_retest() -> None:
    assert problems(master=("src/platforms/esp/README.md",)) == []


@pytest.mark.parametrize(
    ("ahead", "files"), [(3, []), (400, [{"filename": "docs/a.md"}] * 300)]
)
def test_an_incomplete_comparison_with_master_stops_the_check(
    ahead: int, files: Files
) -> None:
    with pytest.raises(SystemExit):
        changed_on_master({"ahead_by": ahead, "files": files})


def test_a_complete_comparison_with_master_lists_both_names() -> None:
    moved = {"filename": "src/new.h", "previous_filename": "src/old.h"}
    assert changed_on_master({"ahead_by": 0, "files": []}) == []
    assert changed_on_master({"ahead_by": 1, "files": [moved]}) == [
        "src/new.h",
        "src/old.h",
    ]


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
