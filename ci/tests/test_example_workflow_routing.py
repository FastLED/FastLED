"""Keep the live example smoke gate separate from the full nightly sweep."""

import json
import re
import shutil
from pathlib import Path
from typing import cast

import pytest
import yaml
from running_process import RunningProcess


try:
    import tomllib
except ModuleNotFoundError:  # Python 3.10
    import tomli as tomllib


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

    caller = (WORKFLOWS / "example_test_macos.yml").read_text(encoding="utf-8")
    assert "example-group: CompileTests" in caller
    assert "pull_request:" in caller
    # Linux runs the gate in the unit test job, on the library built there.
    unit = (WORKFLOWS / "template_unit_test.yml").read_text(encoding="utf-8")
    assert "--examples --example-group CompileTests" in unit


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
            health_steps = [s for s in steps if s.get("id") == "health"]
            assert len(health_steps) == 1, f"{loc}: missing Signal health probe step"
            health_run = str(health_steps[0].get("run") or "")
            assert "https://signal.forge-ci.com/v1/pool" in health_run, loc
            assert 'IN("drain", "drained", "draining")' in health_run, loc
            assert "$e.stale == false" in health_run, loc
            assert "$e.age_s <= $max_age" in health_run, loc
            assert "compact_pool=" in health_run, loc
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
                assert (
                    inputs.get("fallback")
                    == "${{ steps.health.outputs.fallback || vars.FORGE_POOL_LABELS }}"
                ), loc
                assert (
                    inputs.get("lease-class") == "${{ vars.FORGE_POOL_LEASE_CLASS }}"
                ), loc
                assert inputs.get("lease-job"), loc
    assert checked >= 26, f"expected >=26 Forge selector jobs, found {checked}"


def test_forge_health_probe_jq_semantics() -> None:
    """Verify the inline Signal /v1/pool jq filter overflows to hosted only on
    definitive Dell outage/drain and preserves Forge-CI-first otherwise."""
    jq_bin = shutil.which("jq")
    if jq_bin is None:
        pytest.skip("jq not installed")

    unit_text = (WORKFLOWS / "unit_test_linux.yml").read_text(encoding="utf-8")
    unit_doc = _as_dict(cast(object, yaml.load(unit_text, Loader=yaml.BaseLoader)))
    reserve_job = _as_dict(_as_dict(unit_doc.get("jobs")).get("reserve-runner"))
    health_step = next(
        s
        for s in (_as_dict(x) for x in _as_list(reserve_job.get("steps")))
        if s.get("id") == "health"
    )
    run_script = str(health_step.get("run") or "")
    match = re.search(
        r"jq -e --arg org \"\$FORGE_ORG\" --argjson wanted \"\$FORGE_POOL_LABELS\" '\n(.*?)\n'",
        run_script,
        re.DOTALL,
    )
    assert match is not None, "could not extract jq filter from health step"
    jq_filter = match.group(1)

    wanted = '["self-hosted","forge-pool","ubuntu-2404"]'
    base_labels = ["self-hosted", "forge-pool", "ubuntu-2404", "linux", "x64"]

    def should_overflow(payload: dict[str, object]) -> bool:
        proc = RunningProcess.run(
            [
                jq_bin,
                "-e",
                "--arg",
                "org",
                "FastLED",
                "--argjson",
                "wanted",
                wanted,
                jq_filter,
            ],
            input=json.dumps(payload),
            capture_output=True,
            encoding="utf-8",
            timeout=10,
            check=False,
        )
        return proc.returncode == 0

    def wrap(
        hosts: object,
        *,
        state: str = "ok",
        stale: object = False,
        age_s: object = 5.0,
        max_age_s: object = 30,
        include_stale: bool = True,
    ) -> dict[str, object]:
        org_entry: dict[str, object] = {
            "state": state,
            "age_s": age_s,
            "dispatcher": {"state": "ok", "hosts": hosts},
        }
        if include_stale:
            org_entry["stale"] = stale
        return {
            "schema": "forge-ci.pool-status",
            "version": 1,
            "max_age_s": max_age_s,
            "orgs": {"FastLED": org_entry},
        }

    # Healthy undrained host -> stay on Forge CI
    assert not should_overflow(
        wrap([{"labels": base_labels, "age_s": 12.0, "hold": None}])
    )
    # Mixed: one drained + one healthy -> stay on Forge CI
    assert not should_overflow(
        wrap(
            [
                {"labels": base_labels, "age_s": 10, "hold": {"reason": "drain"}},
                {"labels": base_labels, "age_s": 15, "hold": None},
            ]
        )
    )
    # All hosts drained / draining -> overflow to hosted
    assert should_overflow(
        wrap(
            [
                {"labels": base_labels, "age_s": 10, "hold": {"reason": "draining"}},
                {"labels": base_labels, "age_s": 12, "hold": {"reason": "DRAINED"}},
            ]
        )
    )
    # Zero hosts -> overflow to hosted
    assert should_overflow(wrap([]))
    # All hosts stale (>180s) -> overflow to hosted
    assert should_overflow(wrap([{"labels": base_labels, "age_s": 250, "hold": None}]))
    # No host carries ubuntu-2404 -> overflow to hosted
    assert should_overflow(
        wrap([{"labels": ["self-hosted", "forge-pool"], "age_s": 5, "hold": None}])
    )
    # Unknown / error / stale / old-age / non-boolean stale / malformed -> stay Forge-CI first
    assert not should_overflow(wrap([], state="error"))
    assert not should_overflow(wrap([], stale=True))
    assert not should_overflow(wrap([], stale="true"))
    assert not should_overflow(wrap([], include_stale=False))
    assert not should_overflow(wrap([], age_s=3600, max_age_s=30))
    assert not should_overflow(wrap([], age_s=15, max_age_s=10))
    assert not should_overflow(wrap([{"labels": "not-a-list", "age_s": 5}]))


