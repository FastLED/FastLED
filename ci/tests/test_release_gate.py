"""The release gate must fail closed before a tag can be created."""

import base64
import dataclasses
import re
import urllib.error
from email.message import Message
from pathlib import Path

import pytest
import yaml

from ci import check_released_sources, release, release_gate


SHA = "a" * 40
OTHER = "b" * 40


def test_catalog_includes_board_tests_and_hosted_macos() -> None:
    required = release_gate.required_workflows()
    assert "build.yml" in required
    assert "qemu_esp32c3_test.yml" in required
    assert "build_wasm.yml" in required
    assert "ci-labels.yml" in required
    assert required["unit_test_macos.yml"] == {
        "test (macos-15-intel) / build",
        "test (macos-15) / build",
    }
    assert required["example_test_macos.yml"] == required["unit_test_macos.yml"]
    assert "build_uno / build" in required["build.yml"]
    assert (
        "esp32c3_qemu_test (Test, Test loop!) / qemu_test"
        in required["qemu_esp32c3_test.yml"]
    )
    assert "unit_test_linux.yml" in required
    # The Linux job compiles for Windows as well; no Windows job exists.
    assert not [name for name in required if "windows" in name]


def test_reusable_workflow_requires_all_validation_jobs(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    (tmp_path / "parent.yml").write_text(
        "jobs:\n  board:\n    uses: ./.github/workflows/child.yml\n"
    )
    (tmp_path / "child.yml").write_text(
        "jobs:\n"
        "  pool:\n    name: Select runner\n"
        "  build:\n    needs: pool\n"
        "  verify:\n    name: Verify output\n    needs: build\n"
    )
    monkeypatch.setattr(release_gate, "WORKFLOWS", tmp_path)
    assert release_gate._job_names("parent.yml", {"board"}) == {
        "board / build",
        "board / Verify output",
    }


def test_every_release_cell_can_be_dispatched() -> None:
    workflows = Path(__file__).resolve().parents[2] / ".github/workflows"
    for filename in release_gate.required_workflows():
        data = yaml.load((workflows / filename).read_text(), Loader=yaml.BaseLoader)
        assert "workflow_dispatch" in data["on"], filename


def test_run_requires_exact_sha_successful_dispatch_and_all_jobs(monkeypatch) -> None:
    run = {
        "head_sha": SHA,
        "event": "workflow_dispatch",
        "conclusion": "success",
        "id": 17,
    }
    jobs = {"jobs": [{"name": "build", "conclusion": "success"}]}

    def fake_api(_method, path, _payload=None):
        return {"workflow_runs": [run]} if "/runs?" in path else jobs

    monkeypatch.setattr(release_gate, "api", fake_api)
    assert release_gate.verify_run(SHA, "build_uno.yml", {"build"}) == 17
    for change in (
        {"head_sha": "b" * 40},
        {"event": "pull_request"},
        {"conclusion": "failure"},
    ):
        run.update(change)
        assert release_gate.verify_run(SHA, "build_uno.yml", {"build"}) is None
        run.update(
            {"head_sha": SHA, "event": "workflow_dispatch", "conclusion": "success"}
        )
    jobs["jobs"][0]["conclusion"] = "skipped"
    assert release_gate.verify_run(SHA, "build_uno.yml", {"build"}) is None
    jobs["jobs"] = []
    assert release_gate.verify_run(SHA, "build_uno.yml", {"build"}) is None


def test_extra_successful_job_cannot_replace_required_cell(monkeypatch) -> None:
    run = {
        "head_sha": SHA,
        "event": "workflow_dispatch",
        "conclusion": "success",
        "id": 19,
    }
    jobs = {
        "jobs": [
            {"name": "build_uno / build", "conclusion": "success"},
            {"name": "unrelated / build", "conclusion": "success"},
        ]
    }

    def fake_api(_method, path, _payload=None):
        return {"workflow_runs": [run]} if "/runs?" in path else jobs

    monkeypatch.setattr(release_gate, "api", fake_api)
    expected = {"build_uno / build", "build_esp32dev / build"}
    assert release_gate.verify_run(SHA, "build.yml", expected) is None
    jobs["jobs"][1]["name"] = "build_esp32dev / build"
    assert release_gate.verify_run(SHA, "build.yml", expected) == 19


def test_macos_requires_both_hosted_architectures(monkeypatch) -> None:
    jobs = {
        "jobs": [
            {"name": "test (macos-15-intel) / build", "conclusion": "success"},
            {"name": "test (macos-15) / build", "conclusion": "success"},
        ]
    }

    def fake_api(_method, path, _payload=None):
        if "/runs?" in path:
            return {
                "workflow_runs": [
                    {
                        "head_sha": SHA,
                        "event": "workflow_dispatch",
                        "conclusion": "success",
                        "id": 18,
                    }
                ]
            }
        return jobs

    monkeypatch.setattr(release_gate, "api", fake_api)
    expected = {"test (macos-15-intel) / build", "test (macos-15) / build"}
    assert release_gate.verify_run(SHA, "unit_test_macos.yml", expected) == 18
    jobs["jobs"][1]["name"] = "test (macos-15-intel) / build"
    assert release_gate.verify_run(SHA, "unit_test_macos.yml", expected) is None


def test_missing_workflow_fails_entire_release(monkeypatch) -> None:
    monkeypatch.setattr(
        release_gate, "required_workflows", lambda: {"build_uno.yml": {"build"}}
    )
    monkeypatch.setattr(release_gate, "verify_run", lambda *_args: None)
    with pytest.raises(ValueError, match="missing exact-SHA successful full CI"):
        release_gate.verify(SHA)


class FakeGitHub:
    """The slice of the GitHub API a release attempt reads and writes."""

    def __init__(self) -> None:
        self.master = SHA
        self.versions = {SHA: "1.2.3"}
        self.descends_from_candidate = True
        self.branches: dict[str, str] = {}
        self.tags: dict[str, str] = {}
        self.issues: dict[int, dict] = {}
        self.runs: dict[str, list[dict]] = {}
        self.comments: list[str] = []
        self.dispatched: list[tuple[str, str]] = []

    def __call__(self, method: str, path: str, payload: dict | None = None):
        payload = payload or {}
        if path == "git/ref/heads/master":
            return {"object": {"sha": self.master, "type": "commit"}}
        for kind, refs in (("heads", self.branches), ("tags", self.tags)):
            if method == "GET" and path.startswith(f"git/ref/{kind}/"):
                name = path.removeprefix(f"git/ref/{kind}/")
                if name not in refs:
                    raise urllib.error.HTTPError(
                        path, 404, "Not Found", Message(), None
                    )
                return {"object": {"sha": refs[name], "type": "commit"}}
        if path == "git/refs":
            _, kind, name = payload["ref"].split("/", 2)
            {"heads": self.branches, "tags": self.tags}[kind][name] = payload["sha"]
            return {}
        if method == "DELETE" and path.startswith("git/refs/heads/"):
            del self.branches[path.removeprefix("git/refs/heads/")]
            return {}
        if path.startswith("contents/library.properties?ref="):
            version = self.versions[path.split("=")[1]]
            text = f"name=FastLED\nversion={version}\n"
            return {"content": base64.b64encode(text.encode()).decode()}
        if path.startswith("compare/"):
            return {"status": "ahead" if self.descends_from_candidate else "diverged"}
        if path.startswith("issues?"):
            return [i for i in self.issues.values() if i["state"] == "open"]
        if method == "POST" and path == "issues":
            number = 100 + len(self.issues)
            self.issues[number] = {
                "number": number,
                "state": "open",
                "body": payload["body"],
                "labels": [{"name": name} for name in payload["labels"]],
            }
            return self.issues[number]
        if path.endswith("/comments"):
            self.comments.append(payload["body"])
            return {}
        if path.startswith("issues/"):
            issue = self.issues[int(path.removeprefix("issues/"))]
            issue.update(payload)
            return issue
        if path.endswith("/dispatches"):
            self.dispatched.append((path.split("/")[2], payload["ref"]))
            return {}
        if "/runs?" in path:
            return {"workflow_runs": self.runs.get(path.split("/")[2], [])}
        if path.startswith("actions/runs/"):
            return {"jobs": [{"name": "build", "conclusion": "success"}]}
        raise AssertionError(f"unexpected {method} {path}")


@pytest.fixture
def github(monkeypatch: pytest.MonkeyPatch) -> FakeGitHub:
    fake = FakeGitHub()
    monkeypatch.setattr(release_gate, "api", fake)
    monkeypatch.setattr(release_gate, "require_releasable", lambda _sha: None)
    monkeypatch.setattr(
        release_gate,
        "required_workflows",
        lambda: {"a.yml": {"build"}, "b.yml": {"build"}},
    )
    return fake


def _run(status: str, conclusion: str | None, run_id: int = 7) -> dict:
    return {
        "id": run_id,
        "head_sha": SHA,
        "event": "workflow_dispatch",
        "status": status,
        "conclusion": conclusion,
    }


def test_start_pins_the_candidate_and_opens_one_record(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    assert attempt.version == "1.2.3"
    assert github.branches == {attempt.branch: SHA}
    assert release_gate.load_attempt(attempt.issue, SHA) == attempt
    # A retry resumes the same record instead of opening a second one.
    assert release_gate.start(SHA) == attempt
    assert len(github.issues) == 1


def test_start_refuses_a_second_candidate_or_a_used_version(
    github: FakeGitHub,
) -> None:
    with pytest.raises(ValueError, match="current master HEAD"):
        release_gate.start(OTHER)
    github.tags["1.2.3"] = OTHER
    with pytest.raises(ValueError, match="tag 1.2.3 already"):
        release_gate.start(SHA)
    assert github.branches == {} and github.issues == {}
    github.tags.clear()
    attempt = release_gate.start(SHA)
    github.master, github.versions[OTHER] = OTHER, "1.2.3"
    with pytest.raises(ValueError, match=f"#{attempt.issue} is still open"):
        release_gate.start(OTHER)


def test_simultaneous_starts_settle_on_the_oldest_record(
    github: FakeGitHub, monkeypatch: pytest.MonkeyPatch
) -> None:
    winner = release_gate.start(SHA)
    listed = [[], list(github.issues.values())]

    def racing(method: str, path: str, payload: dict | None = None):
        # The first listing was read before the other caller opened its issue.
        if path.startswith("issues?") and len(listed) == 2:
            return listed.pop(0)
        return github(method, path, payload)

    monkeypatch.setattr(release_gate, "api", racing)
    assert release_gate.start(SHA) == winner
    states = [issue["state"] for issue in github.issues.values()]
    assert states == ["open", "closed"]
    assert github.branches == {winner.branch: SHA}


def test_start_closes_a_duplicate_left_by_an_interrupted_start(
    github: FakeGitHub,
) -> None:
    attempt = release_gate.start(SHA)
    # Another start opened its record and died before it could settle.
    github.issues[101] = {**github.issues[attempt.issue], "number": 101}
    assert release_gate.start(SHA) == attempt
    states = {number: issue["state"] for number, issue in github.issues.items()}
    assert states == {attempt.issue: "open", 101: "closed"}
    assert github.branches == {attempt.branch: SHA}


def test_edited_version_is_refused(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    edited = dataclasses.replace(attempt, version="1.2.9")
    with pytest.raises(ValueError, match="candidate is version 1.2.3, not 1.2.9"):
        release_gate.require_current(edited)


def test_merges_to_master_do_not_invalidate_the_candidate(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    github.master, github.versions[OTHER] = OTHER, "1.2.3"
    release_gate.dispatch_full(attempt)
    assert github.dispatched == [("a.yml", attempt.branch), ("b.yml", attempt.branch)]
    release_gate.require_current(attempt)


def test_stale_candidate_is_refused(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    github.master, github.versions[OTHER] = OTHER, "1.2.4"
    with pytest.raises(ValueError, match="master now shows 1.2.4"):
        release_gate.require_current(attempt)
    github.versions[OTHER] = "1.2.3"
    github.descends_from_candidate = False
    with pytest.raises(ValueError, match="not part of master"):
        release_gate.require_current(attempt)
    github.descends_from_candidate = True
    github.branches[attempt.branch] = OTHER
    with pytest.raises(ValueError, match="moved"):
        release_gate.require_current(attempt)
    github.branches[attempt.branch] = SHA
    github.tags["1.2.3"] = OTHER
    with pytest.raises(ValueError, match="tag 1.2.3 already"):
        release_gate.require_current(attempt)
    # A retry after the tag was made at the candidate may still publish.
    github.tags["1.2.3"] = SHA
    release_gate.require_current(attempt)


def test_dispatch_resumes_only_what_still_needs_to_run(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    github.runs = {
        "a.yml": [_run("completed", "success")],
        "b.yml": [_run("completed", "failure")],
    }
    release_gate.dispatch_full(attempt)
    assert github.dispatched == [("b.yml", attempt.branch)]
    assert "`b.yml`" in github.comments[-1] and "`a.yml`" not in github.comments[-1]
    github.runs["b.yml"].append(_run("in_progress", None))
    release_gate.dispatch_full(attempt)
    assert len(github.dispatched) == 1


def test_record_must_be_open_labeled_and_match(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    issue = github.issues[attempt.issue]
    with pytest.raises(ValueError, match="candidate"):
        release_gate.load_attempt(attempt.issue, OTHER)
    body = issue["body"]
    issue["body"] = "no directive here"
    with pytest.raises(ValueError, match="no release directive"):
        release_gate.load_attempt(attempt.issue, SHA)
    issue["body"] = body.replace('"b.yml"', '"c.yml"')
    with pytest.raises(ValueError, match="required workflows"):
        release_gate.load_attempt(attempt.issue, SHA)
    issue["body"], labels, issue["labels"] = body, issue["labels"], []
    with pytest.raises(ValueError, match="release-attempt"):
        release_gate.load_attempt(attempt.issue, SHA)
    issue["labels"], issue["state"] = labels, "closed"
    with pytest.raises(ValueError, match="closed"):
        release_gate.load_attempt(attempt.issue, SHA)
    # The run that closed the record still adds its outcome.
    assert release_gate.load_attempt(attempt.issue, SHA, allow_closed=True) == attempt


def test_tag_runs_the_release_checks_first(
    github: FakeGitHub, monkeypatch: pytest.MonkeyPatch
) -> None:
    attempt = release_gate.start(SHA)
    for name in ("a.yml", "b.yml"):
        github.runs[name] = [_run("completed", "success")]

    def refuse(_sha: str) -> None:
        raise ValueError("not a valid release")

    monkeypatch.setattr(release_gate, "require_releasable", refuse)
    with pytest.raises(ValueError, match="not a valid release"):
        release_gate.tag(attempt)
    assert github.tags == {}


def test_removed_source_makes_a_candidate_unreleasable(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    monkeypatch.setattr(release, "_git", lambda *_args: SHA)
    monkeypatch.setattr(release, "cmd_check", lambda *_args, **_kwargs: 0)
    monkeypatch.setattr(check_released_sources, "check", lambda _rev: 1)
    with pytest.raises(ValueError, match="removes a released source"):
        release_gate.require_releasable(SHA)


def test_tag_needs_full_evidence_and_is_created_once(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    github.runs["a.yml"] = [_run("completed", "success")]
    with pytest.raises(ValueError, match="missing exact-SHA.*b.yml"):
        release_gate.tag(attempt)
    assert github.tags == {}
    github.runs["b.yml"] = [_run("completed", "success")]
    release_gate.tag(attempt)
    assert github.tags == {"1.2.3": SHA}
    comments = len(github.comments)
    release_gate.tag(attempt)
    assert len(github.comments) == comments


def test_finish_records_the_release_and_closes_the_attempt(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    with pytest.raises(ValueError, match="no tag"):
        release_gate.finish(attempt, "https://example.invalid/r")
    assert github.issues[attempt.issue]["state"] == "open"
    github.tags["1.2.3"] = SHA
    release_gate.finish(attempt, "https://example.invalid/r")
    assert github.issues[attempt.issue]["state"] == "closed"
    assert "https://example.invalid/r" in github.comments[-1]
    assert github.branches == {}


def test_finish_closes_a_leftover_duplicate(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    github.issues[101] = {**github.issues[attempt.issue], "number": 101}
    github.tags["1.2.3"] = SHA
    release_gate.finish(attempt, "https://example.invalid/r")
    assert {issue["state"] for issue in github.issues.values()} == {"closed"}


def test_unreadable_record_stops_start_but_not_finish(github: FakeGitHub) -> None:
    attempt = release_gate.start(SHA)
    broken = {**github.issues[attempt.issue], "number": 101, "body": "edited"}
    github.issues[101] = broken
    with pytest.raises(ValueError, match="#101 has no release directive"):
        release_gate.start(SHA)
    github.tags["1.2.3"] = SHA
    release_gate.finish(attempt, "https://example.invalid/r")
    assert github.issues[attempt.issue]["state"] == "closed"
    assert github.issues[101]["state"] == "open"


def test_record_opened_while_its_twin_finished_does_not_block(
    github: FakeGitHub,
) -> None:
    attempt = release_gate.start(SHA)
    leftover = {**github.issues[attempt.issue], "number": 101}
    github.tags["1.2.3"] = SHA
    release_gate.finish(attempt, "https://example.invalid/r")
    # Another start creates its record after finish looked, then dies.
    github.issues[101] = leftover
    github.master, github.versions[OTHER] = OTHER, "1.2.4"
    following = release_gate.start(OTHER)
    assert following.sha == OTHER
    assert github.issues[101]["state"] == "closed"


def test_required_workflows_run_on_the_candidate_branch() -> None:
    """A dispatch on a branch other than master must still run its jobs."""
    workflows = Path(__file__).resolve().parents[2] / ".github/workflows"
    for filename in release_gate.required_workflows():
        source = (workflows / filename).read_text()
        # Job-level conditions are indented four spaces; steps sit deeper.
        gated = re.search(r"^    if:.*refs/heads/master", source, re.MULTILINE)
        assert gated is None, filename


def test_release_workflow_is_manual_and_gate_precedes_writes() -> None:
    path = Path(__file__).resolve().parents[2] / ".github/workflows/release.yml"
    source = path.read_text()
    data = yaml.load(source, Loader=yaml.BaseLoader)
    assert set(data["on"]) == {"workflow_dispatch"}
    assert {"attempt", "candidate_sha", "dry_run"} <= set(
        data["on"]["workflow_dispatch"]["inputs"]
    )
    steps = data["jobs"]["release"]["steps"]
    gate_index = next(
        i
        for i, step in enumerate(steps)
        if step.get("name") == "Verify exact candidate full CI"
    )
    for i, step in enumerate(steps):
        if "gh release create" in step.get("run", "") or "gh workflow run" in step.get(
            "run", ""
        ):
            assert i > gate_index
            assert "inputs.dry_run == false" in step["if"]
    last_read_index = next(
        i
        for i, step in enumerate(steps)
        if step.get("name") == "Recheck the candidate immediately before release"
    )
    assert gate_index < last_read_index
    assert "ci/release_gate.py require-current" in steps[last_read_index]["run"]
    write_indexes = [
        i for i, step in enumerate(steps) if "gh release create" in step.get("run", "")
    ]
    assert write_indexes and min(write_indexes) == last_read_index + 1
    assert "Require an open record for this candidate" in [
        step.get("name") for step in steps[:gate_index]
    ]
    assert '--target "$CANDIDATE_SHA"' in source
    # The dry run leaves the attempt open; only a real release closes it.
    after_writes = source[source.rindex("gh release create") :]
    finish = after_writes[after_writes.index("- name: Record the release") :]
    assert "if: inputs.dry_run == false" in finish
    assert "release_gate.py finish" in finish
    # Last, so that a failure to finish is part of the recorded outcome.
    assert "release_gate.py record" in steps[-1]["run"]
    assert steps[-1]["if"] == "always()"
