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
    one_transfer: bool = True
    # Strips are sent in groups: how long to capture at least. Every
    # strip is checked in turn.
    span_ms: int = 0
    # A length for each strip, instead of `leds` for all.
    counts: tuple[int, ...] = ()
    # The other strips have WS2813 timing, so they are a group of their own.
    # Only the first strip is checked.
    mixed: bool = False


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
    WireCase(200, lanes=9, span_ms=40),
    WireCase(230, lanes=9, span_ms=45),
    WireCase(200, lanes=16, span_ms=45),
    WireCase(1000, lanes=4, span_ms=110),
    WireCase(1000, lanes=8, span_ms=60, counts=(100, 100, 100, 1000) + (100,) * 4),
    WireCase(700, lanes=6, span_ms=90, counts=(300, 12, 700, 33, 301, 150)),
    # Two timings: used to send nothing for some of the strips (#5769).
    WireCase(100, lanes=2, span_ms=20, mixed=True),
    WireCase(100, lanes=4, span_ms=20, mixed=True),
    # Short memory comes last: the driver's buffers can stay in the middle of
    # the heap afterwards, and a long strip then finds no block of its size.
    # One strip falls back to the ring: the data must be right, and the gap is
    # only reported.
    WireCase(2720, max_block=16 * 1024, one_transfer=False),
    WireCase(1800, max_block=16 * 1024, one_transfer=False),
    WireCase(1000, max_block=16 * 1024, one_transfer=False),
    WireCase(922, max_block=16 * 1024, one_transfer=False),
    WireCase(512, max_block=6 * 1024, one_transfer=False),
    WireCase(308, max_block=6 * 1024, one_transfer=False),
    # Fits one transfer, but not the memory that is left.
    WireCase(300, lanes=8, max_block=32 * 1024, span_ms=60),
)


@dataclass(frozen=True)
class WireVerdict:
    ok: bool
    message: str


def _int(result: JsonObject, key: str) -> int:
    value = result.get(key)
    return int(value) if isinstance(value, (int, float)) else -1


def evaluate(case: WireCase, result: JsonObject, watch: int = 0) -> WireVerdict:
    label = f"{case.lanes} x {case.leds} LEDs"
    if case.counts:
        label = f"{'+'.join(str(n) for n in case.counts)} LEDs"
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
    complete = _int(result, "coveredBits") == _int(result, "wantBits")
    if windows < 1 or good != windows or not complete:
        return WireVerdict(
            False,
            f"{summary}; up to {_int(result, 'worstBadBits')} wrong bits, "
            f"{_int(result, 'coveredBits')} of {_int(result, 'wantBits')} bits checked",
        )
    if not case.one_transfer:
        return WireVerdict(fewest > 1, summary)
    return WireVerdict(fewest == most == 1 and 0 <= low_ns < MAX_LOW_NS, summary)


def extra_pins(case: WireCase, tx: int | None, rx: int | None) -> list[int]:
    """Pins for the strips besides TX. Raises if there are too few."""
    # A forced ring needs a spare pin to make the driver drop its buffer.
    needed = case.lanes - 1 + (1 if case.max_block else 0)
    pins = [pin for pin in SPARE_PINS if pin not in (tx, rx)][:needed]
    if len(pins) < needed:
        raise ValueError(f"{case.lanes} strips need {needed} spare pins")
    return pins


async def run_wire_check(
    ctx: "RunContext", client: "RpcClient", qctx: "QuietContext"
) -> bool:
    """#5779 bench: ring forced, placement x load. Local only."""
    import json
    import os
    from pathlib import Path

    log = Path(os.environ["BENCH_LOG"])
    want = int(os.environ.get("BENCH_FRAMES", "1000"))
    cases = ((1000, 0), (512, 6144), (1000, 16384), (1800, 16384), (2720, 16384))
    loads = [int(x) for x in os.environ.get("BENCH_LOADS", "0,1,2,3").split(",")]
    tx = 5
    for _ in range(10):
        try:
            print("BENCH ping", (await client.send("ping", args=[], timeout=5.0)).data)
            break
        except Exception as e:
            print("BENCH ping failed", type(e).__name__)
    else:
        return False
    for load in loads:
        for leds, block in cases:
            windows = 1 + leds * 24 * 1225 // 1000 // 10000
            rounds = -(-100 // windows)
            done = 0
            goal = want if block else min(want, 200)
            row: dict[str, object] = {}
            while done < goal:
                try:
                    response = await client.send(
                        "parlioWireCheck",
                        args={
                            "txPin": tx,
                            "lanePins": [2] if block else [],
                            "ledCount": leds,
                            "frames": rounds,
                            "maxBlock": block,
                            "load": load,
                        },
                        timeout=120.0,
                    )
                    row = dict(as_object(cast(JsonValue, response.data)))
                except Exception as e:  # recorded; the bench stops below
                    row = {"success": False, "error": f"{type(e).__name__}: {e}"}
                row.update(leds=leds, block=block, load=load)
                with log.open("a") as f:
                    f.write(json.dumps(row) + "\n")
                if not row.get("success"):
                    print("BENCH FAIL", row)
                    if "Rpc" in str(row.get("error")):
                        return False
                    break
                done += rounds * windows
            print("BENCH", row)
    return True
