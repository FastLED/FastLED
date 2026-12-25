"""Sampled check of long PARLIO frames on the wire (FastLED#5803).

A frame that fits one DMA transfer has no idle time inside it. A longer one, or
one for which no large enough buffer is free, is sent in pieces, and the line
stays LOW until an interrupt starts the next piece. The device's
``parlioWireCheck`` samples the TX pin, compares every bit with the LED data and
returns the longest LOW; this module picks the cases and judges them.

One capture is shorter than a long frame. Each frame is therefore sampled in one
window, and the windows of a round cover every bit position between them. A pass
means that every sampled window was right, not that every frame was: a rare fault
outside the window of its own frame goes unseen.

Strips that do not fit one transfer together are sent in groups. For those the
capture spans the whole frame, once for every strip, so that a pulse on a strip
that is waiting for its turn is found as well.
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

# ESP32-C6 GPIOs for the strips that are not captured. Flash, USB and the boot
# button are left out. Two more than needed, since TX and RX may be among them.
SPARE_PINS = (2, 3, 6, 7, 10, 11, 18, 19, 20, 21, 22, 23, 15, 16, 17, 0, 1)


@dataclass(frozen=True)
class WireCase:
    leds: int
    lanes: int = 1
    # Largest free DMA block to leave; 0 leaves the heap alone.
    max_block: int = 0
    # False: in groups of strips, or one strip in pieces.
    one_transfer: bool = True
    # How long to capture at least, if strips can be sent in groups. Every
    # strip is checked in turn.
    span_ms: int = 0
    # A length for each strip, instead of `leds` for all.
    counts: tuple[int, ...] = ()
    # The other strips have WS2813 timing, so they are a group of their own.
    # Only the first strip is checked.
    mixed: bool = False
    # Use the pin as a plain GPIO before each frame, as other code might.
    take_pin: bool = False


CASES = (
    # The lengths that failed first (#5805).
    WireCase(2720),
    WireCase(1800),
    WireCase(1000),
    WireCase(922),
    WireCase(512),
    WireCase(308),
    WireCase(300),
    WireCase(100),
    WireCase(1000, lanes=2, span_ms=80),
    WireCase(600, lanes=4, span_ms=60),
    WireCase(300, lanes=8, span_ms=50),
    WireCase(169, lanes=9, span_ms=40),
    # Always sent in groups; the ones above only when memory is short.
    WireCase(200, lanes=9, span_ms=40, one_transfer=False),
    WireCase(230, lanes=9, span_ms=45, one_transfer=False),
    WireCase(200, lanes=16, span_ms=45, one_transfer=False),
    WireCase(1000, lanes=4, span_ms=110, one_transfer=False),
    WireCase(
        1000,
        lanes=8,
        span_ms=60,
        one_transfer=False,
        counts=(100, 100, 100, 1000) + (100,) * 4,
    ),
    WireCase(
        700,
        lanes=6,
        span_ms=90,
        one_transfer=False,
        counts=(300, 12, 700, 33, 301, 150),
    ),
    # Two timings: used to send nothing for some of the strips (#5769).
    WireCase(100, lanes=2, span_ms=20, one_transfer=False, mixed=True),
    WireCase(100, lanes=4, span_ms=20, one_transfer=False, mixed=True),
    # One strip falls back to the ring: the data must be right, and the gap is
    # only reported.
    WireCase(2720, max_block=16 * 1024, one_transfer=False),
    WireCase(1800, max_block=16 * 1024, one_transfer=False),
    WireCase(1000, max_block=16 * 1024, one_transfer=False),
    WireCase(922, max_block=16 * 1024, one_transfer=False),
    WireCase(512, max_block=6 * 1024, one_transfer=False),
    WireCase(308, max_block=6 * 1024, one_transfer=False),
    # Fits one transfer, but not the memory that is left.
    WireCase(300, lanes=8, max_block=32 * 1024, span_ms=60, one_transfer=False),
    # Took no pulse before #5841: the output was not set up again.
    WireCase(300, take_pin=True),
)


@dataclass(frozen=True)
class WireVerdict:
    ok: bool
    message: str


def _int(result: JsonObject, key: str) -> int:
    value = result.get(key)
    return int(value) if isinstance(value, (int, float)) else -1


def block_needed(case: WireCase) -> int:
    """Largest free block that surely holds the frame as one transfer."""
    width = next(w for w in (1, 2, 4, 8, 16) if w >= case.lanes)
    # The driver also copies the LED data, perhaps into the same block.
    return case.leds * 24 * width + case.leds * 3 * case.lanes + 1024


def evaluate(case: WireCase, result: JsonObject, watch: int = 0) -> WireVerdict:
    label = f"{case.lanes} x {case.leds} LEDs"
    if case.counts:
        label = f"{'+'.join(str(n) for n in case.counts)} LEDs"
    if case.take_pin:
        label += ", pin used by other code before each frame"
    if case.mixed:
        label += ", two timings, only strip 1 captured"
    if case.span_ms:
        label += f", strip {watch + 1}"
    if case.max_block:
        label += f", no free block over {case.max_block} bytes"
    if not get_bool(result, "success"):
        return WireVerdict(False, f"{label}: {get_str(result, 'error', 'no result')}")
    if get_str(result, "driver") != "PARLIO":
        return WireVerdict(False, f"{label}: ran on {get_str(result, 'driver')!r}")

    windows, good = _int(result, "windows"), _int(result, "goodWindows")
    fewest, most = _int(result, "minTransfers"), _int(result, "maxTransfers")
    transfers = str(most) if fewest == most else f"{fewest} to {most}"
    low_ns = _int(result, "longestLowNs")
    summary = (
        f"{label}: {good}/{windows} sampled windows correct, {transfers} transfer(s), "
        f"longest LOW {low_ns / 1000:.1f} us, show() {_int(result, 'maxShowUs')} us, "
        f"frame {_int(result, 'frameUs')} us, "
        f"DMA heap free {_int(result, 'freeBefore')} -> {_int(result, 'freeAfter')}"
    )
    late = _int(result, "lateFrames")
    if late > 0:
        return WireVerdict(
            False, f"{summary}; {late} frame(s) cut short, the next piece came too late"
        )
    if most == 0:
        return WireVerdict(False, f"{summary}; nothing was sent, memory is short")
    if windows > 0 and _int(result, "idle") == windows:
        return WireVerdict(
            False,
            f"{summary}; no pulse on the pin, output signal "
            f"{_int(result, 'idleOutSel')}, driven {_int(result, 'idleDriven')}",
        )
    complete = _int(result, "coveredBits") == _int(result, "wantBits")
    if windows < 1 or good != windows or not complete:
        return WireVerdict(
            False,
            f"{summary}; up to {_int(result, 'worstBadBits')} wrong bits, "
            f"{_int(result, 'coveredBits')} of {_int(result, 'wantBits')} bits checked",
        )
    if case.one_transfer:
        # Several strips may go in groups, but only if memory is short.
        largest = _int(result, "largestBefore")
        short = case.lanes > 1 and 0 < largest < block_needed(case)
        ok = fewest == most == 1 or (short and fewest > 1)
    else:
        ok = fewest > 1
    # Only the pieces of one strip have a gap between them.
    if case.one_transfer or case.lanes > 1:
        ok = ok and 0 <= low_ns < MAX_LOW_NS
    return WireVerdict(ok, summary)


def extra_pins(case: WireCase, tx: int | None, rx: int | None) -> list[int]:
    """Pins for the strips besides TX. Raises if there are too few."""
    needed = case.lanes - 1
    pins = [pin for pin in SPARE_PINS if pin not in (tx, rx)][:needed]
    if len(pins) < needed:
        raise ValueError(f"{case.lanes} strips need {needed} spare pins")
    return pins


async def run_wire_check(
    ctx: "RunContext", client: "RpcClient", qctx: "QuietContext"
) -> bool:
    """Run every case. True = pass."""
    print("\nPARLIO wire check (FastLED#5803)")
    tx, rx = ctx.effective_tx_pin, ctx.effective_rx_pin
    passed = True
    for case in CASES:
        lane_pins: list[JsonValue] = [*extra_pins(case, tx, rx)]
        for watch in range(case.lanes if case.span_ms and not case.mixed else 1):
            response = await client.send(
                "parlioWireCheck",
                args={
                    "txPin": tx,
                    "lanePins": lane_pins,
                    "ledCount": case.leds,
                    "ledCounts": list(case.counts),
                    "watch": watch,
                    "spanMs": case.span_ms,
                    "frames": ROUNDS,
                    "maxBlock": case.max_block,
                    "mixedTiming": case.mixed,
                    "takePin": case.take_pin,
                },
                timeout=RPC_TIMEOUT_S,
            )
            verdict = evaluate(case, as_object(cast(JsonValue, response.data)), watch)
            color = Fore.GREEN if verdict.ok else Fore.RED
            print(f"{color}{verdict.message}{Style.RESET_ALL}")
            qctx.emit(
                f"{'PARLIO WIRE' if verdict.ok else 'FAILURE class=parlio-wire'} "
                f"{verdict.message}"
            )
            passed = passed and verdict.ok
    return passed
