"""The nightly board matrix: what it starts, and what it reports."""

from __future__ import annotations

import urllib.error
import urllib.parse
from datetime import datetime, timezone

import pytest

from ci import nightly_boards
from ci.nightly_boards import EXTRA_WORKFLOWS, nightly_workflows, report
from ci.release_gate import WORKFLOWS
from ci.util.json_types import JsonObject, JsonValue


NOW = datetime(2026, 12, 25, 15, 20, tzinfo=timezone.utc)
LAST_NIGHT = "2026-12-25T09:20:00Z"
LAST_WEEK = "2026-12-18T09:20:00Z"
# Within the last 12 h, but before the night's first scheduled run.
BEFORE_TONIGHT = "2026-12-25T04:30:00Z"
OLD = "a" * 40
HEAD = "b" * 40


def run(
    sha: str, conclusion: str, created: str = LAST_NIGHT, branch: str = "master"
) -> JsonObject:
    return {
        "head_branch": branch,
        "status": "completed" if conclusion else "queued",
        "conclusion": conclusion or None,
        "head_sha": sha,
        "created_at": created,
        "html_url": f"https://example.test/{sha}",
    }


class FakeGitHub:
    """Workflow runs (newest first) and issues, as the REST API returns them."""

    def __init__(self) -> None:
        self.head: str = HEAD
        self.unreadable: str = ""
        self.runs: dict[str, list[JsonObject]] = {}
        self.issues: list[JsonObject] = []
        self.calls: list[tuple[str, str, JsonObject]] = []

    def api(
        self, method: str, path: str, payload: JsonObject | None = None
    ) -> JsonValue:
        if method != "GET":
            self.calls.append((method, path, payload or {}))
            return {}
        if path.startswith("git/ref/"):
            return {"object": {"sha": self.head}}
        if path.startswith("issues?"):
            return [*self.issues]
        route, _, query = path.partition("?")
        wanted = urllib.parse.parse_qs(query)
        if route.split("/")[2] == self.unreadable:
            raise urllib.error.URLError("bad gateway")
        found = self.runs.get(route.split("/")[2], [])
        if "branch" in wanted:
            found = [r for r in found if r["head_branch"] == wanted["branch"][0]]
        if "head_sha" in wanted:
            found = [r for r in found if r["head_sha"] == wanted["head_sha"][0]]
        if "status" in wanted:
            found = [r for r in found if r["conclusion"] == wanted["status"][0]]
        return {"workflow_runs": [*found]}


@pytest.fixture
def github(monkeypatch: pytest.MonkeyPatch) -> FakeGitHub:
    fake = FakeGitHub()
    monkeypatch.setattr(nightly_boards, "api", fake.api)
    monkeypatch.setattr("ci.release_gate.api", fake.api)

    def two_workflows() -> list[str]:
        return ["avr.yml", "esp.yml"]

    monkeypatch.setattr(nightly_boards, "nightly_workflows", two_workflows)
    return fake


def test_the_night_covers_boards_sizes_and_the_ungated_builds() -> None:
    names = set(nightly_workflows())
    assert {"build_uno.yml", "check_uno_size.yml", "check_teensy41_size.yml"} <= names
    assert set(EXTRA_WORKFLOWS) <= names
    for name in names:
        assert "workflow_dispatch:" in (WORKFLOWS / name).read_text(encoding="utf-8")


def test_dispatch_starts_only_what_has_not_passed_on_this_commit(
    github: FakeGitHub,
) -> None:
    github.runs = {
        "avr.yml": [run(HEAD, "success")],
        "esp.yml": [run(HEAD, "failure", LAST_WEEK), run(OLD, "success", LAST_WEEK)],
    }
    assert nightly_boards.dispatch(NOW) == 0
    assert [path for _, path, _ in github.calls] == [
        "actions/workflows/esp.yml/dispatches"
    ]


def test_an_unchanged_green_master_starts_nothing(github: FakeGitHub) -> None:
    old = run(HEAD, "success", LAST_WEEK)
    github.runs = {"avr.yml": [old], "esp.yml": [old]}
    assert nightly_boards.dispatch(NOW) == 0
    assert github.calls == []
    # Still green in the report, although nothing ran last night.
    assert report(NOW) == 0


def test_a_failure_opens_one_issue_naming_the_board_and_commits(
    github: FakeGitHub,
) -> None:
    github.runs = {
        "avr.yml": [run(HEAD, "success")],
        "esp.yml": [run(HEAD, "failure"), run(OLD, "success", LAST_WEEK)],
    }
    assert report(NOW) == 1
    ((method, path, payload),) = github.calls
    assert (method, path) == ("POST", "issues")
    body = str(payload["body"])
    assert "`esp.yml`" in body and "avr.yml" not in body
    assert "aaaaaaaaaa...bbbbbbbbbb" in body

    github.calls.clear()
    github.issues = [{"number": 7}]
    assert report(NOW) == 1
    assert [(m, p) for m, p, _ in github.calls] == [("PATCH", "issues/7")]


