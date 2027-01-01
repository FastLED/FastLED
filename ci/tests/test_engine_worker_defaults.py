"""Compile the real worker-default code with valid and invalid build flags."""

from pathlib import Path

import pytest
from running_process import CompletedProcess, RunningProcess

from ci.meson.native_launchers import resolve_host_cxx


ROOT = Path(__file__).resolve().parents[2]

# The driver resolves every default through these functions.
_DRIVER_CHECK = """
#include "platforms/esp/32/drivers/lcd_spi/channel_driver_lcd_clockless.cpp.hpp"
namespace fl {
FL_STATIC_ASSERT(resolveLcdWorkerCore(Core::Auto) == Core::Core1, "default core");
FL_STATIC_ASSERT(resolveLcdWorkerPriority(Priority::Auto) == 12, "default priority");
FL_STATIC_ASSERT(resolveLcdWorkerCore(Core::Core0) == Core::Core0, "explicit core");
FL_STATIC_ASSERT(resolveLcdWorkerPriority(Priority::Low) == 1, "explicit priority");
}
"""


def _check_syntax(
    tmp_path: Path, source_text: str, definitions: list[str]
) -> CompletedProcess[str]:
    compiler: str | None = resolve_host_cxx()
    if compiler is None:
        pytest.fail("host clang++ required for worker-default validation")
    source: Path = tmp_path / "worker_defaults.cpp"
    source.write_text(source_text, encoding="utf-8")
    return RunningProcess.run(
        [
            compiler,
            "-std=c++11",
            "-fsyntax-only",
            "-DFASTLED_STUB_IMPL=1",
            *(f"-D{definition}" for definition in definitions),
            "-I",
            str(ROOT / "src"),
            str(source),
        ],
        timeout=60,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
    )


@pytest.mark.parametrize(
    "definition",
    [
        "FL_ENGINE_WORKER_CORE=256",
        "FL_ENGINE_WORKER_CORE=2",
        "FL_ENGINE_WORKER_CORE=-4",
        "FL_ENGINE_WORKER_CORE=18446744073709551613ULL",
        "FL_ENGINE_WORKER_CORE=-3.5",
        "FL_ENGINE_WORKER_CORE=fl::Priority::Auto",
        "FL_ENGINE_WORKER_PRIORITY=256",
        "FL_ENGINE_WORKER_PRIORITY=4",
        "FL_ENGINE_WORKER_PRIORITY=-1",
        "FL_ENGINE_WORKER_PRIORITY=2.5",
        "FL_ENGINE_WORKER_PRIORITY=fl::Core::Core0",
    ],
)
def test_invalid_worker_default_rejected(tmp_path: Path, definition: str) -> None:
    result = _check_syntax(
        tmp_path, '#include "fl/channels/engine_worker_defaults.h"\n', [definition]
    )
    assert result.returncode != 0
    assert f"{definition.split('=', 1)[0]} must be a valid fl::" in result.stdout


def test_worker_defaults_reach_the_lcd_driver(tmp_path: Path) -> None:
    definitions = [
        "FL_ENGINE_WORKER_CORE=fl::Core::Core1",
        "FL_ENGINE_WORKER_PRIORITY=fl::Priority::Medium",
    ]
    result = _check_syntax(tmp_path, _DRIVER_CHECK, definitions)
    assert result.returncode == 0, result.stdout


def test_the_lcd_driver_check_detects_missing_defaults(tmp_path: Path) -> None:
    result = _check_syntax(tmp_path, _DRIVER_CHECK, [])
    assert result.returncode != 0
    assert "default core" in result.stdout
    assert "default priority" in result.stdout