def test_ci_labels_admin_jobs_and_memory_report_routing() -> None:
    ci_labels = _as_dict(
        cast(
            object,
            yaml.load(
                (WORKFLOWS / "ci-labels.yml").read_text(encoding="utf-8"),
                Loader=yaml.BaseLoader,
            ),
        )
    )
    ci_jobs = _as_dict(ci_labels.get("jobs"))
    for job_id in ("consume-ci-full", "ci-summary"):
        job = _as_dict(ci_jobs.get(job_id))
        runs_on = str(job.get("runs-on") or "")
        assert "vars.FORGE_QUICK_LABELS" in runs_on, job_id
        assert (
            "github.event.pull_request.head.repo.full_name == github.repository"
            in runs_on
        ), job_id
        assert int(str(job.get("timeout-minutes") or "99")) <= 2, job_id

    memory_report = _as_dict(
        cast(
            object,
            yaml.load(
                (WORKFLOWS / "memory_report.yml").read_text(encoding="utf-8"),
                Loader=yaml.BaseLoader,
            ),
        )
    )
    measure = _as_dict(_as_dict(memory_report.get("jobs")).get("measure"))
    assert measure.get("uses") == "./.github/workflows/memory_report_measure.yml"


def test_board_cache_restore_is_scoped_to_artifact_inputs() -> None:
    template = (WORKFLOWS / "build_template.yml").read_text(encoding="utf-8")
    # fbuild's partial restore keys retain cache-version but drop cache-key-extra.
    version = re.search(r"^ +cache-version: (.+)$", template, re.MULTILINE)
    assert version is not None
    assert "hashFiles(" in version[1]
    for source in ("ci/boards.py", "platformio.ini", "library.json", "pyproject.toml"):
        assert f"'{source}'" in version[1]
    assert "cache-key-extra: ${{ steps.fbuild_board.outputs.name }}" in template


