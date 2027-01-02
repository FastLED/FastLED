"""Verdicts of the PARLIO wire check (FastLED#5803)."""

from __future__ import annotations

import pytest

from ci.autoresearch.args import Args
from ci.autoresearch.context import display_longest_low
from ci.autoresearch.parlio_wire import (
    C6,
    P4,
    ClockedCase,
    WireCase,
    WireChip,
    cases_for,
    chip_for,
    evaluate,
    evaluate_clocked,
    extra_pins,
    skip_bytes,
)
from ci.autoresearch.test_rmt_wifi_stress import mode_error
from ci.util.json_types import JsonObject


def _result(**changes: str | int | bool) -> JsonObject:
    result: JsonObject = {
        "success": True,
        "driver": "PARLIO",
        "windows": 20,
        "goodWindows": 20,
        "minTransfers": 1,
        "maxTransfers": 1,
        "longestLowNs": 1000,
        "worstBadBits": 0,
        "coveredBits": 24000,
        "wantBits": 24000,
        "freeBefore": 200000,
        "freeAfter": 175000,
    }
    result.update(changes)
    return result


ONE = WireCase(1000)
STREAMED = WireCase(1000, max_block=16384, one_transfer=False)


def test_a_correct_single_transfer_passes() -> None:
    assert evaluate(ONE, _result()).ok


@pytest.mark.parametrize(
    "changes",
    [
        {"goodWindows": 19},
        {"coveredBits": 20000},
        {"windows": 0, "goodWindows": 0},
        {"minTransfers": 3, "maxTransfers": 3},
        {"maxTransfers": 3},  # not every sampled frame was one transfer
        {"longestLowNs": 10_000},
        {"driver": "RMT"},
        {"success": False, "error": "CaptureSetupFailed"},
    ],
)
def test_a_bad_single_transfer_fails(changes: JsonObject) -> None:
    assert not evaluate(ONE, _result(**changes)).ok


def test_an_empty_answer_fails() -> None:
    assert not evaluate(ONE, {}).ok


def test_a_streamed_frame_reports_its_gap_but_needs_correct_data() -> None:
    gap = {"minTransfers": 4, "maxTransfers": 4, "longestLowNs": 44_000}
    verdict = evaluate(STREAMED, _result(**gap))
    assert verdict.ok
    assert "44.0 us" in verdict.message
    assert not evaluate(STREAMED, _result(goodWindows=0, **gap)).ok
    # One transfer means the fallback was not exercised.
    assert not evaluate(STREAMED, _result()).ok


def test_a_strip_of_a_split_frame_is_named_and_must_be_correct() -> None:
    split = WireCase(
        1000, lanes=3, span_ms=50, counts=(100, 1000, 100), one_transfer=False
    )
    sent: JsonObject = {"minTransfers": 2, "maxTransfers": 2}
    verdict = evaluate(split, _result(**sent), watch=1)
    assert verdict.ok
    assert "100+1000+100 LEDs, strip 2" in verdict.message
    assert not evaluate(split, _result(goodWindows=19, **sent), watch=1).ok
    assert not evaluate(split, _result(longestLowNs=10_000, **sent), watch=1).ok
    # All strips in one transfer: the split was not exercised.
    assert not evaluate(split, _result(), watch=1).ok


def test_groups_instead_of_one_transfer_need_short_memory() -> None:
    wide = WireCase(169, lanes=9, span_ms=40)
    sent: JsonObject = {"minTransfers": 2, "maxTransfers": 2}
    assert evaluate(wide, _result(largestBefore=62_452, **sent)).ok
    assert not evaluate(wide, _result(largestBefore=106_484, **sent)).ok
    assert not evaluate(wide, _result(**sent)).ok
    assert not evaluate(ONE, _result(largestBefore=1000, **sent)).ok


def test_an_empty_line_says_why() -> None:
    nothing = evaluate(ONE, _result(minTransfers=0, maxTransfers=0, idle=20))
    assert not nothing.ok
    assert "nothing was sent" in nothing.message
    dead = evaluate(ONE, _result(idle=20, idleOutSel=128, idleDriven=0))
    assert not dead.ok
    assert "driven 0" in dead.message


@pytest.mark.parametrize("chip", [C6, P4])
def test_every_case_has_its_pins_and_lengths(chip: WireChip) -> None:
    assert len(set(chip.spare_pins)) == len(chip.spare_pins)
    for case in cases_for(chip):
        for tx, rx in ((1, 0), (0, 1), (2, 3), (5, 6), (15, 23)):
            pins = extra_pins(case, tx, rx, chip)
            assert not {tx, rx} & set(pins)
        assert not case.counts or len(case.counts) == case.lanes


def test_a_p4_skips_old_samples_but_keeps_the_head_of_a_short_frame() -> None:
    assert skip_bytes(WireCase(1000), P4) == 512
    assert skip_bytes(WireCase(169, lanes=9, span_ms=40), P4) == 512
    assert skip_bytes(WireCase(308), P4) == 64
    assert {skip_bytes(case, C6) for case in cases_for(C6)} == {64}


