"""Offline and loopback coverage of the installed-sensor workflow."""

import json
import re
import socket
from pathlib import Path
from typing import cast

import pytest

from ci.sensor_discovery import main
from ci.sensor_telemetry import Profile, Session, receive
from ci.util.json_types import as_object, get_object, load_json


PROFILE = Profile("bench", "D5,D8,D10", "D5,D8,D10")
QUIET = [0, 0, 0, 0]


def packet(seq: int = 0, phase: str = "baseline", **fields: object) -> bytes:
    high = int(phase == "up")
    return json.dumps(
        {
            "v": 1,
            "device": "bench",
            "boot": "a",
            "seq": seq,
            "ms": 500 * seq,
            "phase": phase,
            "pins": {"6": QUIET, "7": [high, 0, 0, 0], "9": QUIET},
            **fields,
        }
    ).encode()


@pytest.mark.parametrize("label", ["D2", "D3", "D6", "D7", "D11", "GPIO19", "D5,D5"])
def test_denied(label: str) -> None:
    with pytest.raises(ValueError):
        Profile("bench", label)
    with pytest.raises(ValueError):
        Profile("bench", "D5", "D10")


def test_passive_default_and_missing_data(capsys: pytest.CaptureFixture[str]) -> None:
    assert main(["plan", "--device", "bench"]) == 0
    assert '"passive": {}' in capsys.readouterr().out
    session = Session(Profile("bench", "D5,D8,D10"))
    assert session.accept(packet(0, "up")) is None
    assert session.report()["status"] == "no data"


@pytest.mark.parametrize(
    "data",
    [
        b"{}",
        b"[" * 1000,
        b"x" * 1300,
        b"\xff",
        packet() + packet(),
        packet(v=True),
        packet(v=2),
        packet(phase="drive"),
        packet(phase="pir"),
        packet(seq=-1),
        packet(ms=0.5),
        packet(boot=""),
        packet(unexpected="value"),
        packet(pins={"6": QUIET}),
        packet(pins={"6": QUIET, "7": QUIET, "19": QUIET}),
        *(
            packet(pins={"6": bad, "7": QUIET, "9": QUIET})
            for bad in (
                [2, 0, 0, 0],
                [True, 0, 0, 0],
                [0, 0, 1, 1],
                [0, 1, 200, 10],
                [0, -1, 0, 0],
                [1, 2],
            )
        ),
    ],
)
def test_invalid(data: bytes) -> None:
    s = Session(PROFILE)
    assert s.accept(data) is None
    assert s.count == 0


def test_continuity() -> None:
    s = Session(PROFILE)
    for seq in (1, 1, 0, 3):
        s.accept(packet(seq))
    assert s.count == 2
    assert s.missing == 1
    assert s.rejected == 2
    assert s.accept(packet(4, ms=1500)) is None
    with pytest.raises(ValueError, match="reset"):
        s.accept(packet(5, ms=10))


@pytest.mark.parametrize("other", [packet(1, boot="b"), packet(1, device="different")])
def test_wrong_identity_or_new_boot_stops(other: bytes) -> None:
    s = Session(PROFILE)
    s.accept(packet())
    with pytest.raises(ValueError):
        s.accept(other)