def test_board_jobs_leave_cached_installs_to_fbuild() -> None:
    template = (WORKFLOWS / "build_template.yml").read_text(encoding="utf-8")
    assert "/fbuild-cache/toolchains" not in template
    assert "/fbuild-cache/platforms" not in template


@pytest.mark.parametrize("suite", ["unit", "example"])
def test_self_hosted_native_jobs_isolate_uv_before_setup(suite: str) -> None:
    workflow = (WORKFLOWS / f"template_{suite}_test.yml").read_text(encoding="utf-8")
    data = _as_dict(cast(object, yaml.load(workflow, Loader=yaml.BaseLoader)))
    job = _as_dict(_as_dict(data["jobs"])["build"])
    steps = [_as_dict(step) for step in _as_list(job["steps"])]
    setup = next(
        i
        for i, step in enumerate(steps)
        if "astral-sh/setup-uv@" in str(step.get("uses"))
    )
    assert any(
        step.get("if") == "runner.environment == 'self-hosted'"
        and 'echo "UV_CACHE_DIR=$RUNNER_TEMP/uv-cache" >> "$GITHUB_ENV"'
        in str(step.get("run"))
        for step in steps[:setup]
    )
    # Never import potentially incomplete archives from the shared cache.
    assert _as_dict(steps[setup]["with"])["enable-cache"] == (
        "${{ runner.environment != 'self-hosted' }}"
    )


PRIVATE_UV_CACHE = {
    'echo "UV_CACHE_DIR=$RUNNER_TEMP/uv-cache" >> "$GITHUB_ENV"',
    'echo "UV_CACHE_DIR=$(dirname "$GITHUB_WORKSPACE")/uv-cache" >> "$GITHUB_ENV"',
}
# setup-uv's default, "auto", restores only on GitHub-hosted runners.
UV_RESTORE_OFF = {
    "auto",
    "false",
    "${{ runner.environment != 'self-hosted' }}",
}


def test_mp3_audit_keeps_its_cross_compilers_until_it_has_measured() -> None:
    # The audit runs the compilers itself, long after the builds that fetched
    # them, and fbuild's background GC may evict a package that looks idle.
    workflow = (WORKFLOWS / "mp3_cpu_audit.yml").read_text(encoding="utf-8")
    data = _as_dict(cast(object, yaml.load(workflow, Loader=yaml.BaseLoader)))
    job = _as_dict(_as_dict(data["jobs"])["audit"])
    assert _as_dict(job["env"])["FBUILD_DISABLE_BACKGROUND_GC"] == "1"


def test_uv_sync_retries_transient_downloads() -> None:
    # macOS exhausted uv's default three retries on an HTTP/2 refused stream.
    checked: set[str] = set()
    for path in WORKFLOWS.glob("*.y*ml"):
        text = path.read_text(encoding="utf-8")
        if "uv sync" not in text:
            continue
        data = _as_dict(cast(object, yaml.load(text, Loader=yaml.BaseLoader)))
        for job in _as_dict(data["jobs"]).values():
            for raw in _as_list(_as_dict(job).get("steps")):
                step = _as_dict(raw)
                if re.search(r"(?m)^\s*uv sync\b", str(step.get("run", ""))):
                    env = _as_dict(step.get("env"))
                    assert env.get("UV_HTTP_RETRIES") == "5", path.name
                    checked.add(path.name)
    assert {"template_example_test.yml", "template_unit_test.yml"} <= checked


