"""CH32V003 must take the WCH branch, never the AVR one (FastLED #3755).

``platforms.h`` used to end in a bare ``#else`` that included the AVR headers, so
a RISC-V part FastLED did not know silently compiled down the AVR path. These run
the host preprocessor over the real headers with the ``-D`` flags fbuild's board
manifests supply, so they need no RISC-V toolchain.
"""

import shutil
from pathlib import Path
from typing import cast

import pytest
from running_process import RunningProcess

from ci.boards import CH32V003


REPO_ROOT = Path(__file__).resolve().parents[2]
SRC = REPO_ROOT / "src"

# "build.extra_flags" of fbuild's genericCH32V*.json board manifests.
CH32V003_FLAGS = {
    "genericCH32V003F4P6": ["CH32V003F4", "CH32V00X", "CH32V00x", "CH32V003"],
    "genericCH32V003A4M6": ["CH32V003A4", "CH32V00X", "CH32V00x", "CH32V003"],
    "genericCH32V003J4M6": ["CH32V003J4", "CH32V00X", "CH32V00x", "CH32V003"],
}
CH32V006_FLAGS = ["CH32V006K8", "CH32VM00X", "CH32VM00x", "CH32V006"]


def _wch_macros(defines: list[str]) -> set[str]:
    compiler = next(
        (c for c in map(shutil.which, ("clang++", "g++", "clang", "gcc")) if c), None
    )
    if compiler is None:
        pytest.skip("no host C++ compiler")
    result = RunningProcess.run(
        [
            compiler,
            "-dM",
            "-E",
            "-x",
            "c++",
            f"-I{SRC}",
            *(f"-D{d}" for d in defines),
            "-",
        ],
        input='#include "platforms/wch/is_ch32.h"\n',
        capture_output=True,
        text=True,
        encoding="utf-8",
        errors="replace",
        timeout=60,
    )
    output = f"{cast(object, result.stdout)}{cast(object, result.stderr)}"
    assert result.returncode == 0, output
    # An empty dump would make the "not detected" cases pass for no reason.
    assert "#define __cplusplus" in output
    return {
        line.split()[1]
        for line in output.splitlines()
        if line.startswith("#define FL_IS_WCH")
    }


@pytest.mark.parametrize("board", sorted(CH32V003_FLAGS))
def test_ch32v003_manifests_are_detected(board: str) -> None:
    assert _wch_macros(CH32V003_FLAGS[board]) == {
        "FL_IS_WCH",
        "FL_IS_WCH_CH32V00X",
        "FL_IS_WCH_CH32V003",
    }


def test_other_wch_series_and_hosts_are_not_detected() -> None:
    # CH32V006 has different vendor headers and pins; it needs its own port.
    assert _wch_macros(CH32V006_FLAGS) == set()
    assert _wch_macros([]) == set()


@pytest.mark.parametrize("header", ["platforms.h", "led_sysdefs.h"])
def test_unknown_platform_is_an_error_not_avr(header: str) -> None:
    text = (SRC / header).read_text(encoding="utf-8")
    dispatch = text[: text.index("#error")]
    fallback = dispatch.rsplit("#else", 1)[1]
    assert "#include" not in fallback
    avr = dispatch.index('"platforms/avr/')
    assert dispatch.index("defined(FL_IS_WCH)") < avr
    assert "defined(__AVR__)" in dispatch[dispatch.rindex("#elif", 0, avr) : avr]


def test_board_matches_the_tiny_memory_tier() -> None:
    assert CH32V003.memory_class == "tiny"
    macros = (SRC / "fl" / "system" / "sketch_macros.h").read_text(encoding="utf-8")
    tiny = macros[macros.index("Tier 1") : macros.index("Tier 3")]
    assert "defined(FL_IS_WCH_CH32V003)" in tiny
