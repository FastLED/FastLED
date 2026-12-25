"""Bit-by-bit check of long PARLIO frames on the wire (FastLED#5803).

A frame that fits one DMA transfer has no idle time inside it. A longer one, or
one for which no large enough buffer is free, is sent in pieces, and the line
stays LOW until an interrupt starts the next piece. The device's
``parlioWireCheck`` samples the TX pin, compares every bit with the LED data and
returns the longest LOW; this module picks the cases and judges them.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import TYPE_CHECKING, cast

from colorama import Fore, Style

from ci.util.json_types import JsonObject, JsonValue, as_object, get_bool, get_str


if TYPE_CHECKING:
    from ci.autoresearch.context import QuietContext, RunContext
    from ci.rpc_client import RpcClient


# Pass limit from the issue. A normal bit is LOW for about 1.1 us at most.
MAX_LOW_NS = 10_000
ROUNDS = 5  # passes over all capture windows of a frame
RPC_TIMEOUT_S = 30.0

# ESP32-C6 GPIOs for the strips that are not captured. The pins in use, flash,
# USB, UART0 and the boot button are left out.
SPARE_PINS = (2, 3, 6, 7, 10, 11, 18, 19, 20, 21, 22, 23)


@dataclass(frozen=True)
class WireCase:
    leds: int
    lanes: int = 1
    # Largest free DMA block to leave; 0 leaves the heap alone.
    max_block: int = 0
    one_transfer: bool = True


CASES = (
    # The lengths that failed first (#5805). max_block forces the ring: there
    # the data must be right, and the gap is only reported.
    WireCase(1000),
    WireCase(1000, max_block=16 * 1024, one_transfer=False),
    WireCase(1800),
    WireCase(1800, max_block=16 * 1024, one_transfer=False),
    WireCase(2720),
    WireCase(2720, max_block=16 * 1024, one_transfer=False),
    WireCase(922),
    WireCase(922, max_block=16 * 1024, one_transfer=False),
    WireCase(512),
    WireCase(512, max_block=6 * 1024, one_transfer=False),
    WireCase(308),
    WireCase(308, max_block=6 * 1024, one_transfer=False),
    WireCase(300),
    WireCase(100),
    WireCase(1000, lanes=2),
    WireCase(600, lanes=4),
    WireCase(300, lanes=8),
    # Refused by ESP-IDF before #5803. Too wide for one transfer.
    WireCase(200, lanes=9, one_transfer=False),
)


@dataclass(frozen=True)
class WireVerdict:
    ok: bool
    message: str


def _int(result: JsonObject, key: str) -> int:
    value = result.get(key)
    return int(value) if isinstance(value, (int, float)) else -1


def evaluate(case: WireCase, result: JsonObject) -> WireVerdict:
    label = f"{case.lanes} x {case.leds} LEDs"
    if case.max_block:
        label += f", no free block over {case.max_block} bytes"
    if not get_bool(result, "success"):
        return WireVerdict(False, f"{label}: {get_str(result, 'error', 'no result')}")
    if get_str(result, "driver") != "PARLIO":
        return WireVerdict(False, f"{label}: ran on {get_str(result, 'driver')!r}")

    frames, good = _int(result, "frames"), _int(result, "goodFrames")
    transfers, low_ns = _int(result, "transfers"), _int(result, "longestLowNs")
    summary = (
        f"{label}: {good}/{frames} frames correct, {transfers} transfer(s), "
        f"longest LOW {low_ns / 1000:.1f} us, show() {_int(result, 'maxShowUs')} us, "
        f"DMA heap free {_int(result, 'freeBefore')} -> {_int(result, 'freeAfter')}"
    )
    complete = _int(result, "coveredBits") == _int(result, "wantBits")
    if frames < 1 or good != frames or not complete:
        return WireVerdict(
            False,
            f"{summary}; up to {_int(result, 'worstBadBits')} wrong bits, "
            f"{_int(result, 'coveredBits')} of {_int(result, 'wantBits')} bits checked",
        )
    if not case.one_transfer:
        return WireVerdict(transfers > 1, summary)
    return WireVerdict(transfers == 1 and 0 <= low_ns < MAX_LOW_NS, summary)


async def run_wire_check(
    ctx: "RunContext", client: "RpcClient", qctx: "QuietContext"
) -> bool:
    """Run every case. True = pass."""
    print("\nPARLIO wire check (FastLED#5803)")
    tx, rx = ctx.effective_tx_pin, ctx.effective_rx_pin
    spare = [pin for pin in SPARE_PINS if pin not in (tx, rx)]
    passed = True
    for case in CASES:
        response = await client.send(
            "parlioWireCheck",
            args={
                "txPin": tx,
                # A forced ring needs a spare pin to make the driver drop its buffer.
                "lanePins": spare[: 1 if case.max_block else case.lanes - 1],
                "ledCount": case.leds,
                "frames": ROUNDS,
                "maxBlock": case.max_block,
            },
            timeout=RPC_TIMEOUT_S,
        )
        verdict = evaluate(case, as_object(cast(JsonValue, response.data)))
        color = Fore.GREEN if verdict.ok else Fore.RED
        print(f"{color}{verdict.message}{Style.RESET_ALL}")
        qctx.emit(
            f"{'PARLIO WIRE' if verdict.ok else 'FAILURE class=parlio-wire'} "
            f"{verdict.message}"
        )
        passed = passed and verdict.ok
    return passed
