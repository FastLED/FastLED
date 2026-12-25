"""Verdicts of the PARLIO wire check (FastLED#5803)."""

from __future__ import annotations

import pytest

from ci.autoresearch.args import Args
from ci.autoresearch.parlio_wire import (
    CASES,
    SPARE_PINS,
    WireCase,
    evaluate,
    extra_pins,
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
    split = WireCase(1000, lanes=3, span_ms=50, counts=(100, 1000, 100))
    assert "100+1000+100 LEDs, strip 2" in evaluate(split, _result(), watch=1).message
    assert evaluate(split, _result(), watch=1).ok
    assert not evaluate(split, _result(worstBadBits=1, goodWindows=19), watch=1).ok


def test_every_case_has_its_pins_and_lengths() -> None:
    assert len(set(SPARE_PINS)) == len(SPARE_PINS)
    for case in CASES:
        for tx, rx in ((1, 0), (0, 1), (2, 3), (15, 23)):
            pins = extra_pins(case, tx, rx)
            assert not {tx, rx} & set(pins)
        assert not case.counts or len(case.counts) == case.lanes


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
