"""Regression contracts for Seeed XIAO nRF52840 Sense board configs (#5908)."""

import pytest

from ci.boards import create_board


@pytest.mark.parametrize(
    "board_name",
    ["xiaoblesense_adafruit", "xiaoblesense", "xiaoblesense_adafrui"],
)
def test_xiaoblesense_targets_seeed_core_instead_of_dk_s140_v6_standin(
    board_name: str,
) -> None:
    board = create_board(board_name)

    assert board.get_real_board_name() == "xiaoblesense_adafruit"
    assert board.platform == "nordicnrf52"
    assert board.framework == "arduino"
    assert board.platform_packages is None

    ini = board.to_project_ini()
    assert "board = xiaoblesense_adafruit" in ini
    assert "nrf52840_dk_adafruit" not in ini
    assert "framework-arduinoadafruitnrf52@^1.10601.0" not in ini
    assert "-fno-lto" in ini
    assert "build_unflags = -flto" in ini
