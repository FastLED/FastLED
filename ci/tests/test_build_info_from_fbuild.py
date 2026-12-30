"""build_info.json is derived from fbuild outputs, never from an external tool.

Covers ci/compiler/build_config.py:
- synthesis from ``.fbuild/build/release/compile_commands.json`` + firmware.elf
  (the ESP32 family, where fbuild does not emit build_info_<env>.json)
- preference for fbuild's own ``build_info_<env>.json`` when present
- ``insert_tool_aliases`` deriving gcc-prefixed and llvm-* tool names
"""

import json
from pathlib import Path

from ci.boards import create_board
from ci.compiler.build_config import (
    _gnu_toolchain_bin_for_target,
    generate_build_info_json_from_existing_build,
    insert_tool_aliases,
)
from ci.util.json_types import as_object, get_object, get_str, load_json


def _make_fbuild_tree(tmp_path: Path, compiler: str) -> Path:
    out = tmp_path / ".fbuild" / "build" / "release"
    out.mkdir(parents=True)
    (out / "firmware.elf").write_bytes(b"\x7fELF")
    (out / "firmware.bin").write_bytes(b"\x00" * 1234)
    entries = [
        {
            "directory": str(tmp_path),
            "file": str(tmp_path / "src" / "main.cpp"),
            "command": (
                f"{compiler} -Os -DARDUINO=10808 -DF_CPU=240000000L -DESP32 "
                f"-I{tmp_path}/lib/FastLED/src -I{tmp_path}/src -std=gnu++17 "
                f"-MMD -o main.o -c {tmp_path}/src/main.cpp"
            ),
        },
        {
            "directory": str(tmp_path),
            "file": str(tmp_path / "core" / "esp32-hal.c"),
            "command": f"{compiler} -Os -DARDUINO=10808 -DCORE_ONLY -std=gnu17 -c core/esp32-hal.c",
        },
    ]
    (out / "compile_commands.json").write_text(json.dumps(entries))
    return out


def test_synthesizes_build_info_from_compile_commands(tmp_path: Path) -> None:
    out = _make_fbuild_tree(tmp_path, "clang")
    board = create_board("esp32s3")

    assert generate_build_info_json_from_existing_build(tmp_path, board, "Blink")

    data = json.loads((tmp_path / "build_info_Blink.json").read_text())
    env = data["esp32s3"]
    assert env["prog_path"] == str((out / "firmware.elf").resolve())
    assert env["prog_size"] == 1234
    assert "ARDUINO=10808" in env["defines"]
    assert "ESP32" in env["defines"]
    assert "CORE_ONLY" in env["defines"]
    assert f"{tmp_path}/lib/FastLED/src" in env["includes"]
    assert "-Os" in env["cxx_flags"]
    assert "-std=gnu++17" in env["cxx_flags"]
    assert "-std=gnu17" in env["cc_flags"]
    # -c, -o main.o and the source file are not flags
    assert "-c" not in env["cxx_flags"]
    assert "main.o" not in env["cxx_flags"]
    assert "aliases" in env
    assert set(env["aliases"]) >= {"nm", "objdump", "c++filt", "size", "ld"}


def test_synthesizes_build_info_for_nested_example(tmp_path: Path) -> None:
    _make_fbuild_tree(tmp_path, "clang")
    board = create_board("esp32s3")

    assert generate_build_info_json_from_existing_build(
        tmp_path, board, "Multiple/ArrayOfLedArrays"
    )
    assert (tmp_path / "build_info_Multiple" / "ArrayOfLedArrays.json").is_file()


def test_rejects_build_info_path_escape(tmp_path: Path) -> None:
    _make_fbuild_tree(tmp_path, "clang")
    outside = tmp_path.parent / f"escape_{tmp_path.name}"

    assert not generate_build_info_json_from_existing_build(
        tmp_path,
        create_board("esp32s3"),
        f"Blink/../../{outside.name}/Blink",
    )
    assert not outside.exists()


def test_prefers_fbuild_emitted_build_info(tmp_path: Path) -> None:
    out = _make_fbuild_tree(tmp_path, "avr-gcc")
    board = create_board("uno")
    (tmp_path / "build_info_uno.json").write_text(
        json.dumps(
            {
                "uno": {
                    "board": "uno",
                    "cc_path": "avr-gcc",
                    "cxx_path": "avr-g++",
                    "cc_flags": ["-mmcu=atmega328p"],
                    "cxx_flags": ["-mmcu=atmega328p"],
                    "defines": ["F_CPU=16000000L"],
                    "includes": [],
                    "prog_path": str(out / "firmware.hex"),
                    "aliases": {"nm": "/toolchain/avr-nm"},
                }
            }
        )
    )

    assert generate_build_info_json_from_existing_build(tmp_path, board)

    data = json.loads((tmp_path / "build_info.json").read_text())
    env = data["uno"]
    assert env["cc_flags"] == ["-mmcu=atmega328p"]
    # ELF wins over fbuild's hex so the symbol tools can read it
    assert env["prog_path"] == str((out / "firmware.elf").resolve())
    # fbuild's own alias is kept; the missing ones are filled in
    assert env["aliases"]["nm"] == "/toolchain/avr-nm"
    assert "objdump" in env["aliases"]


