"""Run one release attempt: pin a candidate, prove full CI on it, record it.

Run from the repository root through ``uv run python ci/release_gate.py``.
The selector catalog is the source of truth for board and long-test workflows.

  start --sha SHA        Pin master's head on a ``release-candidate/`` branch
                         and open the issue that records the attempt.
  dispatch-full          Run every required workflow that still needs to run.
  verify                 Require exact-SHA full CI evidence. Read-only.
  require-current        The candidate may still be released. Read-only.
  tag                    Create the version tag at the candidate, after every
                         check release.yml makes. Only needed when release.yml may not.
  record --note-file F   Add a comment to the record.
  finish --url URL       Record the published release and close the attempt.

Every command after ``start`` takes ``--attempt N --sha SHA``. The branch is
the freeze: master may keep merging, because the sweep, the evidence and the
tag all use the pinned commit. See docs/CI_MODES.md.
"""

from __future__ import annotations

import argparse
import base64
import itertools
import json
import os
import re
import sys
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass
from http.client import HTTPResponse
from pathlib import Path
from typing import cast

import yaml

from ci import check_released_sources, release
from ci.ci_labels import board_jobs, test_jobs
from ci.util.json_types import (
    JsonObject,
    JsonValue,
    as_object,
    get_object,
    get_str,
    get_str_list,
    load_json,
)


NATIVE_WORKFLOWS = (
    # Its job also compiles every test and example for Windows
    # (ci/cross_build.py --full), so its success is that evidence too.
    "unit_test_linux.yml",
    "unit_test_macos.yml",
    "example_test_linux.yml",
    "example_test_macos.yml",
)
SHA = re.compile(r"[0-9a-f]{40}\Z")
LABEL = "release-attempt"
DIRECTIVE = re.compile(r"<!-- release-directive -->\s*```json\n(.*?)\n```", re.DOTALL)
WORKFLOWS = Path(__file__).resolve().parent.parent / ".github" / "workflows"


def _job_names(filename: str, job_ids: set[str]) -> set[str]:
    """Resolve GitHub's job display names from top-level IDs and matrices."""
    data = yaml.load((WORKFLOWS / filename).read_text(), Loader=yaml.BaseLoader)
    names = set()
    for job_id in job_ids:
        job = data["jobs"][job_id]
        prefix = job.get("name", job_id)
        matrix = job.get("strategy", {}).get("matrix", {})
        if "include" in matrix:
            rows = matrix["include"]
        elif matrix:
            axes = [values for key, values in matrix.items() if key != "exclude"]
            rows = [dict(enumerate(values)) for values in itertools.product(*axes)]
        else:
            rows = [{}]
        children = {""}
        if "uses" in job:
            called = WORKFLOWS / Path(job["uses"]).name
            called_data = yaml.load(called.read_text(), Loader=yaml.BaseLoader)
            # Runner selection may be skipped or fail with a hosted fallback;
            # the validation jobs it routes still need successful evidence.
            called_ids = set(called_data["jobs"]) - {"pool"}
            children = {" / " + name for name in _job_names(called.name, called_ids)}
        for row in rows:
            suffix = (
                f" ({', '.join(str(value) for value in row.values())})" if row else ""
            )
            for child in children:
                names.add(f"{prefix}{suffix}{child}")
    return names


def required_workflows() -> dict[str, set[str]]:
    """Exact selected job cells, including both hosted macOS variants."""
    selected = {**board_jobs(), **test_jobs()}
    required = {
        filename: _job_names(filename, set(jobs)) for filename, jobs in selected.items()
    }
    for filename in NATIVE_WORKFLOWS:
        required[filename] = _job_names(filename, {"test"})
    required["ci-labels.yml"] = _job_names("ci-labels.yml", {"validate"})
    return dict(sorted(required.items()))


def api(method: str, path: str, payload: JsonObject | None = None) -> JsonValue:
    token = os.environ["GH_TOKEN"]
    repo = os.environ["GITHUB_REPOSITORY"]
    url = f"https://api.github.com/repos/{repo}/{path}"
    body = json.dumps(payload).encode() if payload is not None else None
    request = urllib.request.Request(
        url,
        data=body,
        method=method,
        headers={
            "Accept": "application/vnd.github+json",
            "Authorization": f"Bearer {token}",
            "X-GitHub-Api-Version": "2022-11-28",
            "Content-Type": "application/json",
        },
    )
    opened = cast(HTTPResponse, urllib.request.urlopen(request, timeout=30))
    with opened as response:
        data = response.read()
    return load_json(data.decode())


