"""Frame dumper tests, including tiny host sketches when FlowRing is built."""

from __future__ import annotations

import argparse
import importlib.util
import json
import os
import struct
import sys
import zlib
from pathlib import Path
from typing import Protocol, cast

import pytest
from running_process import CompletedProcess, RunningProcess


REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / ".agents" / "skills" / "sketch-editing" / "scripts" / "frame_dump.py"


class _FrameDump(Protocol):
    LIBRARY: str
    WRAPPER: str
    DRIVER: str

    def check_library(self, sketch: str, library: Path) -> None: ...
    def run_mode(
        self,
        program: Path,
        index: int,
        name: str,
        fps: float,
        warmup: int,
        frames: int,
        work: Path,
    ) -> tuple[int, bytes]: ...

    def parse_mode(self, text: str) -> tuple[str, str]: ...
    def compile_command(self, sketch: str) -> tuple[list[str], Path]: ...
    def write_png(self, path: Path, rows: list[bytes], width: int) -> None: ...
    def png_name(self, mode: str) -> str: ...
    def main(self, argv: list[str]) -> int | None: ...


def _load() -> _FrameDump:
    spec = importlib.util.spec_from_file_location("sketch_frame_dump", SCRIPT)
    assert spec is not None and spec.loader is not None
    module = importlib.util.module_from_spec(spec)
    sys.modules["sketch_frame_dump"] = module
    spec.loader.exec_module(module)
    return cast(_FrameDump, module)


def test_mode_splits_at_the_first_equals_sign() -> None:
    module = _load()
    assert module.parse_mode("Calm=speed = 0.5f;") == ("Calm", "speed = 0.5f;")
    for bad in ("Calm", "=x();"):
        with pytest.raises(argparse.ArgumentTypeError):
            module.parse_mode(bad)


