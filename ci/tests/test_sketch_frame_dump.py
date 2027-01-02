"""Tests for the sketch-editing frame dumper (no compiler needed)."""

from __future__ import annotations

import argparse
import importlib.util
import json
import struct
import sys
import zlib
from pathlib import Path
from typing import Protocol, cast

import pytest


REPO = Path(__file__).resolve().parents[2]
SCRIPT = REPO / ".agents" / "skills" / "sketch-editing" / "scripts" / "frame_dump.py"


class _FrameDump(Protocol):
    WRAPPER: str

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
