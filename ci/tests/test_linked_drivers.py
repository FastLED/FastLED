"""Tests for the check that a plain ESP32-C6 sketch links PARLIO only."""

from pathlib import Path

from ci.util.linked_drivers import check_linked_drivers, linked_drivers_error


PARLIO = "42001000 T parlio_new_tx_unit\n"


def test_parlio_alone_is_right() -> None:
    helper = "42002000 t my_spi_bus_initialize_helper\n"
    assert linked_drivers_error(PARLIO + helper + "\n") is None


def test_other_drivers_are_named() -> None:
    listing = PARLIO + "         U rmt_new_tx_channel\n42003000 T spi_bus_initialize\n"
    assert linked_drivers_error(listing) == "links RMT and SPI, but uses only PARLIO"


def test_a_missing_parlio_is_an_error() -> None:
    assert (
        linked_drivers_error("42001000 T main\n") == "does not link the PARLIO driver"
    )


def test_another_sketch_is_not_checked(tmp_path: Path) -> None:
    assert check_linked_drivers(tmp_path, "esp32c6", "AutoResearch") is None
    assert check_linked_drivers(tmp_path, "esp32s3", "Blink") is None


def test_build_info_of_another_example_is_not_used(tmp_path: Path) -> None:
    (tmp_path / "build_info.json").write_text("{}", encoding="utf-8")
    error = check_linked_drivers(tmp_path, "esp32c6", "Blink")
    assert error is not None and "build_info_Blink.json" in error


def test_missing_nm_reports_a_build_error(tmp_path: Path) -> None:
    out = tmp_path / ".fbuild" / "build" / "release"
    out.mkdir(parents=True)
    (out / "firmware.elf").touch()
    (tmp_path / "build_info_Blink.json").write_text(
        '{"esp32c6": {"aliases": {"nm": "missing-fastled-test-nm"}}}',
        encoding="utf-8",
    )
    error = check_linked_drivers(tmp_path, "esp32c6", "Blink")
    assert error and "nm" in error


def test_corrupt_metadata_reports_a_build_error(tmp_path: Path) -> None:
    (tmp_path / "build_info_Blink.json").write_text("{", encoding="utf-8")
    error = check_linked_drivers(tmp_path, "esp32c6", "Blink")
    assert error and "build_info_Blink.json" in error
