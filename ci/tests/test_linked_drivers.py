"""Tests for the check that a plain ESP32-C6 sketch links PARLIO only."""

from pathlib import Path

from ci.util.linked_drivers import check_linked_drivers, linked_drivers_error


PARLIO = "parlio_new_tx_unit"


def test_parlio_alone_is_right() -> None:
    assert linked_drivers_error([PARLIO, "my_spi_bus_initialize_helper"]) is None


def test_other_drivers_are_named() -> None:
    symbols = [PARLIO, "rmt_new_tx_channel", "spi_bus_initialize"]
    assert linked_drivers_error(symbols) == "links RMT and SPI, but uses only PARLIO"


def test_a_missing_parlio_is_an_error() -> None:
    assert linked_drivers_error(["main"]) == "does not link the PARLIO driver"


def test_another_sketch_is_not_checked() -> None:
    assert check_linked_drivers(None, "esp32c6", "AutoResearch") is None
    assert check_linked_drivers(None, "esp32s3", "Blink") is None


def test_an_unreadable_image_is_an_error(tmp_path: Path) -> None:
    elf = tmp_path / "firmware.elf"
    elf.write_bytes(b"no ELF")
    for image in (None, tmp_path / "missing.elf", elf):
        error = check_linked_drivers(image, "esp32c6", "Blink")
        assert error is not None and "checked" in error