@pytest.mark.parametrize(
    ("runs", "reason"),
    [
        ([], "did not run"),
        ([run(OLD, "success", LAST_WEEK)], "did not run"),
        ([run(HEAD, "")], "still queued"),
        ([run(HEAD, "cancelled")], "cancelled"),
    ],
)
def test_a_missing_or_unfinished_run_is_not_green(
    github: FakeGitHub, runs: list[JsonObject], reason: str
) -> None:
    github.runs = {"avr.yml": [run(HEAD, "success")], "esp.yml": runs}
    assert report(NOW) == 1
    assert reason in str(github.calls[0][2]["body"])


def test_a_green_night_closes_the_issue(github: FakeGitHub) -> None:
    green = [run(HEAD, "success")]
    github.runs = {"avr.yml": green, "esp.yml": green}
    github.issues = [{"number": 7}]
    assert report(NOW) == 0
    ((method, path, payload),) = github.calls
    assert (method, path, payload["state"]) == ("PATCH", "issues/7", "closed")


def test_a_merge_after_an_idle_night_is_not_a_failure(github: FakeGitHub) -> None:
    old = [run(HEAD, "success", LAST_WEEK)]
    github.runs = {
        "ci-labels.yml": [run("c" * 40, ""), run(HEAD, "success")],
        "avr.yml": old,
        "esp.yml": old,
    }
    github.head = "c" * 40
    assert report(NOW) == 0


def test_a_release_sweep_on_the_same_commit_counts(github: FakeGitHub) -> None:
    sweep = [run(HEAD, "success", branch="release-candidate/4.0.0-b")]
    github.runs = {"avr.yml": sweep, "esp.yml": sweep}
    assert nightly_boards.dispatch(NOW) == 0
    assert github.calls == []
    assert report(NOW) == 0


def test_an_api_error_does_not_hide_another_failure(github: FakeGitHub) -> None:
    github.runs = {"esp.yml": [run(HEAD, "failure")]}
    github.unreadable = "avr.yml"
    assert report(NOW) == 1
    body = str(github.calls[0][2]["body"])
    assert "`esp.yml`" in body and "could not read" in body


def test_dispatch_is_paced(github: FakeGitHub, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(nightly_boards, "MAX_ACTIVE", 1)
    assert nightly_boards.dispatch(NOW) == 0
    assert [path for _, path, _ in github.calls] == [
        "actions/workflows/avr.yml/dispatches"
    ]
    github.calls.clear()
    github.runs = {"avr.yml": [run(HEAD, "")]}
    assert nightly_boards.dispatch(NOW) == 0
    assert github.calls == []


def test_a_board_runs_once_a_night(github: FakeGitHub) -> None:
    # master moved between two dispatches, and the first try failed.
    github.runs = {
        "ci-labels.yml": [run(OLD, "success")],
        "avr.yml": [run(HEAD, "failure")],
        "esp.yml": [run(HEAD, "success")],
    }
    assert nightly_boards.dispatch(NOW) == 0
    assert github.calls == []


def test_a_sweep_on_an_older_commit_does_not_stop_tonight(github: FakeGitHub) -> None:
    sweep = run(OLD, "success", BEFORE_TONIGHT)
    github.runs = {
        "ci-labels.yml": [run(HEAD, "")],
        "avr.yml": [sweep],
        "esp.yml": [run(OLD, "failure", BEFORE_TONIGHT)],
    }
    assert nightly_boards.dispatch(NOW) == 0
    assert [path for _, path, _ in github.calls] == [
        "actions/workflows/avr.yml/dispatches",
        "actions/workflows/esp.yml/dispatches",
    ]


@pytest.mark.parametrize("conclusion", ["success", "failure"])
def test_the_report_ignores_a_sweep_on_an_older_commit(
    github: FakeGitHub, conclusion: str
) -> None:
    github.runs = {
        "ci-labels.yml": [run(HEAD, "")],
        "avr.yml": [run(HEAD, "success")],
        "esp.yml": [run(OLD, conclusion, BEFORE_TONIGHT)],
    }
    assert report(NOW) == 1
    body = str(github.calls[0][2]["body"])
    assert "| `esp.yml` | did not run |" in body


def test_an_older_unfinished_run_still_holds_a_runner(
    github: FakeGitHub, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(nightly_boards, "MAX_ACTIVE", 1)
    github.runs = {
        "ci-labels.yml": [run(HEAD, "")],
        "esp.yml": [run(OLD, "", LAST_WEEK)],
    }
    assert nightly_boards.dispatch(NOW) == 0
    assert github.calls == []
    # Dispatch held it back for that run, so the report names the run.
    assert report(NOW) == 1
    assert "[still queued]" in str(github.calls[0][2]["body"])


def test_the_report_names_the_unfinished_run_over_an_older_failure(
    github: FakeGitHub,
) -> None:
    github.runs = {
        "ci-labels.yml": [run(HEAD, "")],
        "avr.yml": [run(HEAD, "success")],
        "esp.yml": [run(HEAD, "failure", BEFORE_TONIGHT), run(OLD, "", LAST_WEEK)],
    }
    assert report(NOW) == 1
    assert "[still queued]" in str(github.calls[0][2]["body"])


def test_every_scheduled_time_maps_to_a_step() -> None:
    text = (WORKFLOWS / "ci-labels.yml").read_text(encoding="utf-8")
    crons = [line.split("'")[1] for line in text.splitlines() if "- cron:" in line]
    first, second = crons
    assert f"schedule == '{first}' && 'dispatch' || 'report'" in text
    assert first != second
