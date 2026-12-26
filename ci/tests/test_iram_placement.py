"""Tests for the ESP32 interrupt-function placement check (#5779)."""

import struct
from pathlib import Path

import pytest

from ci.util.iram_placement import (
    check_elf,
    find_iram_placement_errors,
    read_elf32_symbols,
)
from ci.util.paths import PROJECT_ROOT


CHUNK_DONE = "_ZN2fl25ChannelDriverLcdClockless12isrChunkDoneEPvPKvS1_"
IRAM = {"_iram_start": 0x40374000, "_iram_end": 0x4038DC00}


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
        "fastled_riscv_rmt_experimental_handler",
        "fastled_riscv_official_handler.part.0",
    ],
)
def test_real_symbol_names_are_recognised(symbol: str) -> None:
    symbols = {**IRAM, symbol: 0x42010000}
    assert len(find_iram_placement_errors(symbols, "esp32dev", "Blink")) == 1


@pytest.mark.parametrize(
    "symbol",
    [
        # ESP32-S3 and C6 firmware. The TX-done wrapper has internal linkage.
        "_ZN2fl6detail15Rmt5EncoderImpl14encodeCallbackEP13rmt_encoder_t"
        "P13rmt_channel_tPKvjP18rmt_encode_state_t",
        "_ZN2fl6detail15Rmt5EncoderImpl13resetCallbackEP13rmt_encoder_t",
        "_ZN2fl6detailL21txDoneCallbackWrapperEP13rmt_channel_tPK24rmt_tx_done_event_data_tPv",
    ],
)
def test_rmt5_interrupt_callbacks_must_be_in_ram(symbol: str) -> None:
    # Encoder destruction runs outside the interrupt and may remain in flash.
    delete = "_ZN2fl6detail15Rmt5EncoderImpl11delCallbackEP13rmt_encoder_t"
    symbols = {**IRAM, symbol: 0x40380000, delete: 0x42006268}
    assert find_iram_placement_errors(symbols, "esp32s3", "Blink") == []
    symbols[symbol] = 0x42010000
    errors = find_iram_placement_errors(symbols, "esp32s3", "Blink")
    assert len(errors) == 1
    assert f"{symbol} is at 0x42010000, outside RAM" in errors[0]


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
