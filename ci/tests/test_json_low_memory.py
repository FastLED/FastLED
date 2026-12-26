"""Run the JSON test that needs the library built for the low-memory tier."""

import sys
from pathlib import Path

import pytest
from running_process import CompletedProcess, RunningProcess


# Shares the debug build folder with test_engine_worker_defaults.py.
@pytest.mark.serial
@pytest.mark.skipif(
    sys.platform != "linux", reason="isolated native variant gate runs on Linux"
)
def test_json_low_memory() -> None:
    result: CompletedProcess[str] = RunningProcess.run(
        ["bash", "test", "--unit", "json_low_memory", "--debug"],
        cwd=Path(__file__).resolve().parents[2],
        timeout=900,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
    )
    assert result.returncode == 0, result.stdout
