"""Has the pull request's own run already tested what the merge queue would test?

    uv run --no-project python -m ci.queue_same_tree --repo OWNER/REPO \
        --ref QUEUE_REF --base SHA --head SHA

Writes `tested=true` to $GITHUB_OUTPUT if the unit tests can be skipped. They can
if all of this is true:

- Every changed file is C++ source or documentation in a directory listed below.
  A change to `ci/`, `.github/`, a script or a build file is always tested.
- The newest unit test run of the pull request's head commit passed, and so did
  its test job. A failed, unfinished or cancelled run counts as no pass.
- The test steps really ran. A run skips a step when a cached record says that
  it passed, and an earlier push to the pull request could have written one.
- GitHub holds no cache that a run of this pull request saved. Such a run prefers
  its own caches to master's, and one could hold a stand-in for a tool.
- That job ran today (UTC). Tools without a fixed version can change, so a pass
  expires daily, as in ci/ci_skip.py.
- The commit that the run tested has the same git tree as the queue's commit.

Every fact comes from GitHub's own records, read through its API. A run cannot
change which commit GitHub says it tested. Nothing that a pull request can write
counts: no cache, artifact, log, label or comment.

When in doubt the tests run. Any error, and any answer of an unexpected shape,
ends in `tested=false`. A full-suite run never counts: it skips the smoke steps
that are required here. After a merge that skipped, master tests the commit
itself if unit_test_linux.yml starts for it (it does not for docs alone),
because such a queue run has no passes for it to take over.
"""

from __future__ import annotations

import argparse
import os
import sys
from collections.abc import Callable
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path, PurePosixPath
from typing import cast

from running_process import PIPE, RunningProcess

from ci.coderabbit_gate import pr_from_ref
from ci.util.global_interrupt_handler import handle_keyboard_interrupt
from ci.util.json_types import (
    JsonObject,
    JsonValue,
    as_object,
    get_object,
    get_str,
    load_json,
)


WORKFLOW = ".github/workflows/unit_test_linux.yml"
TEMPLATE = ".github/workflows/template_unit_test.yml"
JOB = "test / build"

# A file outside these directories or with another suffix may decide how the
# tests are built or run.
SOURCE_DIRS = frozenset({"src", "tests", "examples", "docs"})
SOURCE_SUFFIXES = frozenset(
    {".h", ".hpp", ".c", ".cc", ".cpp", ".ino", ".inc", ".s", ".md"}
)
# Inputs of the two checks that a run may have skipped (ci/ci_skip.py): the
# JavaScript lint and the linter's own tests. Everything else in those lists is
# no source file by the rules above.
SKIPPABLE_INPUTS = (
    "src/platforms/wasm/compiler/",
    "src/fl/fs/sd/fs_sdcard_arduino.cpp.hpp",
    "src/fl/stl/cstring.h",
    "src/fl/stl/malloc.cpp.hpp",
    "src/platforms/esp/32/interrupts/riscv.cpp.hpp",
    "tests/unit/fl/stl/adl_barrier.cpp",
)
# The steps that test C++ sources. Each must have run and passed.
REQUIRED_STEPS = (
    "Python lint and lockdown checks",
    "C++ lint (Rust path)",
    "Agent doc budget ratchets",
    "Python smoke tests",
    "CI prerequisite and compile-deadline regressions",
    "Run Native Unit Smoke",
    "Compile and run the example gate",
    "Compile the tests for Windows",
)
# GitHub lists at most this many files and does not say that it left some out.
MAX_FILES = 300

Api = Callable[[str], JsonValue]


class MustTest(Exception):
    """The queue has to run the tests. The message says why."""


@dataclass(frozen=True, slots=True)
class Queue:
    """The merge group that is being tested."""

    repo: str
    pr: int
    base: str
    head: str


def _objects(value: JsonValue, what: str) -> list[JsonObject]:
    if not isinstance(value, list):
        raise MustTest(f"GitHub sent no list of {what}")
    return [as_object(item) for item in value]


def is_source(path: str) -> bool:
    parts = PurePosixPath(path)
    return (
        len(parts.parts) > 1
        and parts.parts[0] in SOURCE_DIRS
        and parts.suffix.lower() in SOURCE_SUFFIXES
        and not path.startswith(SKIPPABLE_INPUTS)
    )


def check_files(api: Api, queue: Queue) -> None:
    compared = as_object(api(f"repos/{queue.repo}/compare/{queue.base}...{queue.head}"))
    # Otherwise the list is not the difference between these two commits.
    if get_str(get_object(compared, "merge_base_commit"), "sha") != queue.base:
        raise MustTest("the queue's commit is not based on its base commit")
    files = _objects(compared.get("files"), "changed files")
    if not files or len(files) >= MAX_FILES:
        raise MustTest(f"{len(files)} changed files cannot be checked")
    for file in files:
        # A renamed file has two names, and both count.
        names = [get_str(file, "filename"), get_str(file, "previous_filename")]
        if not names[0]:
            raise MustTest("a changed file has no name")
        for name in names:
            if name and not is_source(name):
                raise MustTest(f"{name} may change how the tests are built or run")