def test_compile_command_drops_outputs_and_the_host_pch(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    module = _load()
    command = (
        "clang++ -Isrc -O0 -Werror -Werror=switch -DEXAMPLE_DLL_MODE "
        "'-DEXAMPLE_INO_PATH=\"examples/Demo/Demo.ino\"' -include-pch a.pch "
        "-fpch-validate-input-files-content -MD -MQ x.o -MF x.d -o x.o -c w.cpp"
    )
    entry = {
        "file": f"../../tests/shared/{module.WRAPPER}",
        "directory": str(tmp_path),
        "command": command,
    }
    (tmp_path / "compile_commands.json").write_text(json.dumps([entry]))
    monkeypatch.setattr(module, "BUILD", tmp_path)

    args, directory = module.compile_command("Demo")
    assert args == [
        "clang++",
        "-Isrc",
        '-DEXAMPLE_INO_PATH="examples/Demo/Demo.ino"',
        "-O2",
        "-w",
    ]
    assert directory == tmp_path
    with pytest.raises(SystemExit, match="bash test --examples Other --full"):
        module.compile_command("Other")


def test_png_holds_one_row_per_frame(tmp_path: Path) -> None:
    module = _load()
    rows = [bytes([255, 0, 0, 0, 0, 255]), bytes(6), bytes([9] * 6)]
    path = tmp_path / "flow.png"
    module.write_png(path, rows, 2)
    data = path.read_bytes()
    assert data.startswith(b"\x89PNG\r\n\x1a\n")
    assert struct.unpack(">II", data[16:24]) == (2, 3)
    start = data.index(b"IDAT")
    (size,) = struct.unpack(">I", data[start - 4 : start])
    pixels = zlib.decompress(data[start + 4 : start + 4 + size])
    assert pixels == b"".join(b"\0" + row for row in rows)


def test_modes_that_share_a_png_name_are_rejected(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    module = _load()
    assert module.png_name("Calm with sound") == "Calm_with_sound.png"
    with pytest.raises(SystemExit):
        module.main(
            ["Demo", str(tmp_path / "x.bin"), "--mode", "A-B=", "--mode", "A B="]
        )
    assert "same PNG" in capsys.readouterr().err


class _HostDriver(Protocol):
    def __call__(self, code: str, mode: str = "") -> Path: ...


@pytest.fixture
def host_driver(tmp_path: Path) -> _HostDriver:
    """Compile tiny sketches outside examples against the existing host library."""
    module = _load()
    library = REPO / ".build/meson-quick/ci/meson/native" / module.LIBRARY
    if not library.exists():
        pytest.skip("build FlowRing with bash test --examples FlowRing --full first")

    def build(code: str, mode: str = "") -> Path:
        sketch = tmp_path / "probe.h"
        sketch.write_text('#include "FastLED.h"\n' + code)
        driver = tmp_path / "driver.cpp"
        driver.write_text(
            module.DRIVER.replace("@CASES@", "case 0: {" + mode + "} break;")
        )
        args, directory = module.compile_command("FlowRing")
        args = [a for a in args if not a.startswith("-DEXAMPLE_INO_PATH=")]
        program = tmp_path / "probe"
        result: CompletedProcess[str] = RunningProcess.run(
            args
            + [
                f'-DEXAMPLE_INO_PATH="{sketch}"',
                str(driver),
                str(library),
                f"-Wl,-rpath,{library.parent}",
                "-o",
                str(program),
            ],
            cwd=directory,
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            timeout=60,
        )
        assert result.returncode == 0, result.stdout
        return program

    return build


def test_parallel_wire_time(host_driver: _HostDriver, tmp_path: Path) -> None:
    program = host_driver("""
CRGB a[100], b[100];
void setup() { FastLED.addLeds<WS2812, 2>(a, 100); FastLED.addLeds<WS2812, 3>(b, 100); }
void loop() { a[0].r++; FastLED.show(); a[0].r++; FastLED.show(); }
""")
    _, data = _load().run_mode(program, 0, "parallel", 200, 0, 2, tmp_path)
    assert data[0] == 2  # 3.3 ms shows, sampled at 5 ms


def test_mode_show_does_not_consume_warmup(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    program = host_driver(
        """
CRGB a[1];
void setup() { FastLED.addLeds<WS2812, 2>(a, 1); }
void loop() { a[0] = CRGB(7, 0, 0); FastLED.show(); }
""",
        "a[0] = CRGB(99, 0, 0); FastLED.show();",
    )
    _, data = _load().run_mode(program, 0, "mode", 60, 2, 2, tmp_path)
    assert data == bytes([7, 0, 0]) * 2


@pytest.mark.parametrize("start", ["", "frame_dump::gNowMs = 4294967.0;"])
def test_setup_shows_and_refresh_spins_finish(
    host_driver: _HostDriver,
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    start: str,
) -> None:
    module = _load()
    monkeypatch.setattr(module, "TIMEOUT_S", 2)
    program = host_driver(
        """
CRGB a[1];
void setup() { FastLED.addLeds<WS2812, 2>(a, 1); FastLED.setMaxRefreshRate(10, false); FastLED.show(); FastLED.show(); }
void loop() { CMinWait<300> wait; wait.mark(); wait.wait(); FastLED.show(); FastLED.show(); }
""",
        start,
    )
    assert module.run_mode(program, 0, "setup", 60, 0, 2, tmp_path)[0] == 1


def test_full_strip_colours_are_recorded(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    """A flash, a blackout and the untouched LED buffer all reach the dump."""
    program = host_driver("""
CRGB a[1]; int n = 0;
void setup() {
    FastLED.addLeds<WS2812, 2>(a, 1);
    FastLED.clear(true);
    FastLED.show();
}
void loop() {
    a[0] = CRGB::Blue;
    if (n % 3 == 0) FastLED.showColor(CRGB::Red);
    if (n % 3 == 1) FastLED.show();
    if (n % 3 == 2) FastLED.clear(true);
    ++n;
}
""")
    _, data = _load().run_mode(program, 0, "flash", 60, 0, 9, tmp_path)
    shown = {data[i : i + 3] for i in range(0, len(data), 3)}
    assert shown == {b"\xff\0\0", b"\0\0\xff", b"\0\0\0"}


def test_show_color_keeps_the_led_buffer(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    program = host_driver("""
CRGB a[1] = {CRGB::Blue}; int n = 0;
void setup() { FastLED.addLeds<WS2812, 2>(a, 1); }
void loop() {
    if (n++ % 2) FastLED.show();
    else FastLED.showColor(CRGB::Red);
}
""")
    _, data = _load().run_mode(program, 0, "keep", 60, 0, 6, tmp_path)
    shown = {data[i : i + 3] for i in range(0, len(data), 3)}
    assert shown - {b"\0\0\0"} == {b"\xff\0\0", b"\0\0\xff"}


def test_show_color_restores_a_shared_buffer(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    program = host_driver("""
CRGB a[1] = {CRGB::Blue}; int n = 0;
void setup() {
    FastLED.addLeds<WS2812, 2>(a, 1);
    FastLED.addLeds<WS2812, 3>(a, 1);
}
void loop() {
    if (n++ % 2) FastLED.show();
    else FastLED.showColor(CRGB::Red);
}
""")
    _, data = _load().run_mode(program, 0, "shared", 60, 0, 6, tmp_path)
    assert b"\0\0\xff" * 2 in {data[i : i + 6] for i in range(0, len(data), 6)}


def test_disabled_controller_keeps_its_colours(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    program = host_driver("""
CRGB a[1], b[1];
void setup() {
    FastLED.addLeds<WS2812, 2>(a, 1);
    FastLED.addLeds<WS2812, 3>(b, 1);
    b[0] = CRGB::Blue;
    FastLED.show();
    FastLED[1].setEnabled(false);
}
void loop() { a[0] = b[0] = CRGB::Red; FastLED.show(); }
""")
    _, data = _load().run_mode(program, 0, "disabled", 60, 0, 6, tmp_path)
    assert data[-6:] == b"\xff\0\0" + b"\0\0\xff"


def test_a_busy_wait_keeps_the_colour_it_showed(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    """Red is held for 100 ms on millis(), then blue is shown."""
    program = host_driver("""
CRGB a[1];
void hold(CRGB c) {
    a[0] = c;
    FastLED.show();
    const fl::u32 start = millis();
    while (millis() - start < 100) {}
}
void setup() { FastLED.addLeds<WS2812, 2>(a, 1); }
void loop() { hold(CRGB::Red); hold(CRGB::Blue); }
""")
    _, data = _load().run_mode(program, 0, "wait", 100, 0, 60, tmp_path)
    rows = [data[i : i + 3] for i in range(0, len(data), 3)]
    assert 25 <= rows.count(b"\xff\0\0") <= 35
    assert 25 <= rows.count(b"\0\0\xff") <= 35


def test_end_frame_listener_changes_come_after_the_frame(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    """A listener paints blue after each send; the strip showed red and green."""
    program = host_driver("""
CRGB a[1]; int n = 0;
struct Painter : fl::EngineEvents::Listener {
    void onEndFrame() override { a[0] = CRGB::Blue; }
} painter;
void setup() {
    FastLED.addLeds<WS2812, 2>(a, 1);
    fl::EngineEvents::addListener(&painter);
}
void loop() {
    if (n && a[0] != CRGB(CRGB::Blue)) _Exit(9);  // the listener's write survives
    if (n++ % 2) { a[0] = CRGB::Red; FastLED.show(); }
    else FastLED.showColor(CRGB(0, 255, 0));
}
""")
    _, data = _load().run_mode(program, 0, "listener", 60, 0, 8, tmp_path)
    shown = {data[i : i + 3] for i in range(0, len(data), 3)}
    assert shown - {b"\0\0\0"} == {b"\xff\0\0", b"\0\xff\0"}


def test_before_frame_task_changes_are_recorded(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    """The task paints blue after loop() writes red, and blue is what is sent."""
    program = host_driver("""
CRGB a[1];
fl::task::Handle painter;
void setup() {
    FastLED.addLeds<WS2812, 2>(a, 1);
    painter = fl::task::before_frame().then([]() { a[0] = CRGB::Blue; });
}
void loop() { a[0] = CRGB::Red; FastLED.show(); }
""")
    _, data = _load().run_mode(program, 0, "task", 60, 0, 6, tmp_path)
    shown = {data[i : i + 3] for i in range(0, len(data), 3)}
    assert shown - {b"\0\0\0"} == {b"\0\0\xff"}


@pytest.mark.parametrize(
    ("nested", "colour"),
    [
        ("FastLED.showColor(CRGB::Blue);", b"\0\0\xff"),
        ("FastLED.show();", b"\0\xff\0"),
    ],
)
@pytest.mark.parametrize("callback", ["onBeginFrame", "onEndFrame"])
def test_nested_shows_keep_their_own_colours(
    host_driver: _HostDriver, tmp_path: Path, nested: str, colour: bytes, callback: str
) -> None:
    """A listener shows during showColor(Red) while the buffer stays green."""
    program = host_driver(
        """
CRGB a[1] = {CRGB(0, 255, 0)};
struct Nested : fl::EngineEvents::Listener {
    bool busy = false;
    void """
        + callback
        + """() override {
        if (busy) return;
        busy = true;
        delay(40);  // keep the frame before this one visible
        """
        + nested
        + """
        delay(40);
        busy = false;
    }
} nested;
void setup() {
    FastLED.addLeds<WS2812, 2>(a, 1);
    fl::EngineEvents::addListener(&nested);
}
void loop() { delay(40); FastLED.showColor(CRGB::Red); delay(40); }
"""
    )
    _, data = _load().run_mode(program, 0, "nested", 60, 0, 20, tmp_path)
    shown = {data[i : i + 3] for i in range(0, len(data), 3)}
    assert shown - {b"\0\0\0"} == {b"\xff\0\0", colour}


def test_fps_too_low_for_the_header_is_rejected(tmp_path: Path) -> None:
    with pytest.raises(SystemExit) as stopped:
        _load().main(
            ["Demo", str(tmp_path / "x.bin"), "--fps", "0.04", "--seconds", "50"]
        )
    assert stopped.value.code == 2  # a usage error, before any build


def test_led_count_change_is_rejected(host_driver: _HostDriver, tmp_path: Path) -> None:
    program = host_driver("""
CRGB a[2]; int n = 0;
void setup() { FastLED.addLeds<WS2812, 2>(a, 1); }
void loop() { FastLED.show(); if (++n == 2) FastLED[0].setLeds(a, 2); }
""")
    with pytest.raises(SystemExit, match="LED count"):
        _load().run_mode(program, 0, "resize", 60, 0, 5, tmp_path)


def test_raw_length_is_checked(tmp_path: Path) -> None:
    program = tmp_path / "bad"
    program.write_text('#!/bin/sh\nprintf "FRAME_DUMP 2 1\\n"\nprintf x > "$5"\n')
    program.chmod(0o755)
    with pytest.raises(SystemExit, match="length"):
        _load().run_mode(program, 0, "short", 60, 0, 2, tmp_path)


def test_windows_exits_before_build(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    module = _load()
    monkeypatch.setattr(sys, "platform", "win32")
    with pytest.raises(SystemExit, match="Windows"):
        module.main(["Demo", str(tmp_path / "x.bin")])


def test_delay_pumps_tasks_without_recursion(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    program = host_driver("""
#include "fl/task/task.h"
#include "fl/task/scheduler.h"
CRGB a[1];
void setup() {
 FastLED.addLeds<WS2812, 2>(a, 1);
 fl::task::Scheduler::instance().add_task(fl::task::every_ms(5).then([]() { a[0].r++; delay(1); }));
}
void loop() { delay(20); FastLED.show(); }
""")
    _, data = _load().run_mode(program, 0, "tasks", 60, 0, 3, tmp_path)
    assert max(data) > 0


@pytest.mark.parametrize("pending", [True, False])
def test_library_freshness_uses_build_evidence(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, pending: bool
) -> None:
    module = _load()
    source = tmp_path / "src"
    source.mkdir()
    (source / "new.h").write_text("// newer than library")
    library = tmp_path / module.LIBRARY
    library.write_bytes(b"library")
    os.utime(library, (1, 1))
    monkeypatch.setattr(module, "REPO", tmp_path)
    monkeypatch.setattr(module, "BUILD", tmp_path)

    def dry_run(*args: object, **kwargs: object) -> CompletedProcess[str]:
        text = "[1/2] Compiling C++ object x.o" if pending else "ninja: no work to do."
        return CompletedProcess([], 0, text, "")

    monkeypatch.setattr(RunningProcess, "run", dry_run)
    if pending:
        with pytest.raises(SystemExit, match="bash test --examples Demo --full"):
            module.check_library("Demo", library)
    else:
        module.check_library("Demo", library)


def test_led_count_change_during_delay_is_rejected(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    program = host_driver("""
CRGB a[2];
void setup() { FastLED.addLeds<WS2812, 2>(a, 1); }
void loop() { FastLED.show(); FastLED[0].setLeds(a, 2); delay(1000); }
""")
    with pytest.raises(SystemExit, match="LED count"):
        _load().run_mode(program, 0, "resize-delay", 60, 0, 5, tmp_path)


def test_loop_pumps_tasks_without_delay(
    host_driver: _HostDriver, tmp_path: Path
) -> None:
    program = host_driver("""
#include "fl/task/task.h"
#include "fl/task/scheduler.h"
CRGB a[1];
void setup() {
 FastLED.addLeds<WS2812, 2>(a, 1);
 fl::task::Scheduler::instance().add_task(fl::task::every_ms(5).then([]() { a[0].r++; }));
}
void loop() { FastLED.show(); }
""")
    _, data = _load().run_mode(program, 0, "loop-tasks", 60, 0, 4, tmp_path)
    assert data[-3] > 0


def test_cached_library_link_timestamp_is_used(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    module = _load()
    source = tmp_path / "src"
    source.mkdir()
    header = source / "new.h"
    header.write_text("// checkout touch")
    os.utime(header, ns=(20, 20))
    library = tmp_path / module.LIBRARY
    library.write_bytes(b"cached link")
    os.utime(library, ns=(1, 1))
    (tmp_path / ".ninja_log").write_text(
        f"# ninja log v5\n0\t1\t30\tci/meson/native/{module.LIBRARY}\thash\n"
    )
    monkeypatch.setattr(module, "REPO", tmp_path)
    monkeypatch.setattr(module, "BUILD", tmp_path)
    module.check_library("Demo", library)
