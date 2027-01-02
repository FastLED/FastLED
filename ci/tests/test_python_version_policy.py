"""Regression coverage for the fbuild Python ABI baseline."""

import re
from pathlib import Path


try:
    import tomllib
except ModuleNotFoundError:  # Python 3.10
    import tomli as tomllib


ROOT = Path(__file__).resolve().parents[2]

FIXED_PYTHON_WORKFLOWS = (
    ".github/workflows/avr8js_docker_template.yml",
    ".github/workflows/build_clone_and_compile.yml",
    ".github/workflows/build_esp_extra_libs.yml",
    ".github/workflows/build_linux.yml",
    ".github/workflows/build_template.yml",
    ".github/workflows/build_template_binary_size.yml",
    ".github/workflows/build_wasm.yml",
    ".github/workflows/build_wasm_compilers.yml",
    ".github/workflows/header-perf.yml",
    ".github/workflows/iwyu.yml",
    ".github/workflows/mp3_conformance.yml",
    ".github/workflows/mp3_cpu_audit.yml",
    ".github/workflows/mp3_memory_audit.yml",
    ".github/workflows/project_automation.yml",
    ".github/workflows/project_drift_sync.yml",
    ".github/workflows/qemu_template.yml",
    ".github/workflows/template_example_test.yml",
    ".github/workflows/template_unit_test.yml",
)


def test_fbuild_locking_uses_the_py310_abi_baseline() -> None:
    """FastLED must resolve fbuild against its public abi3-py310 API floor."""
    with (ROOT / "pyproject.toml").open("rb") as manifest_file:
        manifest = tomllib.load(manifest_file)

    assert manifest["project"]["requires-python"] == ">=3.10"
    assert manifest["tool"]["pyright"]["pythonVersion"] == "3.10"
    assert all(
        environment["pythonVersion"] == "3.10"
        for environment in manifest["tool"]["pyright"]["executionEnvironments"]
    )

    for workflow in FIXED_PYTHON_WORKFLOWS:
        contents = (ROOT / workflow).read_text(encoding="utf-8")
        pinned_versions = re.findall(
            r"(?:python-version:\s*[\x27\"]|echo \"|echo \'\')(3\.\d+)",
            contents,
        )
        assert pinned_versions, f"{workflow} must pin a Python version"
        assert set(pinned_versions) == {"3.10"}, (
            f"{workflow} must only pin the Python 3.10 ABI baseline"
        )


def test_board_builds_create_the_venv_before_compile() -> None:
    """Without one, ./compile runs ./install and its Meson and Node.js setup."""
    compile_script = (ROOT / "compile").read_text(encoding="utf-8")
    assert "if [ ! -d .venv ]; then\n    ./install\n" in compile_script
    template = ROOT / ".github" / "workflows" / "build_template.yml"
    steps = template.read_text(encoding="utf-8")
    assert steps.index("run: uv sync") < steps.index("./compile --no-interactive")
