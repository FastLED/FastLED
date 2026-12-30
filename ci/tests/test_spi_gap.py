"""Tests for the AutoResearch SPI chunk-gap verdict (FastLED#2304)."""

from __future__ import annotations

import pytest

from ci.autoresearch.args import SKIPS_DRIVER_TESTS_FLAGS, Args
from ci.autoresearch.spi_gap import CASES, CHUNK_US, GapCase, evaluate
from ci.util.json_types import JsonObject


ONE_CHUNK, TWO_CHUNKS, BUSY, THREE_CHUNKS, _ = CASES
ARM_US = TWO_CHUNKS.arm_us
PAST_BOUNDARY_US = int(CHUNK_US) - ARM_US + 5000


def _result(gaps_ns: list[int], span_us: int = PAST_BOUNDARY_US) -> JsonObject:
    return {
        "success": True,
        "driver": "SPI",
        "networkActive": False,
        "wifiScans": 0,
        "limitNs": 3_000_000,
        "armedUs": [ARM_US + 300 for _ in gaps_ns],
        "spanUs": [span_us for _ in gaps_ns],
        "gapNs": list(gaps_ns),
        "gapAtUs": [int(CHUNK_US) for _ in gaps_ns],
        "idleMidFrame": [0 for _ in gaps_ns],
        "truncated": [0 for _ in gaps_ns],
        "lineIdle": [0 for _ in gaps_ns],
        "captureOk": [1 for _ in gaps_ns],
    }


def test_short_gap_passes_and_is_reported() -> None:
    verdict = evaluate(TWO_CHUNKS, False, _result([20_000, 30_000, 40_000]))
    assert verdict.ok
    assert "20.0/30.0/40.0 us" in verdict.message


def test_one_frame_at_the_reset_time_fails() -> None:
    verdict = evaluate(TWO_CHUNKS, False, _result([10_000] * 9 + [50_000]))
    assert not verdict.ok
    assert "1 of 10 frames >= 50 us" in verdict.message


def test_capture_ending_at_the_boundary_is_an_over_limit_gap() -> None:
    """The receiver gives up on a long LOW, so the gap itself is not in gapNs."""
    at_boundary = int(CHUNK_US) - ARM_US - 300
    stopped = _result([900] * 4, at_boundary)
    stopped["idleMidFrame"] = [1] * 4
    verdict = evaluate(TWO_CHUNKS, False, stopped)
    assert not verdict.ok
    assert ">=3000.0 us" in verdict.message


def test_full_buffer_near_the_boundary_is_not_a_gap() -> None:
    """Low heap shortens the capture; its end alone is no evidence of a LOW."""
    truncated = _result([800] * 4, 2_400)
    truncated["truncated"] = [1] * 4
    verdict = evaluate(TWO_CHUNKS, False, truncated)
    assert "0 of 4 captures usable" in verdict.message
    # The receiver may still stop on a later LOW, after the buffer filled.
    truncated["idleMidFrame"] = [1] * 4
    verdict = evaluate(TWO_CHUNKS, False, truncated)
    assert "0 of 4 captures usable" in verdict.message


def test_capture_armed_on_a_silent_line_proves_nothing() -> None:
    stalled = _result([1_000] * 4)
    stalled["lineIdle"] = [1] * 4
    assert "0 of 4 captures usable" in evaluate(TWO_CHUNKS, False, stalled).message


def test_second_boundary_is_judged_at_its_own_time() -> None:
    first = _result([600_000] * 4)
    assert "0 of 4 captures usable" in evaluate(THREE_CHUNKS, False, first).message
    second = _result([600_000] * 4)
    second["armedUs"] = [THREE_CHUNKS.arm_us + 300] * 4
    second["gapAtUs"] = [int(2 * CHUNK_US)] * 4
    assert "4 >= 280 us" in evaluate(THREE_CHUNKS, False, second).message


