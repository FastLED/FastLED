"""Tests for the ESP32 interrupt-function placement check (#5779)."""

import shutil
import struct
from pathlib import Path

import pytest
from running_process import CompletedProcess, RunningProcess

from ci.util.iram_placement import (
    check_elf,
    find_iram_placement_errors,
    read_elf32_symbols,
)
from ci.util.paths import PROJECT_ROOT


CHUNK_DONE = "_ZN2fl25ChannelDriverLcdClockless12isrChunkDoneEPvPKvS1_"
IRAM = {"_iram_start": 0x40374000, "_iram_end": 0x4038DC00}


@pytest.mark.parametrize("sysdefs_first", [True, False])
@pytest.mark.parametrize("override", ["", "user_attribute"])
def test_esp32_iram_default_is_independent_of_include_order(
    tmp_path: Path, sysdefs_first: bool, override: str
) -> None:
    cpp: str | None = shutil.which("cpp")
    if cpp is None:
        pytest.skip("C++ preprocessor unavailable")
    # Isolate the two headers so a transitive compiler_control.h include
    # through stdint.h cannot mask the sysdefs-first case.
    (tmp_path / "sdkconfig.h").touch()
    (tmp_path / "fl/stl").mkdir(parents=True)
    (tmp_path / "fl/stl/stdint.h").touch()
    headers: list[str] = [
        "platforms/esp/32/core/led_sysdefs_esp32.h",
        "fl/stl/compiler_control.h",
    ]
    if not sysdefs_first:
        headers.reverse()
    source: str = "#define ESP32 1\n"
    if override:
        source += f"#define FL_IRAM {override}\n"
    source += "".join(f'#include "{header}"\n' for header in headers)
    result: CompletedProcess[str] = RunningProcess.run(
        [cpp, "-x", "c++", "-dM", f"-I{tmp_path}", f"-I{PROJECT_ROOT / 'src'}", "-"],
        input=source,
        text=True,
        encoding="utf-8",
        errors="replace",
        capture_output=True,
        check=False,
        timeout=30,
    )
    output: str = result.stdout
    assert result.returncode == 0, output
    assert f"#define FL_IRAM {override}".rstrip() in {
        line.rstrip() for line in output.splitlines()
    }


def test_function_in_ram_passes() -> None:
    symbols = {**IRAM, CHUNK_DONE: 0x40380000}
    assert find_iram_placement_errors(symbols, "esp32s3", "AutoResearch") == []


def test_function_in_flash_fails() -> None:
    symbols = {**IRAM, CHUNK_DONE: 0x42010000}
    errors = find_iram_placement_errors(symbols, "esp32s3", "Blink")
    assert len(errors) == 1
    assert "0x42010000" in errors[0]


@pytest.mark.parametrize(
    "symbol",
    [
        # Names taken from linked images and object files.
        "_ZN2fl25ChannelDriverLcdClockless19notifyWorkerFromIsrEv",
        "_ZN2fl3isr9platformsL22timer_isr_wrapper_idf3EPv",
        "_ZN2fl3isr9platformsL23timer_isr_callback_idf4EPv",
        "fastled_riscv_official_handler",
        "_ZN2fl6detailL21txDoneCallbackWrapperEP13rmt_channel_t",
        "_ZN2fl6detail15Rmt5EncoderImpl13resetCallbackEP13rmt_encoder_t",
        "_ZN2fl6detail15Rmt5EncoderImpl14encodeCallbackEP13rmt_encoder_t",
        "_ZN2fl6detail12ParlioEngine14txDoneCallbackEPvPKvS2_",
        "_ZN2fl6detail23ParlioPeripheralESPImpl13requestRefillEv",
        "fastled_riscv_rmt_experimental_handler",
        "fastled_riscv_official_handler.part.0",
    ],
)
def test_real_symbol_names_are_recognised(symbol: str) -> None:
    symbols = {**IRAM, symbol: 0x42010000}
    assert len(find_iram_placement_errors(symbols, "esp32dev", "Blink")) == 1
    symbols[symbol] = 0x40380000
    assert find_iram_placement_errors(symbols, "esp32dev", "Blink") == []


def test_compiler_clone_in_flash_fails() -> None:
    symbols = {
        **IRAM,
        CHUNK_DONE: 0x40380000,
        CHUNK_DONE + ".part.0": 0x42010000,
    }
    assert len(find_iram_placement_errors(symbols, "esp32s3", "Blink")) == 1


def test_missing_function_fails_only_where_required() -> None:
    assert find_iram_placement_errors(IRAM, "esp32s3", "Blink") == []
    assert len(find_iram_placement_errors(IRAM, "esp32s3", "AutoResearch")) == 1


def test_image_without_iram_symbols() -> None:
    assert find_iram_placement_errors({"main": 0x100}, "uno", "Blink") == []
    assert find_iram_placement_errors({CHUNK_DONE: 0x100}, "x", "Blink")


def test_read_elf32_symbols(tmp_path: Path) -> None:
    names = b"\0_iram_start\0"
    symtab = bytes(16) + struct.pack("<IIIBBH", 1, 0x40374000, 0, 0, 0, 0)
    names_at = 52
    symtab_at = names_at + len(names)
    headers_at = symtab_at + len(symtab)
    header = b"\x7fELF\x01\x01".ljust(32, b"\0")
    header += struct.pack("<II6H", headers_at, 0, 52, 0, 0, 40, 2, 0)
    sections = struct.pack("<10I", 0, 3, 0, 0, names_at, len(names), 0, 0, 0, 0)
    sections += struct.pack("<10I", 0, 2, 0, 0, symtab_at, len(symtab), 0, 0, 0, 16)
    elf = tmp_path / "firmware.elf"
    elf.write_bytes(header + names + symtab + sections)
    assert read_elf32_symbols(elf) == {"_iram_start": 0x40374000}