def tested_commit(api: Api, queue: Queue, today: str) -> str:
    """The commit that the pull request's newest run tested."""
    repo = queue.repo
    pull = as_object(api(f"repos/{repo}/pulls/{queue.pr}"))
    head = get_str(get_object(pull, "head"), "sha")
    if not head:
        raise MustTest(f"PR #{queue.pr} has no head commit")
    saved = as_object(
        api(f"repos/{repo}/actions/caches?ref=refs/pull/{queue.pr}/merge&per_page=1")
    ).get("total_count")
    if saved != 0 or isinstance(saved, bool):
        raise MustTest(f"PR #{queue.pr} has caches of its own ({saved})")
    runs = _objects(
        as_object(
            api(
                f"repos/{repo}/actions/workflows/{PurePosixPath(WORKFLOW).name}/runs"
                f"?event=pull_request&head_sha={head}&per_page=100"
            )
        ).get("workflow_runs"),
        "runs",
    )
    if not runs:
        raise MustTest(f"PR #{queue.pr} has no unit test run for {head[:9]}")
    # An older pass does not make up for a newer failure.
    run = max(runs, key=lambda r: get_str(r, "created_at"))
    run_id = run.get("id")
    expected = {
        "path": WORKFLOW,
        "event": "pull_request",
        "head_sha": head,
        "status": "completed",
        "conclusion": "success",
    }
    for key, value in expected.items():
        if get_str(run, key) != value:
            raise MustTest(f"run {run_id}: {key} is {get_str(run, key)!r}")
    if get_str(get_object(run, "head_repository"), "full_name") != repo:
        raise MustTest(f"run {run_id} tested another repository")

    jobs = _objects(
        as_object(
            api(f"repos/{repo}/actions/runs/{run_id}/jobs?filter=latest&per_page=100")
        ).get("jobs"),
        "jobs",
    )
    job = [j for j in jobs if get_str(j, "name") == JOB]
    if len(job) != 1 or get_str(job[0], "conclusion") != "success":
        raise MustTest(f"run {run_id} has no successful {JOB!r} job")
    steps = {
        get_str(s, "name"): get_str(s, "conclusion")
        for s in _objects(job[0].get("steps"), "steps")
    }
    for name in REQUIRED_STEPS:
        if steps.get(name) != "success":
            raise MustTest(f"run {run_id}: {name!r} is {steps.get(name, 'missing')}")
    started = get_str(job[0], "started_at")
    if started[:10] != today:
        raise MustTest(f"run {run_id} tested on {started[:10] or 'an unknown day'}")

    # GitHub records which commit the reusable workflow came from. For a pull
    # request that is the merge commit which the job checked out.
    used = [
        w
        for w in _objects(run.get("referenced_workflows"), "referenced workflows")
        if get_str(w, "path").startswith(f"{repo}/{TEMPLATE}@")
    ]
    if len(used) != 1 or get_str(used[0], "ref") != f"refs/pull/{queue.pr}/merge":
        raise MustTest(f"run {run_id} does not say which commit it tested")
    return get_str(used[0], "sha")


def tree_of(api: Api, repo: str, commit: str) -> str:
    tree = ""
    if commit:
        found = as_object(api(f"repos/{repo}/git/commits/{commit}"))
        tree = get_str(get_object(found, "tree"), "sha")
    if len(tree) != 40:
        raise MustTest(f"no git tree for commit {commit or '(none)'}")
    return tree


def check(api: Api, queue: Queue, today: str) -> str:
    """Return why the tests can be skipped, or raise MustTest."""
    check_files(api, queue)
    tested = tested_commit(api, queue, today)
    wanted, got = tree_of(api, queue.repo, queue.head), tree_of(api, queue.repo, tested)
    if wanted != got:
        raise MustTest(f"PR #{queue.pr} tested tree {got[:9]}, not {wanted[:9]}")
    return f"PR #{queue.pr} passed today on the same tree, {wanted} (commit {tested})"


def _gh_api(path: str) -> JsonValue:
    result = RunningProcess.run(
        ["gh", "api", path],
        check=False,
        stdout=PIPE,
        stderr=PIPE,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )
    if result.returncode != 0:
        raise MustTest(
            f"gh api {path} failed: {cast(str, result.stderr).strip()[:200]}"
        )
    return load_json(cast(str, result.stdout))


@dataclass(slots=True)
class Args(argparse.Namespace):
    repo: str = ""
    ref: str = ""
    base: str = ""
    head: str = ""


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("repo", "ref", "base", "head"):
        parser.add_argument(f"--{name}", required=True)
    args = parser.parse_args(argv, namespace=Args())
    try:
        pr = pr_from_ref(args.ref)
        if pr is None or not args.base or not args.head:
            raise MustTest(f"{args.ref!r} is not a merge queue branch")
        today = datetime.now(timezone.utc).strftime("%Y-%m-%d")
        reason = check(_gh_api, Queue(args.repo, pr, args.base, args.head), today)
        tested = True
    except KeyboardInterrupt as ki:
        handle_keyboard_interrupt(ki)
        raise
    except Exception as error:  # noqa: BLE001 - any doubt means: run the tests
        reason, tested = f"{error}", False
    line = f"Unit tests {'skipped' if tested else 'needed'}: {reason}"
    print(line)
    for variable, text in (
        ("GITHUB_STEP_SUMMARY", line),
        ("GITHUB_OUTPUT", f"tested={'true' if tested else 'false'}"),
    ):
        path = os.environ.get(variable)
        if path:
            with Path(path).open("a", encoding="utf-8") as out:
                out.write(text + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