def test_silence_is_expected_only_where_long_strips_are_refused() -> None:
    silent = _result([0] * 4, 0)
    silent["lineIdle"] = [1] * 4
    assert evaluate(TWO_CHUNKS, False, silent, refuses_long=True).ok
    assert not evaluate(TWO_CHUNKS, False, silent).ok
    assert not evaluate(ONE_CHUNK, False, silent, refuses_long=True).ok
    # A gap still fails there.
    gap = _result([600_000] * 4)
    assert not evaluate(TWO_CHUNKS, False, gap, refuses_long=True).ok


def test_a_failed_capture_is_no_proof_that_the_strip_was_refused() -> None:
    silent = _result([0] * 4, 0)
    silent["lineIdle"] = [1] * 4
    for key, value in (
        ("captureOk", [1, 1, 0, 1]),  # the receiver or the driver failed once
        ("captureOk", []),  # older firmware
        ("lineIdle", [1, 1, 0, 1]),  # something was sent
    ):
        broken: JsonObject = {**silent, key: list(value)}
        assert not evaluate(TWO_CHUNKS, False, broken, refuses_long=True).ok


@pytest.mark.parametrize("name", ["simd", "net", "usb_console"])
def test_spi_gap_rejects_modes_that_skip_it(
    name: str, capsys: pytest.CaptureFixture[str]
) -> None:
    assert name in SKIPS_DRIVER_TESTS_FLAGS
    mode = "--" + name.replace("_", "-")
    assert Args.parse_args(["esp32c6", "--spi", "--spi-gap"]).spi_gap
    with pytest.raises(SystemExit):
        Args.parse_args(["esp32c6", "--spi", "--spi-gap", mode])
    assert f"--spi-gap would not run with: {mode}" in capsys.readouterr().err


def test_capture_ending_before_the_boundary_proves_nothing() -> None:
    verdict = evaluate(TWO_CHUNKS, False, _result([900] * 4, 500))
    assert not verdict.ok
    assert "0 of 4 captures usable" in verdict.message


def test_gap_counts_even_when_the_buffer_fills_just_after_it() -> None:
    full = int(CHUNK_US) - ARM_US + 300
    verdict = evaluate(TWO_CHUNKS, False, _result([590_000] * 4, full))
    assert not verdict.ok
    assert "590.0/590.0/590.0 us" in verdict.message


def test_some_lost_captures_are_reported_but_most_must_be_usable() -> None:
    result = _result([20_000] * 10)
    result["spanUs"] = [500] * 4 + [PAST_BOUNDARY_US] * 6
    result["gapAtUs"] = [ARM_US] * 4 + [int(CHUNK_US)] * 6
    verdict = evaluate(TWO_CHUNKS, False, result)
    assert verdict.ok
    assert "4 captures lost" in verdict.message
    result["spanUs"] = [500] * 6 + [PAST_BOUNDARY_US] * 4
    result["gapAtUs"] = [ARM_US] * 6 + [int(CHUNK_US)] * 4
    assert not evaluate(TWO_CHUNKS, False, result).ok


def test_capture_armed_after_the_boundary_proves_nothing() -> None:
    late = _result([1_050] * 4)
    late["armedUs"] = [int(CHUNK_US) + 4000 for _ in range(4)]
    assert "0 of 4 captures usable" in evaluate(TWO_CHUNKS, False, late).message


def test_busy_loop_gap_is_reported_without_failing() -> None:
    verdict = evaluate(BUSY, False, _result([300_000] * 4))
    assert verdict.ok
    assert "4 >= 280 us" in verdict.message


def test_one_chunk_control_must_show_no_gap() -> None:
    assert evaluate(ONE_CHUNK, False, _result([900] * 4)).ok
    assert not evaluate(ONE_CHUNK, False, _result([5_000] * 4)).ok


def test_wrong_wifi_state_or_driver_is_rejected() -> None:
    stale = _result([900])
    stale["networkActive"] = True
    assert not evaluate(TWO_CHUNKS, False, stale).ok
    assert "no Wi-Fi scan" in evaluate(TWO_CHUNKS, True, stale).message
    wrong = _result([900])
    wrong["driver"] = "RMT"
    assert not evaluate(TWO_CHUNKS, False, wrong).ok


def test_chunk_boundary_is_past_682_leds() -> None:
    assert not GapCase("last", 682).crosses_chunk
    assert GapCase("first", 683).crosses_chunk