def test_every_self_hosted_job_uses_a_private_uv_cache() -> None:
    # The runners' UV_CACHE_DIR is one directory per host, shared by all jobs.
    # Restores and prunes by one job leave others with missing files, such as
    # `No module named 'packaging.utils'` while building fpvgcc.
    checked: list[str] = []
    for path in sorted(WORKFLOWS.glob("*.yml")):
        data = _as_dict(
            cast(object, yaml.load(path.read_text("utf-8"), Loader=yaml.BaseLoader))
        )
        for name, raw in _as_dict(data["jobs"]).items():
            job = _as_dict(raw)
            runs_on = str(job.get("runs-on", ""))
            if "${{" not in runs_on and "self-hosted" not in runs_on:
                continue  # always GitHub-hosted, or a reusable-workflow call
            steps = [_as_dict(step) for step in _as_list(job["steps"])]
            for i, step in enumerate(steps):
                if "astral-sh/setup-uv@" not in str(step.get("uses")):
                    continue
                where = f"{path.name}:{name}"
                isolated = [
                    k
                    for k, earlier in enumerate(steps[:i])
                    if earlier.get("if") == "runner.environment == 'self-hosted'"
                    and str(earlier.get("run")).strip() in PRIVATE_UV_CACHE
                ]
                assert isolated, f"{where} uses the shared uv cache"
                if "failure()" in str(step.get("if")):
                    # A failed step skips everything after it, isolation too.
                    assert all(
                        "actions/checkout@" in str(before.get("uses"))
                        for before in steps[: isolated[0]]
                    ), f"{where} may skip isolation, then set up uv"
                options = _as_dict(step.get("with", {}))
                assert options.get("enable-cache", "auto") in UV_RESTORE_OFF, (
                    f"{where} restores a uv cache on self-hosted runners"
                )
                checked.append(where)
    assert "memory_report_measure.yml:measure" in checked
    assert "build_template.yml:build" in checked


@pytest.mark.parametrize(
    "name",
    [
        "build_template",
        "build_clone_and_compile",
        "build_esp_extra_libs",
        "mp3_cpu_audit",
    ],
)
def test_fbuild_setup_restores_only_exact_wheel_installs(name: str) -> None:
    manifest = (ROOT / "pyproject.toml").read_text(encoding="utf-8")
    floor = re.search(r'"fbuild>=(\d+\.\d+\.\d+)"', manifest)
    assert floor is not None
    workflow = (WORKFLOWS / f"{name}.yml").read_text(encoding="utf-8")
    data = _as_dict(cast(object, yaml.load(workflow, Loader=yaml.BaseLoader)))
    installs = [
        _as_dict(step["with"])
        for job in _as_dict(data["jobs"]).values()
        for item in _as_list(_as_dict(job).get("steps", []))
        if str((step := _as_dict(item)).get("uses")).startswith(
            "FastLED/fbuild/.github/actions/setup@"
        )
    ]
    assert len(installs) == 1
    setup = installs[0]
    # latest always reinstalls. A variable suffix also forces pip --upgrade
    # after a prefix match because setup drops that suffix on restore.
    version = setup["fbuild-version"]
    if version == "${{ inputs.fbuild_version }}":
        call = _as_dict(_as_dict(data["on"])["workflow_call"])
        version = _as_dict(_as_dict(call["inputs"])["fbuild_version"])["default"]
        assert setup["cache"] == "${{ inputs.fbuild_version != 'latest' }}"
    assert version == floor[1]
    assert not setup.get("install-cache-key-extra")
    # The action also drops cache-key-extra when restoring build artifacts.
    prefix = str(setup.get("cache-version", ""))
    assert "hashFiles(" in prefix and "'pyproject.toml'" in prefix
    assert "hashFiles(" not in str(setup.get("cache-key-extra", ""))

    policy = _as_dict(
        cast(object, tomllib.loads((ROOT / "ci.toml").read_text(encoding="utf-8")))
    )
    families = _as_dict(_as_dict(policy["cache"])["family"])
    build_prefix = _as_dict(families["fbuild"])["prefix"]
    assert isinstance(build_prefix, str)
    for namespace in ("v1-", "v2-", prefix):
        assert f"fbuild-{namespace}".startswith(build_prefix)
    assert not "fbuild-install-".startswith(build_prefix)