def test_unrelated_symbol_is_ignored() -> None:
    symbols = {**IRAM, "my_fastled_riscv_official_handler_table": 0x42010000}
    assert find_iram_placement_errors(symbols, "esp32c3", "Blink") == []


@pytest.mark.parametrize(
    "example",
    ["AutoResearch/", "./AutoResearch", str(PROJECT_ROOT / "examples/AutoResearch")],
)
def test_required_build_is_recognised_by_path(example: str) -> None:
    assert len(check_elf(None, "esp32s3", example)) == 1
    assert len(find_iram_placement_errors(IRAM, "esp32s3", example)) == 1


def test_sketch_of_the_same_name_elsewhere_is_not_required(tmp_path: Path) -> None:
    example = str(tmp_path / "AutoResearch")
    assert check_elf(None, "esp32s3", example) == []
    assert find_iram_placement_errors(IRAM, "esp32s3", example) == []


def test_missing_elf_fails_only_where_required() -> None:
    assert check_elf(None, "uno", "Blink") == []
    assert len(check_elf(None, "esp32s3", "AutoResearch")) == 1


def test_unreadable_elf_is_reported_not_raised(tmp_path: Path) -> None:
    elf = tmp_path / "firmware.elf"
    assert len(check_elf(elf, "esp32s3", "Blink")) == 1
    elf.write_bytes(b"\x7fELF\x01\x01")
    assert len(check_elf(elf, "esp32s3", "Blink")) == 1
    elf.write_bytes(b"\x7fELF\x02\x01")
    assert check_elf(elf, "native", "Blink") == []


def test_read_elf32_symbols_rejects_other_files(tmp_path: Path) -> None:
    other = tmp_path / "firmware.elf"
    other.write_bytes(b"not an elf")
    with pytest.raises(ValueError):
        read_elf32_symbols(other)


@pytest.mark.parametrize("batch", [False, True])
@pytest.mark.parametrize(
    ("board", "custom"),
    [
        ("esp32s3", False),
        ("esp32s3", True),  # Extra defines must not bypass IRAM checks.
        ("seeed_xiao_esp32s3", False),
        ("uno", False),
        ("esp32c6", False),
        ("esp32c6", True),
    ],
)
def test_check_only_the_reported_esp32_image(
    tmp_path: Path,
    monkeypatch: pytest.MonkeyPatch,
    batch: bool,
    board: str,
    custom: bool,
) -> None:
    import os

    from ci.boards import create_board
    from ci.compiler import board_compiler
    from ci.util import fbuild_runner, iram_placement

    compiler = board_compiler.BoardCompiler(
        create_board(board),
        verbose=False,
        additional_defines=["FASTLED_ESP32_USE_RMT=1"] if custom else None,
    )
    compiler.build_dir = tmp_path
    project = tmp_path / "other sketch" if batch else tmp_path
    root = project / ".fbuild" / "build"
    linked = root / "release" / "firmware.elf"
    stale = root / "debug" / "firmware.elf"
    for path in (linked, stale):
        path.parent.mkdir(parents=True)
        path.touch()
    os.utime(linked, (1, 1))
    output = f"  0.12 Artifact: {linked} (1.2MB)"
    seen: list[Path] = []

    def read_symbols(path: Path) -> dict[str, int]:
        seen.append(path)
        if board == "esp32c6":
            return {"parlio_new_tx_unit": 1, "rmt_new_tx_channel": 2}
        return {**IRAM, CHUNK_DONE: 0x42000000}

    monkeypatch.setattr(iram_placement, "read_elf32_symbols", read_symbols)
    monkeypatch.setattr(
        board_compiler,
        "generate_build_info_json_from_existing_build",
        lambda *args: False,
    )
    if batch:
        log = project / "compile.log"
        log.write_text(output, encoding="utf-8")
        item = fbuild_runner.FbuildCompileManySketchResult(
            project, True, "stage2", 1.0, log, "ok"
        )
        response = fbuild_runner.FbuildCompileManyResult(
            True, "ok", sketch_results=[item]
        )
        monkeypatch.setattr(
            compiler,
            "_stage_fbuild_compile_many_projects",
            lambda examples: [("Blink", project)],
        )
        monkeypatch.setattr(compiler.platform_lock, "release", lambda: None)
        result = compiler._build_fbuild_batch(
            ["Blink"], "ci", lambda **kwargs: response
        )[0].result()
    else:
        command = fbuild_runner.FbuildCommandResult(True, output)
        monkeypatch.setattr(
            fbuild_runner, "run_fbuild_compile", lambda *args, **kwargs: command
        )
        result = compiler._build_with_fbuild("Blink")
    if board == "uno":
        assert result.success and not seen
    elif board == "esp32c6":
        assert seen == [linked]
        assert result.success == custom
        if not custom:
            assert "links RMT" in result.output
    else:
        assert seen == [linked]
        assert not result.success and "outside RAM" in result.output


def test_unidentified_image_fails_closed(tmp_path: Path) -> None:
    from ci.boards import create_board
    from ci.compiler.board_compiler import _post_link_report

    board = create_board("esp32s3")
    root = tmp_path / ".fbuild" / "build"
    release = root / "release" / "firmware.elf"
    debug = root / "debug" / "firmware.elf"
    foreign = tmp_path / "other" / ".fbuild" / "build" / "release" / "firmware.elf"
    for output in (
        "Build successful",
        f"Artifact: {foreign}",
        f"Artifact: {release}\nArtifact: {debug}",
    ):
        report = _post_link_report(tmp_path, board, "Blink", output, check_drivers=True)
        assert "no unique firmware.elf" in report