def test_strips_sent_in_pieces_on_a_p4_report_their_gap_but_need_correct_data() -> None:
    assert chip_for("esp32p4") is P4
    assert chip_for("esp32c6") is chip_for(None) is C6
    wide = WireCase(256, lanes=16, span_ms=15, one_transfer=False)
    assert wide in cases_for(P4)
    pieces: JsonObject = {
        "minTransfers": 3,
        "maxTransfers": 3,
        "longestLowNs": 29_500,
    }
    verdict = evaluate(wide, _result(**pieces), chip=P4)
    assert verdict.ok
    assert "29.5 us" in verdict.message
    assert not evaluate(wide, _result(**pieces)).ok  # a C6 sends groups
    assert not evaluate(wide, _result(goodWindows=19, **pieces), chip=P4).ok
    assert not evaluate(wide, _result(), chip=P4).ok  # was not in pieces
    fits = WireCase(169, lanes=9, span_ms=40)
    assert not evaluate(fits, _result(longestLowNs=10_000), chip=P4).ok
    timings = WireCase(100, lanes=2, span_ms=20, one_transfer=False, mixed=True)
    groups: JsonObject = {**pieces, "minTransfers": 2, "maxTransfers": 2}
    assert not evaluate(timings, _result(**groups), chip=P4).ok


def test_a_frame_that_ended_late_fails() -> None:
    good = {"minTransfers": 4, "maxTransfers": 4}
    assert evaluate(STREAMED, _result(**good, lateFrames=0)).ok
    verdict = evaluate(STREAMED, _result(**good, lateFrames=1))
    assert not verdict.ok
    assert "1 frame(s) cut short" in verdict.message


def test_wire_check_needs_parlio() -> None:
    with pytest.raises(SystemExit):
        Args.parse_args(["esp32c6", "--wire-check"])


@pytest.mark.parametrize(
    "mode", ["--rpc-smoke", "--simd", "--fft", "--net", "--ble", "--usb-console"]
)
def test_modes_that_would_skip_the_wire_check_are_refused(mode: str) -> None:
    Args.parse_args(["esp32c6", "--parlio", "--wire-check"])
    with pytest.raises(SystemExit):
        Args.parse_args(["esp32c6", "--parlio", "--wire-check", mode])


def test_a_stress_run_in_another_mode_is_no_pass() -> None:
    rmt: JsonObject = {"driver": "RMT"}
    parlio: JsonObject = {"driver": "PARLIO", "extraWs2813": True}
    assert mode_error(rmt, parlio=False, extra_ws2813=False) is None
    assert mode_error(parlio, parlio=True, extra_ws2813=True) is None
    assert mode_error(rmt, parlio=True, extra_ws2813=False) is not None
    # Firmware that does not know the option leaves it out of the answer.
    assert mode_error({"driver": "PARLIO"}, parlio=True, extra_ws2813=True) is not None


@pytest.mark.parametrize(
    ("setup_ns", "good", "ok"),
    [
        (500, 20, True),
        (0, 20, False),
        (500, 19, False),
        (249, 20, False),
        (250, 20, True),
    ],
)
def test_clocked_data_must_be_set_up_before_the_edge(
    setup_ns: int, good: int, ok: bool
) -> None:
    result = _result(minSetupNs=setup_ns, frames=20, goodFrames=good, wantBits=100 * 24)
    assert evaluate_clocked(ClockedCase(100, 1_000_000), result).ok is ok


def test_a_clocked_strip_is_sent_in_pieces_only_when_asked() -> None:
    good = {
        "minSetupNs": 80,
        "frames": 20,
        "goodFrames": 20,
        "wantBits": 256 * 24,
    }
    whole, pieces = ClockedCase(256, 6_000_000), ClockedCase(256, 6_000_000, 2048)
    for transfers in (1, 3):
        result = _result(minTransfers=transfers, **good)
        assert evaluate_clocked(whole, result).ok is (transfers == 1)
        assert evaluate_clocked(pieces, result).ok is (transfers > 1)


@pytest.mark.parametrize(
    ("leds", "want_bytes"),
    [
        (100, 4 + 400 + 16),
        (256, 4 + 1024 + 36),
        (520, 4 + 2080 + 68),
    ],
)
def test_an_apa102_frame_needs_its_start_and_end(leds: int, want_bytes: int) -> None:
    case = ClockedCase(leds, 0, chipset="apa102")
    good = {"minSetupNs": 75, "frames": 20, "goodFrames": 20, "clockHz": 6_000_000}
    assert evaluate_clocked(case, _result(wantBits=want_bytes * 8, **good)).ok
    # One 32-bit word less in the end frame.
    assert not evaluate_clocked(case, _result(wantBits=(want_bytes - 4) * 8, **good)).ok


@pytest.mark.parametrize(
    ("chipset", "low_us", "ok"),
    [
        ("ws2801", 30, True),
        ("ws2801", 600, False),  # latched half a frame
        ("apa102", 600, True),
        ("apa102", 0, False),  # not measured
    ],
)
def test_a_long_pause_splits_only_a_ws2801_frame(
    chipset: str, low_us: int, ok: bool
) -> None:
    case = ClockedCase(256, 6_000_000, 2048, chipset=chipset)
    result = _result(
        minSetupNs=75,
        frames=20,
        goodFrames=20,
        minTransfers=3,
        wantBits=case.wire_bits(),
        longestLowNs=low_us * 1000,
    )
    assert evaluate_clocked(case, result).ok is ok


@pytest.mark.parametrize(
    ("result", "expected"),
    [
        ({}, ""),
        ({"longestLowNs": 1_100}, "   Longest LOW in a frame: 1.1 us"),
        ({"longestLowNs": 24_000}, "WARNING: Longest LOW in a frame: 24.0 us"),
    ],
)
def test_a_gap_that_the_decoder_accepts_is_reported(
    result: dict[str, int], expected: str, capsys: pytest.CaptureFixture[str]
) -> None:
    display_longest_low(result)
    out = capsys.readouterr().out
    assert expected in out and bool(out) is bool(expected)
    assert ("WARNING" in out) is ("WARNING" in expected)
