"""The ESP32 boot-banner opt-in must keep the vendor printers out of the link (#2886)."""

import shutil
import sys
from pathlib import Path

import pytest
from running_process import RunningProcess


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "src/extras/suppress_arduino_chip_debug_report.cpp.hpp"
MARKER = b"VENDOR_CHIP_REPORT"

# Mirrors the core archive: main.cpp calls the printers behind a weak hook.
CORE_MAIN = """
void printBeforeSetupInfo(void);
void printAfterSetupInfo(void);
__attribute__((weak)) bool shouldPrintChipDebugReport(void) { return false; }
int main() {
    if (shouldPrintChipDebugReport()) {
        printBeforeSetupInfo();
        printAfterSetupInfo();
    }
    return 0;
}
"""
CORE_REPORT = """
#include <cstdio>
void printBeforeSetupInfo(void) { std::puts("VENDOR_CHIP_REPORT before"); }
void printAfterSetupInfo(void) { std::puts("VENDOR_CHIP_REPORT after"); }
"""


def _run(cmd: list[str]) -> None:
    RunningProcess.run(cmd, encoding="utf-8", errors="replace", check=True, timeout=60)


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="ELF link order")
@pytest.mark.parametrize(
    ("suppress", "core_first", "vendor_linked"),
    [
        pytest.param(False, False, True, id="default"),
        pytest.param(True, False, False, id="suppressed"),
        pytest.param(True, True, True, id="core-first-still-links"),
    ],
)
def test_vendor_printers_are_not_linked(
    tmp_path: Path, suppress: bool, core_first: bool, vendor_linked: bool
) -> None:
    compiler = shutil.which("g++") or shutil.which("clang++")
    archiver = shutil.which("ar")
    if compiler is None or archiver is None:
        pytest.skip("host C++ toolchain unavailable")

    (tmp_path / "main.cpp").write_text(CORE_MAIN, encoding="utf-8")
    (tmp_path / "report.cpp").write_text(CORE_REPORT, encoding="utf-8")
    is_esp = tmp_path / "platforms/esp/is_esp.h"
    is_esp.parent.mkdir(parents=True)
    is_esp.write_text("#define FL_IS_ESP32\n", encoding="utf-8")
    flag = "#define FASTLED_SUPPRESS_ARDUINO_CHIP_DEBUG_REPORT 1\n" if suppress else ""
    (tmp_path / "lib.cpp").write_text(
        f'{flag}#include "{SOURCE.as_posix()}"\n', encoding="utf-8"
    )
    for name in ("main", "report", "lib"):
        _run(
            [compiler, "-std=c++17", "-Os", "-ffunction-sections",
             "-I", str(tmp_path), "-I", str(ROOT / "src"),
             "-c", str(tmp_path / f"{name}.cpp"), "-o", str(tmp_path / f"{name}.o")]
        )  # fmt: skip
    core = tmp_path / "core.a"
    _run(
        [
            archiver,
            "rcs",
            str(core),
            str(tmp_path / "main.o"),
            str(tmp_path / "report.o"),
        ]
    )
    lib = tmp_path / "lib.o"
    exe = tmp_path / "sketch"
    inputs = [str(core), str(lib)] if core_first else [str(lib), str(core)]
    _run([compiler, "-Wl,-u,main", *inputs, "-o", str(exe)])

    assert (MARKER in exe.read_bytes()) is vendor_linked
