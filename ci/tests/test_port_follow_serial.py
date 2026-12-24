from types import SimpleNamespace
from typing import Any, NoReturn

import pytest

from ci.autoresearch.args import Args
from ci.util import port_utils


def _ports(*pairs: tuple[str, str]) -> list[Any]:
    return [SimpleNamespace(device=d, serial_number=s) for d, s in pairs]


def test_follows_board_that_reenumerated(monkeypatch: pytest.MonkeyPatch) -> None:
    # USB-JTAG boards come back under a new /dev name after flashing.
    monkeypatch.setattr(
        port_utils.serial.tools.list_ports,
        "comports",
        lambda: _ports(("/dev/ttyACM0", "TEENSY"), ("/dev/ttyACM3", "80:F1")),
    )
    assert port_utils.find_port_by_serial("80:F1", wait_s=0) == "/dev/ttyACM3"


def test_returns_none_when_serial_absent(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(
        port_utils.serial.tools.list_ports,
        "comports",
        lambda: _ports(("/dev/ttyACM0", "TEENSY")),
    )
    assert port_utils.find_port_by_serial("80:F1", wait_s=0) is None


BENCH = (("/dev/ttyACM0", "2DCB876B587EA334"), ("/dev/ttyACM1", "8C:BF:EA:CF:87:B4"))


def test_serial_selectors_follow_boards_that_swapped_nodes(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    """Node paths depend on plug order, so only a serial keeps one board's
    firmware off the other (FastLED#3714)."""
    argv = [
        "rp2350w",
        "--net-peer",
        "--upload-port",
        "SER=2DCB876B587EA334",
        "--peer-upload-port",
        "SER=8C:BF:EA:CF:87:B4",
    ]
    list_ports = port_utils.serial.tools.list_ports

    monkeypatch.setattr(list_ports, "comports", lambda: _ports(*BENCH))
    args = Args.parse_args(argv)
    assert (args.upload_port, args.peer_upload_port) == ("/dev/ttyACM0", "/dev/ttyACM1")
    assert args.deploy_port == "SER=2DCB876B587EA334"
    assert args.peer_deploy_port == "SER=8C:BF:EA:CF:87:B4"

    swapped = (("/dev/ttyACM1", BENCH[0][1]), ("/dev/ttyACM0", BENCH[1][1]))
    monkeypatch.setattr(list_ports, "comports", lambda: _ports(*swapped))
    args = Args.parse_args(argv)
    assert (args.upload_port, args.peer_upload_port) == ("/dev/ttyACM1", "/dev/ttyACM0")


@pytest.mark.parametrize("selector", ["SER=NOT-ATTACHED", "SER="])
def test_unresolvable_serial_selector_stops_the_run(
    monkeypatch: pytest.MonkeyPatch,
    capsys: pytest.CaptureFixture[str],
    selector: str,
) -> None:
    monkeypatch.setattr(
        port_utils.serial.tools.list_ports, "comports", lambda: _ports(*BENCH)
    )
    monkeypatch.setattr(port_utils, "SERIAL_SELECTOR_WAIT_S", 0.0)
    with pytest.raises(SystemExit):
        Args.parse_args(["rp2350w", "--upload-port", selector])
    # Name what is attached, so the serial can be corrected without a scan.
    assert "/dev/ttyACM0=2DCB876B587EA334" in capsys.readouterr().err


def test_plain_port_is_passed_through_without_enumeration(
    monkeypatch: pytest.MonkeyPatch,
) -> None:
    def fail() -> NoReturn:
        raise AssertionError("a node path needs no lookup")

    monkeypatch.setattr(port_utils.serial.tools.list_ports, "comports", fail)
    assert port_utils.resolve_port_selector("COM3") == "COM3"