def objects(value: JsonValue) -> list[JsonObject]:
    """The objects in a JSON array; anything else reads as empty."""
    return [as_object(item) for item in value] if isinstance(value, list) else []


def master_sha() -> str:
    head = as_object(api("GET", "git/ref/heads/master"))
    return get_str(get_object(head, "object"), "sha")


def dispatched_runs(sha: str, workflow: str) -> list[JsonObject]:
    query = urllib.parse.urlencode(
        {"event": "workflow_dispatch", "head_sha": sha, "per_page": 100}
    )
    data = as_object(api("GET", f"actions/workflows/{workflow}/runs?{query}"))
    return objects(data.get("workflow_runs"))


def verify_run(sha: str, workflow: str, required_jobs: set[str]) -> int | None:
    for run in dispatched_runs(sha, workflow):
        run_id = run.get("id")
        if (
            get_str(run, "head_sha") != sha
            or get_str(run, "event") != "workflow_dispatch"
            or get_str(run, "conclusion") != "success"
            or not isinstance(run_id, int)
        ):
            continue
        data = as_object(api("GET", f"actions/runs/{run_id}/jobs?per_page=100"))
        successful = {
            get_str(job, "name")
            for job in objects(data.get("jobs"))
            if get_str(job, "conclusion") == "success"
        }
        if not required_jobs <= successful:
            continue
        return run_id
    return None


def verify(sha: str) -> dict[str, int]:
    if not SHA.fullmatch(sha):
        raise ValueError("candidate must be a full lowercase commit SHA")
    evidence = {}
    missing = []
    for workflow, count in required_workflows().items():
        run_id = verify_run(sha, workflow, count)
        if run_id is None:
            missing.append(workflow)
        else:
            evidence[workflow] = run_id
    if missing:
        raise ValueError("missing exact-SHA successful full CI: " + ", ".join(missing))
    return evidence


@dataclass(frozen=True)
class Attempt:
    """One release attempt, as stated by the directive in its issue."""

    issue: int
    version: str
    sha: str
    branch: str


def ref_sha(ref: str) -> str | None:
    """The commit a ``heads/...`` or ``tags/...`` ref names, or None."""
    try:
        found = as_object(api("GET", f"git/ref/{ref}"))
    except urllib.error.HTTPError as exc:
        if exc.code == 404:
            return None
        raise
    target = get_object(found, "object")
    if get_str(target, "type") == "tag":  # an annotated tag points at a tag object
        tag = as_object(api("GET", f"git/tags/{get_str(target, 'sha')}"))
        target = get_object(tag, "object")
    return get_str(target, "sha")


def version_at(sha: str) -> str:
    data = as_object(api("GET", f"contents/library.properties?ref={sha}"))
    text = base64.b64decode(get_str(data, "content")).decode()
    match = re.search(r"^version=(\S+)", text, re.MULTILINE)
    if match is None:
        raise ValueError(f"library.properties at {sha} has no version")
    return match.group(1)


def require_tag_free(version: str, sha: str) -> None:
    tagged = ref_sha(f"tags/{version}")
    if tagged not in (None, sha):
        raise ValueError(f"tag {version} already points at {tagged}, not the candidate")


def require_releasable(sha: str) -> None:
    """The checkout is the candidate, and its version and notes are final."""
    root = release.PROJECT_ROOT
    if release._git(["rev-parse", "HEAD"], root).strip() != sha:
        raise ValueError("run this from a checkout of the candidate commit")
    _ = release._git(["fetch", "--quiet", "--tags", "origin"], root)
    if release.cmd_check(root, releasing=True) != 0:
        raise ValueError("the candidate is not a valid release; see the FAIL lines")
    if check_released_sources.check(sha) != 0:
        raise ValueError("the candidate removes a released source; see above")


def comment(attempt: Attempt, body: str) -> None:
    api("POST", f"issues/{attempt.issue}/comments", {"body": body})


def _parse_attempt(issue: JsonObject) -> Attempt:
    number = issue.get("number")
    match = DIRECTIVE.search(get_str(issue, "body"))
    if match is None or not isinstance(number, int):
        raise ValueError(f"#{number} has no release directive")
    directive = as_object(load_json(match.group(1)))
    attempt = Attempt(
        number,
        get_str(directive, "version"),
        get_str(directive, "candidate_sha"),
        get_str(directive, "branch"),
    )
    _ = release.Version.parse(attempt.version)
    if not SHA.fullmatch(attempt.sha) or not attempt.branch:
        raise ValueError(f"#{number} has an incomplete release directive")
    if get_str_list(directive, "required_workflows") != list(required_workflows()):
        raise ValueError(f"#{number} lists different required workflows; start again")
    return attempt


