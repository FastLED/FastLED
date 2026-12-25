"""Verdicts of the PARLIO wire check (FastLED#5803)."""

from __future__ import annotations

import pytest

from ci.autoresearch.args import Args
from ci.autoresearch.parlio_wire import CASES, SPARE_PINS, WireCase, evaluate
from ci.util.json_types import JsonObject


def _result(**changes: str | int | bool) -> JsonObject:
    result: JsonObject = {
        "success": True,
        "driver": "PARLIO",
        "frames": 20,
        "goodFrames": 20,
        "transfers": 1,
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
        {"goodFrames": 19},
        {"coveredBits": 20000},
        {"frames": 0, "goodFrames": 0},
        {"transfers": 3},
        {"longestLowNs": 10_000},
        {"driver": "RMT"},
        {"success": False, "error": "CaptureSetupFailed"},
    ],
)
def test_a_bad_single_transfer_fails(changes: dict[str, str | int | bool]) -> None:
    assert not evaluate(ONE, _result(**changes)).ok


def test_an_empty_answer_fails() -> None:
    assert not evaluate(ONE, {}).ok


def test_a_streamed_frame_reports_its_gap_but_needs_correct_data() -> None:
    gap = {"transfers": 4, "longestLowNs": 44_000}
    verdict = evaluate(STREAMED, _result(**gap))
    assert verdict.ok
    assert "44.0 us" in verdict.message
    assert not evaluate(STREAMED, _result(goodFrames=0, **gap)).ok
    # One transfer means the fallback was not exercised.
    assert not evaluate(STREAMED, _result()).ok


def test_a_strip_of_a_split_frame_is_named_and_must_be_correct() -> None:
    split = WireCase(1000, lanes=3, span_ms=50, counts=(100, 1000, 100))
    assert "100+1000+100 LEDs, strip 2" in evaluate(split, _result(), watch=1).message
    assert evaluate(split, _result(), watch=1).ok
    assert not evaluate(split, _result(worstBadBits=1, goodFrames=19), watch=1).ok


def test_every_case_has_its_pins_and_lengths() -> None:
    assert len(set(SPARE_PINS)) == len(SPARE_PINS)
    for case in CASES:
        assert case.lanes - 1 + (1 if case.max_block else 0) <= len(SPARE_PINS)
        assert not case.counts or len(case.counts) == case.lanes


def test_wire_check_needs_parlio() -> None:
    with pytest.raises(SystemExit):
        Args.parse_args(["esp32c6", "--wire-check"])