def test_returns_false_without_fbuild_output(tmp_path: Path) -> None:
    assert not generate_build_info_json_from_existing_build(
        tmp_path, create_board("uno"), "Blink"
    )
    assert not (tmp_path / "build_info_Blink.json").exists()


def test_insert_tool_aliases_gcc_prefix(tmp_path: Path) -> None:
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    for name in ("arm-none-eabi-gcc", "arm-none-eabi-nm", "arm-none-eabi-objdump"):
        (bin_dir / name).write_text("")
    data = {"teensy41": {"cc_path": str(bin_dir / "arm-none-eabi-gcc")}}

    insert_tool_aliases(data)

    aliases = data["teensy41"]["aliases"]
    assert aliases["nm"] == str(bin_dir / "arm-none-eabi-nm")
    assert aliases["objdump"] == str(bin_dir / "arm-none-eabi-objdump")
    # not present in the fake toolchain, so resolved via PATH or None
    assert "size" in aliases


def test_insert_tool_aliases_llvm_names(tmp_path: Path) -> None:
    bin_dir = tmp_path / "bin"
    bin_dir.mkdir()
    for name in ("clang", "llvm-nm", "llvm-cxxfilt", "ld.lld"):
        (bin_dir / name).write_text("")
    data = {"esp32s3": {"cc_path": str(bin_dir / "clang")}}

    insert_tool_aliases(data)

    aliases = data["esp32s3"]["aliases"]
    assert aliases["nm"] == str(bin_dir / "llvm-nm")
    assert aliases["c++filt"] == str(bin_dir / "llvm-cxxfilt")
    assert aliases["ld"] == str(bin_dir / "ld.lld")


def _fake_gnu_toolchain(home: Path, mode: str, release: str) -> Path:
    """A `<triple>-gcc` under fbuild's per-mode toolchain cache."""
    root = (
        home
        / ".fbuild"
        / mode
        / "cache"
        / "toolchains"
        / "toolchain-xtensa-esp-elf"
        / "164cda8d219cc6bd"
        / f"xtensa-esp-elf-14.2.0_{release}"
    )
    bin_dir = root / "bin"
    bin_dir.mkdir(parents=True)
    (bin_dir / "xtensa-esp-elf-gcc").write_text("")
    return root


def test_gnu_toolchain_is_the_one_the_build_used(tmp_path: Path) -> None:
    """`dev` sorts before `prod`; the build's own include path must win (#4468)."""
    _fake_gnu_toolchain(tmp_path, "dev", "20251107")
    prod = _fake_gnu_toolchain(tmp_path, "prod", "20260121")
    used = [str(prod / "xtensa-esp-elf" / "include"), "-Os"]

    got = _gnu_toolchain_bin_for_target("xtensa-esp-elf", used, home=tmp_path)

    assert got == prod / "bin"


def test_gnu_toolchain_falls_back_without_a_hint(tmp_path: Path) -> None:
    dev = _fake_gnu_toolchain(tmp_path, "dev", "20251107")

    assert _gnu_toolchain_bin_for_target("xtensa-esp-elf", [], home=tmp_path) == (
        dev / "bin"
    )
    assert _gnu_toolchain_bin_for_target("riscv32-esp-elf", [], home=tmp_path) is None


def test_gnu_toolchain_matches_a_sysroot_operand(tmp_path: Path) -> None:
    _fake_gnu_toolchain(tmp_path, "dev", "20251107")
    prod = _fake_gnu_toolchain(tmp_path, "prod", "20260121")
    used = [f"--sysroot={prod / 'xtensa-esp-elf'}"]

    got = _gnu_toolchain_bin_for_target("xtensa-esp-elf", used, home=tmp_path)

    assert got == prod / "bin"


def test_batch_build_info_uses_the_selected_board_directory(tmp_path: Path) -> None:
    project = tmp_path / "compile_many" / "Apa102"
    out = _make_fbuild_tree(project, "riscv32-esp-elf-gcc")
    nested = out.parent / "esp32c6" / "release"
    nested.parent.mkdir()
    out.rename(nested)
    board = create_board("esp32c6")

    assert not generate_build_info_json_from_existing_build(
        project, create_board("esp32s3"), "Apa102"
    )
    assert generate_build_info_json_from_existing_build(project, board, "Apa102")
    data = as_object(load_json((project / "build_info_Apa102.json").read_text()))
    elf = get_str(get_object(data, "esp32c6"), "prog_path")
    assert elf == str((nested / "firmware.elf").resolve())
