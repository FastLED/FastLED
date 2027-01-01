"""The AVR delay macros must accept unsigned timings (FastLED#5950).

Board builds use GCC 7.3, which lets a wrapped unsigned value through. Newer
compilers reject it as a narrowing template argument, and so does host clang.
"""

from pathlib import Path

import pytest
from running_process import CompletedProcess, RunningProcess

from ci.meson.native_launchers import resolve_host_cxx


AVR: Path = Path(__file__).resolve().parents[2] / "src" / "platforms" / "avr"
DRIVERS: list[Path] = [
    AVR / "clockless_avr.h",
    AVR / "attiny" / "clockless_blocking.h",
    AVR / "attiny" / "clockless_blocking_controller.h",
]

_HARNESS: str = """
int requested = -1;
template <int CYCLES> void _dc(unsigned char &) { requested = CYCLES; }
%s
static constexpr unsigned long SHORT = 6;
static constexpr unsigned long LONG = 20;
int main() {
    unsigned char loopvar = 0;
    DINTPIN(SHORT, 5 + 0, 2)
    if (requested != 0) return 1;  // 6 - 7 needs no delay
    DINTPIN(LONG, 5 + 0, 2)
    return requested == 13 ? 0 : 2;
}
"""


@pytest.mark.parametrize("driver", DRIVERS, ids=[path.name for path in DRIVERS])
def test_delay_shorter_than_the_overhead_compiles(tmp_path: Path, driver: Path) -> None:
    compiler: str | None = resolve_host_cxx()
    if compiler is None:
        pytest.fail("host clang++ required for the AVR delay macro check")
    macros: list[str] = [
        line
        for line in driver.read_text(encoding="utf-8").splitlines()
        if line.startswith("#define DINTPIN(")
    ]
    assert len(macros) == 1
    source: Path = tmp_path / "delay.cpp"
    source.write_text(_HARNESS % macros[0], encoding="utf-8")
    program: Path = tmp_path / "delay"
    for command in (
        [compiler, "-std=c++11", str(source), "-o", str(program)],
        [str(program)],
    ):
        result: CompletedProcess[str] = RunningProcess.run(
            command,
            timeout=60,
            check=False,
            capture_output=True,
            encoding="utf-8",
            errors="replace",
        )
        assert result.returncode == 0, result.stdout
