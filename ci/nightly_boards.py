"""Build every board on master once a night, and keep one issue on what broke.

Pull requests build one board (ci/changed_targets.py), so this is where a break
or a size increase on another platform shows up. `ci-labels.yml` runs it in two steps:

  dispatch   Every half hour, start the next few board workflows that have no
             passing run on the commit the first dispatch saw. Only MAX_ACTIVE
             run at once, so the matrix never fills the runner pool that pull
             requests and the merge queue need. If master has not changed since
             a green night, nothing is left to start.
  report     Hours later, read the results. Failures go into one open issue
             with the commit range to search; a green night closes it.

Nothing is stored between nights: every answer comes from the workflow runs.
"""

from __future__ import annotations

import argparse
import sys
import urllib.error
import urllib.parse
from dataclasses import dataclass
from datetime import datetime, timedelta, timezone

from ci.ci_labels import board_jobs, test_jobs
from ci.release_gate import api, dispatched_runs, master_sha, objects
from ci.util.json_types import JsonObject, as_object, get_str


LABEL = "nightly-boards"
TITLE = "Nightly board matrix is failing on master"
# Board builds outside the label catalog, which only lists build_template users.
EXTRA_WORKFLOWS = (
    "build_arduino_uno_q_zephyr.yml",
    "build_bare_idf.yml",
    "build_clone_and_compile.yml",
    "build_esp_extra_libs.yml",
)
# How far back to look for the night's first scheduled run.
WINDOW = timedelta(hours=12)
MAX_ACTIVE = 12


def nightly_workflows() -> list[str]:
    """Every board, size, QEMU, AVR8JS, bloat and WASM workflow."""
    return sorted({*board_jobs(), *test_jobs(), *EXTRA_WORKFLOWS})


@dataclass(frozen=True)
class Failure:
    workflow: str
    reason: str
    sha: str
    url: str
    last_good: str


def _runs(workflow: str, **query: str) -> list[JsonObject]:
    """A workflow's runs, newest first."""
    encoded = urllib.parse.urlencode({"per_page": 20, **query})
    data = as_object(api("GET", f"actions/workflows/{workflow}/runs?{encoded}"))
    return objects(data.get("workflow_runs"))


def _created_since(run: JsonObject, start: datetime) -> bool:
    created = get_str(run, "created_at")
    return bool(created) and (
        datetime.fromisoformat(created.replace("Z", "+00:00")) >= start
    )


@dataclass(frozen=True)
class Night:
    # The commit this night's first dispatch saw. master may have moved since.
    sha: str
    # A run on another commit counts for this night only if created since then.
    start: datetime


def tonight(now: datetime) -> Night:
    """The night that began with the oldest scheduled run inside WINDOW."""
    scheduled = _runs("ci-labels.yml", event="schedule")
    recent = [run for run in scheduled if _created_since(run, now - WINDOW)]
    if not recent:
        return Night(master_sha(), now - WINDOW)
    created = get_str(recent[-1], "created_at").replace("Z", "+00:00")
    return Night(get_str(recent[-1], "head_sha"), datetime.fromisoformat(created))


def dispatch(now: datetime) -> int:
    night = tonight(now)
    waiting: list[str] = []
    active = 0
    failed: list[str] = []
    for workflow in nightly_workflows():
        try:
            on_commit = dispatched_runs(night.sha, workflow)
            on_master = _runs(workflow, event="workflow_dispatch", branch="master")
        except urllib.error.URLError as exc:
            # One bad workflow must not stop the rest of the night.
            print(f"could not read {workflow}: {exc}", file=sys.stderr)
            failed.append(workflow)
            continue
        # A run that failed tonight is for the report, not for another try.
        started = [run for run in on_master if _created_since(run, night.start)]
        # Any unfinished run holds a runner, however old it is.
        unfinished = [
            run
            for run in [*on_commit, *on_master]
            if get_str(run, "status") != "completed"
        ]
        if unfinished:
            active += 1
        elif not started and not any(
            get_str(run, "conclusion") == "success" for run in on_commit
        ):
            waiting.append(workflow)
    batch = waiting[: max(0, MAX_ACTIVE - active)]
    for workflow in batch:
        try:
            api("POST", f"actions/workflows/{workflow}/dispatches", {"ref": "master"})
        except urllib.error.URLError as exc:
            print(f"could not start {workflow}: {exc}", file=sys.stderr)
            failed.append(workflow)
    print(
        f"tonight's commit is {night.sha}: {active} running, {len(batch)} started, "
        f"{len(waiting) - len(batch)} waiting, {len(failed)} errors"
    )
    return 1 if failed else 0