def load_attempt(number: int, sha: str, *, allow_closed: bool = False) -> Attempt:
    """The attempt recorded in issue ``number``, for exactly ``sha``."""
    issue = as_object(api("GET", f"issues/{number}"))
    labels = [get_str(label, "name") for label in objects(issue.get("labels"))]
    if LABEL not in labels:
        raise ValueError(f"#{number} is not labeled {LABEL}")
    if not allow_closed and get_str(issue, "state") != "open":
        raise ValueError(f"#{number} is closed; start a new attempt")
    attempt = _parse_attempt(issue)
    if attempt.sha != sha:
        raise ValueError(f"#{number} records candidate {attempt.sha}, not {sha}")
    return attempt


def open_attempts(*, skip_unreadable: bool = False) -> list[Attempt]:
    issues = api("GET", f"issues?labels={LABEL}&state=open&per_page=100")
    attempts: list[Attempt] = []
    for issue in objects(issues):
        try:
            attempts.append(_parse_attempt(issue))
        except ValueError as exc:
            if not skip_unreadable:
                raise
            print(f"warning: ignored an open attempt: {exc}", file=sys.stderr)
    return attempts


def start(sha: str) -> Attempt:
    """Pin master's head as the candidate, or resume its open attempt."""
    if not SHA.fullmatch(sha):
        raise ValueError("candidate must be a full lowercase commit SHA")
    existing: list[Attempt] = []
    for attempt in open_attempts():
        if ref_sha(f"heads/{attempt.branch}") is None:
            # finish deletes the branch, so this record outlived its release.
            close(attempt, "not_planned")
        else:
            existing.append(attempt)
    if existing:
        return settle(existing, sha)
    if master_sha() != sha:
        raise ValueError("start requires the candidate SHA to be current master HEAD")
    version = version_at(sha)
    require_tag_free(version, sha)
    require_releasable(sha)

    branch = f"release-candidate/{version}-{sha[:12]}"
    pinned = ref_sha(f"heads/{branch}")
    if pinned is None:
        api("POST", "git/refs", {"ref": f"refs/heads/{branch}", "sha": sha})
    elif pinned != sha:
        raise ValueError(f"{branch} moved to {pinned}")
    workflows: list[JsonValue] = list(required_workflows())
    directive: JsonObject = {
        "version": version,
        "candidate_sha": sha,
        "branch": branch,
        "artifacts": [f"tag {version}", f"GitHub release {version}"],
        "required_workflows": workflows,
    }
    created = api(
        "POST",
        "issues",
        {
            "title": f"Release attempt: {version} at {sha[:12]}",
            "labels": [LABEL],
            "body": (
                f"Record of one attempt to release {version}. Runs, failures, "
                "retries and the final release are added below as comments. "
                "Close this issue to abandon the attempt.\n\n"
                "The release tools read the block below. Do not edit it.\n\n"
                "<!-- release-directive -->\n"
                f"```json\n{json.dumps(directive, indent=2)}\n```\n"
            ),
        },
    )
    mine = _parse_attempt(as_object(created))
    others = [attempt for attempt in open_attempts() if attempt != mine]
    return settle([mine, *others], sha)


def settle(attempts: list[Attempt], sha: str) -> Attempt:
    """Leave one open attempt for ``sha``: the oldest.

    GitHub has no way to claim "the only open attempt" up front, so two starts
    can each open a record. Every start ends here, so one that was interrupted
    is cleaned up by the next.
    """
    oldest, *newer = sorted(attempts, key=lambda attempt: attempt.issue)
    close_duplicates(oldest, [attempt for attempt in newer if attempt.sha == sha])
    if oldest.sha != sha:
        raise ValueError(
            f"attempt #{oldest.issue} is still open for {oldest.sha}; "
            "close it before starting another"
        )
    return oldest


def close_duplicates(kept: Attempt, duplicates: list[Attempt]) -> None:
    for attempt in duplicates:
        comment(attempt, f"Superseded by #{kept.issue} for the same commit.")
        close(attempt, "not_planned")


def close(attempt: Attempt, reason: str) -> None:
    api(
        "PATCH",
        f"issues/{attempt.issue}",
        {"state": "closed", "state_reason": reason},
    )


