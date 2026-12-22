"""Keep the live example smoke gate separate from the full nightly sweep."""

from pathlib import Path
from typing import cast

import yaml


ROOT = Path(__file__).resolve().parents[2]
WORKFLOWS = ROOT / ".github" / "workflows"
EXPECTED_POOL_SELECT = (
    "forge-ci/ci.yml/actions/pool-select@837ae7f3ed55d1aaa74044601a62842845400d67"
)


def test_live_example_workflows_select_compile_tests() -> None:
    template = (WORKFLOWS / "template_example_test.yml").read_text(encoding="utf-8")
    assert '--example-group "$FASTLED_EXAMPLE_GROUP"' in template
    assert "--no-parallel" not in template
    assert "FASTLED_EXAMPLE_JOBS=2" in template
    assert "Build bytes:" in template
    assert "Run Example Blink" not in template
    assert "Run All Examples" not in template

    for os_name in ("linux", "macos", "windows"):
        caller = (WORKFLOWS / f"example_test_{os_name}.yml").read_text(encoding="utf-8")
        assert "example-group: CompileTests" in caller
        assert "pull_request:" in caller


def test_nightly_and_full_sanitizer_select_full_examples() -> None:
    nightly = (WORKFLOWS / "nightly-examples.yml").read_text(encoding="utf-8")
    assert "schedule:" in nightly
    assert "workflow_dispatch:" in nightly
    assert "example-group: Nightly" in nightly
    assert "uses: ./.github/workflows/build_template.yml" in nightly
    assert "args: esp32s3 --examples AutoResearch" in nightly
    assert "pull-requests: read" in nightly

    full_sanitizer = (WORKFLOWS / "full_sanitizer_linux.yml").read_text(
        encoding="utf-8"
    )
    assert "example-group: Nightly" in full_sanitizer
    assert "pull-requests: read" in full_sanitizer


def test_build_and_test_workflows_do_not_request_unused_oidc() -> None:
    # Template workflows whose callers handle runner reservation never need OIDC.
    for name in (
        "template_example_test.yml",
        "template_unit_test.yml",
    ):
        workflow = (WORKFLOWS / name).read_text(encoding="utf-8")
        assert "id-token: write" not in workflow, name

    # Workflows that request OIDC must actively use it for Signal runner leases
    # (directly via `source: lease` or by calling `build_template.yml`).
    for name in (
        "nightly-examples.yml",
        "full_sanitizer_linux.yml",
        "build_template.yml",
        "check_attiny85_twinklefox.yml",
    ):
        workflow = (WORKFLOWS / name).read_text(encoding="utf-8")
        if "id-token: write" in workflow:
            assert (
                "source: lease" in workflow
                or "uses: ./.github/workflows/build_template.yml" in workflow
            ), name


def test_readme_examples_badge_reports_nightly_workflow() -> None:
    readme = (ROOT / "README.md").read_text(encoding="utf-8")
    # Both scheduled and manually dispatched runs execute the same full sweep.
    assert "nightly-examples.yml/badge.svg)" in readme
    assert "nightly-examples.yml/badge.svg?event=schedule" not in readme
    assert "Nightly Examples (Linux)" in readme


def _as_dict(value: object) -> dict[str, object]:
    if not isinstance(value, dict):
        return {}
    return {str(k): v for k, v in value.items()}


def _as_list(value: object) -> list[object]:
    return list(value) if isinstance(value, list) else []


def test_forge_pool_routing_contract() -> None:
    """Every Forge CI selector uses the allowlisted pin, Forge-CI-first fallback,
    kill-switch, and defense-in-depth fork guards (and routes same-repo PRs)."""
    checked = 0
    for path in sorted(WORKFLOWS.glob("*.yml")):
        text = path.read_text(encoding="utf-8")
        raw = cast(object, yaml.load(text, Loader=yaml.BaseLoader))
        assert isinstance(raw, dict), f"{path.name} did not parse as YAML mapping"
        data = _as_dict(raw)
        if "actions/pool-select" not in text:
            continue
        events = _as_dict(data.get("on"))
        jobs = _as_dict(data.get("jobs"))
        for job_id, raw_job in jobs.items():
            job = _as_dict(raw_job)
            if not job:
                continue
            steps = [_as_dict(s) for s in _as_list(job.get("steps"))]
            pool_steps = [
                s for s in steps if "actions/pool-select" in str(s.get("uses") or "")
            ]
            if not pool_steps:
                continue
            checked += 1
            loc = f"{path.name}/{job_id}"
            job_if = str(job.get("if") or "")
            assert "vars.FORGE_POOL_LABELS != ''" in job_if, loc
            assert "vars.FORGE_POOL_LEASE_CLASS != ''" in job_if, loc
            assert "vars.FORGE_POOL_MODE != 'hosted'" in job_if, loc
            assert int(str(job.get("timeout-minutes") or "99")) <= 2, loc
            assert "vars.FORGE_QUICK_LABELS" in str(job.get("runs-on") or ""), loc
            perms = _as_dict(job.get("permissions"))
            assert perms.get("id-token") == "write", loc
            # Workflows triggered on pull_request (other than merge_group-only
            # queue jobs in ci-labels.yml) must route same-repo PRs to Forge CI.
            if (
                "pull_request" in events
                and path.name != "ci-labels.yml"
                and "merge_group" not in job_id
            ):
                assert (
                    "github.event.pull_request.head.repo.full_name == github.repository"
                    in job_if
                ), loc
            for step in pool_steps:
                assert step.get("uses") == EXPECTED_POOL_SELECT, loc
                step_if = str(step.get("if") or "")
                assert "github.event_name != 'pull_request_target'" in step_if, loc
                assert (
                    "github.event.pull_request.head.repo.full_name == github.repository"
                    in step_if
                ), loc
                assert "vars.FORGE_POOL_MODE != 'hosted'" in step_if, loc
                inputs = _as_dict(step.get("with"))
                assert inputs.get("source") == "lease", loc
                assert inputs.get("labels") == "${{ vars.FORGE_POOL_LABELS }}", loc
                assert (
                    inputs.get("onboarded-labels") == "${{ vars.FORGE_POOL_LABELS }}"
                ), loc
                assert inputs.get("fallback") == "${{ vars.FORGE_POOL_LABELS }}", loc
                assert (
                    inputs.get("lease-class") == "${{ vars.FORGE_POOL_LEASE_CLASS }}"
                ), loc
                assert inputs.get("lease-job"), loc
    assert checked >= 25, f"expected >=25 Forge selector jobs, found {checked}"