def check(workflow: str, night: Night) -> Failure | None:
    """The workflow's problem last night, or None when it is green."""
    # Same question dispatch asked, on any branch: a release sweep pins its
    # branch at a master commit, and dispatch then starts nothing.
    on_commit = dispatched_runs(night.sha, workflow)
    if any(get_str(run, "conclusion") == "success" for run in on_commit):
        return None
    on_master = _runs(workflow, event="workflow_dispatch", branch="master")
    # A merge between the schedule and the dispatch moves the runs to a newer
    # commit, so last night's newest run on master counts as well.
    last_night = [run for run in on_master if _created_since(run, night.start)]
    # Dispatch also holds a workflow back for an older run that is unfinished.
    held = [
        run for run in [*on_commit, *on_master] if get_str(run, "status") != "completed"
    ]
    latest = next(iter([*last_night, *held, *on_commit]), {})
    if get_str(latest, "conclusion") == "success":
        return None
    if not latest:
        reason = "did not run"
    elif get_str(latest, "status") != "completed":
        reason = f"still {get_str(latest, 'status')}"
    else:
        reason = get_str(latest, "conclusion") or "no result"
    good = _runs(workflow, event="workflow_dispatch", branch="master", status="success")
    return Failure(
        workflow,
        reason,
        get_str(latest, "head_sha") or night.sha,
        get_str(latest, "html_url"),
        get_str(good[0], "head_sha") if good else "",
    )


def check_all(now: datetime) -> list[Failure]:
    night = tonight(now)
    failures: list[Failure] = []
    for workflow in nightly_workflows():
        try:
            found = check(workflow, night)
        except urllib.error.URLError as exc:
            # One unreadable workflow must not hide the others' failures.
            found = Failure(
                workflow, f"could not read its runs: {exc}", night.sha, "", ""
            )
        if found is not None:
            failures.append(found)
    return failures


def render(failures: list[Failure], total: int, now: datetime) -> str:
    lines = [
        f"{len(failures)} of {total} board workflows did not pass on master in the "
        f"night of {now:%Y-%m-%d}. Pull requests build one board, so a break on "
        "another platform is first seen here (docs/CI_MODES.md).",
        "",
        "| Workflow | Result | Commits since it last passed |",
        "|---|---|---|",
    ]
    for item in failures:
        result = f"[{item.reason}]({item.url})" if item.url else item.reason
        if item.last_good and item.sha and item.last_good != item.sha:
            span = f"{item.last_good[:10]}...{item.sha[:10]}"
        elif item.last_good:
            span = f"none: it passed on {item.last_good[:10]} before"
        else:
            span = "no passing nightly run yet"
        lines.append(f"| `{item.workflow}` | {result} | {span} |")
    lines += ["", "This issue is updated every night and closes itself when all pass."]
    return "\n".join(lines)


def report(now: datetime) -> int:
    workflows = nightly_workflows()
    failures = check_all(now)
    issues = objects(api("GET", f"issues?labels={LABEL}&state=open&per_page=100"))
    numbers = [n for issue in issues if isinstance(n := issue.get("number"), int)]
    number = min(numbers) if numbers else None
    if not failures:
        print(f"all {len(workflows)} board workflows passed")
        if number is not None:
            body: JsonObject = {"state": "closed", "state_reason": "completed"}
            api("PATCH", f"issues/{number}", body)
        return 0
    text = render(failures, len(workflows), now)
    print(text)
    if number is None:
        api("POST", "issues", {"title": TITLE, "labels": [LABEL], "body": text})
    else:
        api("PATCH", f"issues/{number}", {"body": text})
    return 1


class Args(argparse.Namespace):
    command: str = ""


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("command", choices=("dispatch", "report"))
    args = parser.parse_args(namespace=Args())
    now = datetime.now(timezone.utc)
    return dispatch(now) if args.command == "dispatch" else report(now)


if __name__ == "__main__":
    raise SystemExit(main())