def require_current(attempt: Attempt) -> None:
    """Merges to master are fine; a new version or a lost candidate is not."""
    pinned = ref_sha(f"heads/{attempt.branch}")
    if pinned != attempt.sha:
        raise ValueError(f"{attempt.branch} moved from the candidate to {pinned}")
    declared = version_at(attempt.sha)
    if declared != attempt.version:
        raise ValueError(f"candidate is version {declared}, not {attempt.version}")
    head = master_sha()
    if head != attempt.sha:
        compared = as_object(api("GET", f"compare/{attempt.sha}...{head}"))
        status = get_str(compared, "status")
        if status != "ahead":
            raise ValueError(f"the candidate is not part of master ({status})")
        shown = version_at(head)
        if shown != attempt.version:
            raise ValueError(f"master now shows {shown}, not {attempt.version}")
    require_tag_free(attempt.version, attempt.sha)


def dispatch_full(attempt: Attempt) -> None:
    """Dispatch each required workflow that has not passed and is not running."""
    require_current(attempt)
    dispatched: list[str] = []
    try:
        for workflow, jobs in required_workflows().items():
            runs = dispatched_runs(attempt.sha, workflow)
            if any(get_str(run, "status") != "completed" for run in runs):
                continue
            if verify_run(attempt.sha, workflow, jobs) is not None:
                continue
            api(
                "POST",
                f"actions/workflows/{workflow}/dispatches",
                {"ref": attempt.branch},
            )
            dispatched.append(workflow)
            print(f"dispatched {workflow}")
    finally:
        if dispatched:
            names = ", ".join(f"`{name}`" for name in dispatched)
            comment(attempt, f"Dispatched {len(dispatched)} workflows: {names}")
    if not dispatched:
        print("nothing to dispatch: every workflow has passed or is running")


def tag(attempt: Attempt) -> None:
    """Tag the candidate with the caller's token, behind the same checks.

    GitHub does not let a workflow's own token tag a commit whose workflow
    files differ from the default branch, which happens as soon as a workflow
    change merges after ``start``.
    """
    _ = verify(attempt.sha)
    require_current(attempt)
    if ref_sha(f"tags/{attempt.version}") is None:
        require_releasable(attempt.sha)
        ref = f"refs/tags/{attempt.version}"
        api("POST", "git/refs", {"ref": ref, "sha": attempt.sha})
        comment(attempt, f"Tagged {attempt.sha} as {attempt.version}.")


def finish(attempt: Attempt, url: str) -> None:
    if ref_sha(f"tags/{attempt.version}") != attempt.sha:
        raise ValueError(f"no tag {attempt.version} at the candidate yet")
    # The release is already public, so an unrelated broken record must not stop this.
    twins = [
        other
        for other in open_attempts(skip_unreadable=True)
        if other.sha == attempt.sha and other.issue != attempt.issue
    ]
    close_duplicates(attempt, twins)
    comment(attempt, f"Released {attempt.version} at {attempt.sha}: {url}")
    close(attempt, "completed")
    if ref_sha(f"heads/{attempt.branch}") is not None:
        api("DELETE", f"git/refs/heads/{attempt.branch}")


class Args(argparse.Namespace):
    command: str = ""
    sha: str = ""
    attempt: int | None = None
    note_file: Path | None = None
    url: str | None = None


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "command",
        choices=(
            "start",
            "dispatch-full",
            "verify",
            "require-current",
            "tag",
            "record",
            "finish",
        ),
    )
    parser.add_argument("--sha", required=True)
    parser.add_argument("--attempt", type=int)
    parser.add_argument("--note-file", type=Path)
    parser.add_argument("--url")
    args = parser.parse_args(namespace=Args())
    try:
        if args.command == "start":
            attempt = start(args.sha)
            print(f"attempt #{attempt.issue}: {attempt.version} on {attempt.branch}")
            return 0
        if args.attempt is None:
            parser.error(f"{args.command} needs --attempt")
        attempt = load_attempt(
            args.attempt, args.sha, allow_closed=args.command == "record"
        )
        if args.command == "dispatch-full":
            dispatch_full(attempt)
        elif args.command == "require-current":
            require_current(attempt)
        elif args.command == "tag":
            tag(attempt)
        elif args.command == "record":
            if args.note_file is None:
                parser.error("record needs --note-file")
            comment(attempt, args.note_file.read_text(encoding="utf-8"))
        elif args.command == "finish":
            if args.url is None:
                parser.error("finish needs --url")
            finish(attempt, args.url)
        else:
            evidence = verify(attempt.sha)
            print(json.dumps({"sha": attempt.sha, "runs": evidence}, sort_keys=True))
    except (KeyError, ValueError, urllib.error.URLError) as exc:
        parser.exit(1, f"release gate: {exc}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
