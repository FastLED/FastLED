"""Check that only default, in-tree ESP32-C6 sketches require PARLIO alone."""

from pathlib import Path

import pytest

from ci.util.iram_placement import check_elf
from ci.util.linked_drivers import linked_drivers_error
from ci.util.paths import PROJECT_ROOT


PARLIO = "parlio_new_tx_unit"


@pytest.mark.parametrize("example", ["Blink", "Apa102", "./Blink"])
def test_only_exact_driver_symbols_count(example: str) -> None:
    symbols: set[str] = {PARLIO, "my_spi_bus_initialize_helper"}
    assert linked_drivers_error(symbols, "esp32c6", example) is None
    symbols.update(("rmt_new_tx_channel", "spi_bus_initialize"))
    assert linked_drivers_error(symbols, "esp32c6", example) == (
        "links RMT and SPI, but uses only PARLIO"
    )


def test_missing_parlio_in_repository_example() -> None:
    example: str = str(PROJECT_ROOT / "examples" / "Apa102")
    assert linked_drivers_error({"main"}, "esp32c6", example) == (
        "does not link the PARLIO driver"
    )


def test_other_sketches_and_boards_are_exempt(tmp_path: Path) -> None:
    assert linked_drivers_error(set(), "esp32c6", "AutoResearch") is None
    assert linked_drivers_error(set(), "esp32s3", "Blink") is None
    assert linked_drivers_error(set(), "esp32c6", str(tmp_path / "Blink")) is None


def test_unreadable_image_is_a_build_error(tmp_path: Path) -> None:
    elf: Path = tmp_path / "firmware.elf"
    elf.write_bytes(b"not an ELF")
    for image in (None, tmp_path / "missing.elf", elf):
        assert check_elf(image, "esp32c6", "Blink")
