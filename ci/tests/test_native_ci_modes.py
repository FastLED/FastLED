"""The routine native smoke inventory must never silently become a full sweep."""

import io
import sys
from pathlib import Path

import yaml

from ci.native_ci import CPP_SMOKE, PY_SMOKE, main


ROOT = Path(__file__).resolve().parents[2]
WORKFLOWS = ROOT / ".github" / "workflows"


def workflow(name: str) -> dict:
    return yaml.load((WORKFLOWS / name).read_text(), Loader=yaml.BaseLoader)


def test_smoke_manifest_sources_exist_and_is_small() -> None:
    assert 1 <= len(CPP_SMOKE) <= 5
    # Preserve prior14 entries and the bounded owned-route factory contracts.
    # SDK acceptance remains explicitly opt-in; smoke uses pure unit controls.
    assert 1 <= len(PY_SMOKE) <= 15
    for target, source in CPP_SMOKE.items():
        assert target
        assert (ROOT / source).is_file(), target
    for source in PY_SMOKE:
        assert (ROOT / source).is_file(), source
    assert "fastled_core" in CPP_SMOKE
    assert "channel_driver_uart" in CPP_SMOKE
    assert "ci/tests/test_color_reference_corpus.py" in PY_SMOKE
    assert "ci/tests/test_software_spi_esp32_rv32_route.py" in PY_SMOKE
    assert "ci/tests/test_software_spi_esp32_rv32_native.py" in PY_SMOKE
    assert "ci/tests/test_software_spi_esp32_rv32_elf.py" in PY_SMOKE
    assert "ci/tests/test_software_spi_esp32_rv32_route_factory.py" in PY_SMOKE


def test_smoke_cli_emits_binary_lf_for_windows_bash_mapfile(monkeypatch) -> None:
    class WindowsTextStream:
        def __init__(self) -> None:
            self.buffer = io.BytesIO()

        def write(self, value: str) -> int:
            self.buffer.write(value.replace("\n", "\r\n").encode())
            return len(value)

    output = WindowsTextStream()
    monkeypatch.setattr(sys, "stdout", output)
    monkeypatch.setattr(sys, "argv", ["native_ci.py", "cpp"])
    assert main() == 0
    assert output.buffer.getvalue() == ("\n".join(CPP_SMOKE) + "\n").encode()


def test_full_label_retriggers_exact_sha_native_suites() -> None:
    for filename in (
        "unit_test_linux.yml",
        "unit_test_windows.yml",
        "example_test_linux.yml",
        "example_test_windows.yml",
    ):
        data = workflow(filename)
        assert {"labeled", "unlabeled", "synchronize"} <= set(
            data["on"]["pull_request"]["types"]
        )
    for filename in ("unit_test_linux.yml", "unit_test_windows.yml"):
        data = workflow(filename)
        assert "full-suite" in data["jobs"]["test"]["with"]
    windows_unit = workflow("unit_test_windows.yml")
    assert "ci-full" in windows_unit["jobs"]["test"]["with"]["full-suite"]
    assert "ci-full" in workflow("example_test_windows.yml")["jobs"]["test"]["if"]


def test_reusable_unit_template_has_distinct_full_and_smoke_paths() -> None:
    source = (WORKFLOWS / "template_unit_test.yml").read_text()
    assert "full-suite" in source
    assert "bash ci-native py" in source
    assert "bash ci-native cpp" in source
    assert "uv run test.py --py --clean" in source
    assert "./test --clang --no-parallel --unit" in source
    assert "github.event.pull_request.head.sha || github.sha" in source


def test_esp32s3_full_sweep_has_bounded_timeout_headroom() -> None:
    template = workflow("build_template.yml")
    esp32s3 = workflow("build_esp32s3.yml")
    assert (
        template["on"]["workflow_call"]["inputs"]["timeout-minutes"]["default"] == "45"
    )
    assert (
        template["jobs"]["build"]["timeout-minutes"] == "${{ inputs.timeout-minutes }}"
    )
    assert esp32s3["jobs"]["build"]["with"]["timeout-minutes"] == "60"


def test_ci_platforms_unit_test_opens_every_host_suite() -> None:
    # Full native unit (+ Linux Python) suites and host example suites on all
    # OSes, exactly where ci-full opens them -- and nowhere else.
    host = {
        "unit_test_linux.yml": ("test", "full-suite"),
        "unit_test_windows.yml": ("test", "full-suite"),
    }
    for name, (job, key) in host.items():
        assert "ci-platforms-unit-test" in workflow(name)["jobs"][job]["with"][key]
    for name in (
        "unit_test_macos.yml",
        "example_test_macos.yml",
        "example_test_windows.yml",
    ):
        jobs = workflow(name)["jobs"]
        assert all("ci-platforms-unit-test" in job["if"] for job in jobs.values()), name