def test_capture_and_replay(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    out = tmp_path / "pins.jsonl"
    s = Session(PROFILE)
    with (
        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as rx,
        socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as tx,
    ):
        rx.bind(("127.0.0.1", 0))
        tx.sendto(packet(), cast(tuple[str, int], rx.getsockname()))
        receive(rx, "127.0.0.2", s, None, 0.03)
        assert s.count == 0
        # Ten consecutive redacted hardware windows spanning a bias switch.
        # The host adapter added sequence numbers to the legacy recording.
        trace = Path(__file__).parent / "fixtures" / "xiao_sensor_bias.jsonl"
        for row in trace.read_bytes().splitlines():
            tx.sendto(row, cast(tuple[str, int], rx.getsockname()))
        with out.open("x") as log:
            receive(rx, "127.0.0.1", s, log, 0.1)
    assert out.read_bytes().splitlines() == trace.read_bytes().splitlines()
    assert (
        main(
            [
                "replay",
                "--device",
                "bench",
                "--allow",
                "D5,D8,D10",
                "--bias",
                "D5,D8,D10",
                str(out),
            ]
        )
        == 0
    )
    text = capsys.readouterr().out
    assert '"candidates": ["D5", "D10"]' in text
    assert "follows bias" in text
    assert '"edges": 276' in text
    assert '"correlations": {}' in text


def test_controlled_trials() -> None:
    s = Session(PROFILE)
    for i, phase in enumerate(
        ("baseline", "pir", "baseline", "ir", "baseline", "pir", "baseline", "ir")
    ):
        if phase == "baseline":
            s.accept(packet(i))
        else:
            pins = {"6": QUIET, "7": QUIET, "9": QUIET}
            pins["6" if phase == "ir" else "9"] = (
                [0, 40, 300, 900] if phase == "ir" else [1, 1, 0, 0]
            )
            s.accept(packet(i, phase, pins=pins, trial=1 + i // 4))
        if i < 5:
            assert s.roles() == {}
    assert s.roles() == {"D5": "ir", "D10": "pir"}
    s.accept(packet(8, pins={"6": QUIET, "7": QUIET, "9": [0, 12, 200, 800]}))
    assert s.roles() == {"D5": "ir"}


def test_legacy_capture(tmp_path: Path, capsys: pytest.CaptureFixture[str]) -> None:
    path = tmp_path / "trace"
    rows: list[str] = []
    for ms in (4000, 11000, 22000, 31000, 41000, 51000, 61000):
        pins = [[int(ms // 10000 % 2 == 0), 0, 0, 0] for _ in range(11)]
        pins[5] = pins[10] = QUIET
        rows.append(json.dumps([ms / 1000, "127.0.0.1", ms, pins]))
    path.write_text("\n".join(rows))
    assert main(["legacy", "--source", "127.0.0.1", "--bias-boot", "1", str(path)]) == 0
    assert '"candidates": ["D5", "D10"]' in capsys.readouterr().out


@pytest.mark.parametrize(
    "scenario", ["loss", "both", "duplicate", "no control", "wrong shape", "bias"]
)
def test_no_false_roles(scenario: str) -> None:
    s = Session(PROFILE)
    for i in range(2):
        if not i or scenario != "no control":
            s.accept(packet(s.seq + 1, "up" if scenario == "bias" else "baseline"))
        trigger = [1, 1, 0, 0] if scenario != "wrong shape" else [0, 2, 20, 50]
        s.accept(
            packet(
                s.seq + 1 + int(scenario == "loss"),
                "pir",
                trial=1 if scenario == "duplicate" else i + 1,
                pins={
                    "6": trigger if scenario == "both" else QUIET,
                    "7": QUIET,
                    "9": trigger,
                },
            )
        )
    assert s.roles() == {}


def test_mixed_pin() -> None:
    s = Session(PROFILE)
    s.accept(packet(0, "up"))
    s.accept(packet(1, "down"))
    s.accept(packet(2, "down", pins={"6": QUIET, "7": QUIET, "9": [1, 173, 21, 5789]}))
    assert s.report()["candidates"] == ["D5", "D10"]
    assert s.roles() == {}


@pytest.mark.parametrize(
    ("boot", "stamp"),
    [(0, 1), (2, 1), (1, True), (1, -0.5), (1, 10**500), (1, float("nan"))],
)
def test_invalid_legacy_input(tmp_path: Path, boot: int, stamp: float) -> None:
    path = tmp_path / "trace"
    path.write_text(json.dumps([stamp, "127.0.0.1", 4000, [QUIET] * 11]))
    with pytest.raises(SystemExit) as exit_status:
        main(["legacy", "--source", "127.0.0.1", "--bias-boot", str(boot), str(path)])
    assert exit_status.value.code == 2


@pytest.mark.parametrize("role,other", [("pir", "ir"), ("ir", "pir")])
def test_opposing_stimulus_invalidates_match_even_with_wrong_shape(
    role: str, other: str
) -> None:
    s = Session(PROFILE)
    trigger = [1, 1, 0, 0] if role == "pir" else [0, 12, 200, 800]
    for i, phase in enumerate((role, role, other)):
        s.accept(packet(2 * i))
        s.accept(
            packet(
                2 * i + 1,
                phase,
                trial=i + 1,
                pins={"6": QUIET, "7": QUIET, "9": trigger},
            )
        )
        if i == 1:
            assert s.roles() == {"D10": role}
    assert s.roles() == {}


def test_windows_datagram_too_large() -> None:
    from unittest.mock import patch

    class OversizedDatagram(OSError):
        winerror = 10040

    error = OversizedDatagram("datagram too large")
    s = Session(PROFILE)
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as rx:
        with patch.object(
            socket.socket, "recvfrom", side_effect=[error, OSError("closed")]
        ):
            with pytest.raises(OSError, match="closed"):
                receive(rx, "127.0.0.1", s, None, 1)
    assert s.rejected == 1


def test_xiao_profile_is_explicit() -> None:
    from ci.sensor_boards.xiao_esp32s3 import INPUTS, PINS

    assert PINS["D5"] == 6 and PINS["D10"] == 9
    assert INPUTS == {1, 2, 5, 6, 7, 8, 9}


def test_firmware_input_ceiling_matches_host_profile() -> None:
    from ci.sensor_boards.xiao_esp32s3 import INPUTS

    header = Path(__file__).parents[1] / "sensor_boards" / "xiao_esp32s3.h"
    assert {
        int(match.group(1)) for match in re.finditer(r"case (\d+):", header.read_text())
    } == INPUTS


PULLS = Path(__file__).parent / "fixtures" / "sea_shell_pulls.jsonl"
LABELS = "D0,D1,D4,D5,D8,D9,D10"


def preflight(path: Path) -> int:
    return main(
        [
            "preflight",
            "--device",
            "sea-shell",
            "--allow",
            LABELS,
            "--bias",
            LABELS,
            str(path),
        ]
    )


def test_sea_shell_preflight(capsys: pytest.CaptureFixture[str]) -> None:
    assert preflight(PULLS) == 1
    report = as_object(load_json(capsys.readouterr().out))
    assert report["coupled"] == [["D0", "D1"]]
    assert report["held_low"] == ["D5"]
    assert report["variable"] == ["D10"]
    assert report["snapshots"] == 8700
    assert report["hold"] == ["D0", "D1", "D5"]


@pytest.mark.parametrize(
    "case", ["quiet", "one_way", "mixed_idle", "idle_flip", "other_source"]
)
def test_two_inputs(
    tmp_path: Path, capsys: pytest.CaptureFixture[str], case: str
) -> None:
    path = tmp_path / "two.jsonl"
    # Replay only D0/D1 phases, severing either one or both directions.
    with path.open("w") as out:
        for line in PULLS.read_text().splitlines():
            row = as_object(load_json(line))
            if row["source"] not in ("", "D0", "D1"):
                continue
            high = get_object(row, "high")
            row["high"] = {
                "D0": high["D0"] if case == "one_way" or row["source"] == "D0" else 0,
                "D1": high["D1"] if row["source"] == "D1" else 0,
            }
            counts = get_object(row, "high")
            if case == "mixed_idle" and row["pull"] == "off":
                counts["D0"] = 75
            if case == "idle_flip" and row["pull"] == "off" and out.tell():
                counts["D0"] = 150
            if case == "other_source" and row["source"] == "D1":
                counts["D0"] = 75
            print(json.dumps(row), file=out)
    assert main(
        [
            "preflight",
            "--device",
            "sea-shell",
            "--allow",
            "D0,D1",
            "--bias",
            "D0,D1",
            str(path),
        ]
    ) == int(case != "quiet")
    report = as_object(load_json(capsys.readouterr().out))
    assert report["coupled"] == []
    assert report["one_way"] == ([["D1", "D0"]] if case == "one_way" else [])
    assert report["variable"] == ([] if case in ("quiet", "one_way") else ["D0"])


@pytest.mark.parametrize("bad", ["short", "boot", "count", "order"])
def test_invalid_preflight(tmp_path: Path, bad: str) -> None:
    rows = PULLS.read_text().splitlines()
    if bad == "short":
        rows.pop()
    elif bad == "boot":
        rows[1] = rows[1].replace("a1880d0b", "another")
    elif bad == "count":
        rows[1] = rows[1].replace('"D0":150', '"D0":151')
    else:
        rows[2], rows[3] = rows[3], rows[2]
    path = tmp_path / "bad.jsonl"
    path.write_text("\n".join(rows))
    with pytest.raises(SystemExit) as exc:
        preflight(path)
    assert exc.value.code == 2
