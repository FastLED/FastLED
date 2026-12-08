"""Keep the live example smoke gate separate from the full nightly sweep."""

from pathlib import Path


ROOT = Path(__file__).resolve().parents[2]
WORKFLOWS = ROOT / ".github" / "workflows"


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
