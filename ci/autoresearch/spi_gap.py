"""Idle time between the SPI clockless driver's DMA chunks (FastLED#2304).

The ESP32 SPI driver sends a frame in chunks of 2048 LED data bytes (682.67
RGB LEDs). While the next chunk is late the data line stays LOW, and a strip
that sees LOW for its whole reset time shows a torn frame. The device's
``spiGapBench`` captures the wire around the first chunk boundary and returns
the longest LOW of every frame; this module picks the cases and judges them.

Cases:
  * ``one-chunk``: 600 LEDs, no boundary. Proves the bench reports no gap when
    there is none.
  * ``two-chunks``: 1000 LEDs, FastLED serviced all the time (``wait()``).
  * ``busy-loop``: 1000 LEDs, the sketch works for 30 ms after ``show()``
    without servicing FastLED. Reported, but it does not fail the run.
  * ``three-chunks`` and ``busy-three``: the same at the second boundary, with
    1500 LEDs. ESP32-S3 and C3 queue two chunks ahead, so there the third is the
    first one that has to wait for FastLED.

``--wifi-load`` repeats them with a SoftAP up and channel scans running. There
is no HTTP traffic. The no-Wi-Fi pass goes first because Wi-Fi stays up.
"""

from __future__ import annotations

from dataclasses import dataclass
from typing import TYPE_CHECKING, cast

from colorama import Fore, Style

from ci.util.json_types import JsonObject, JsonValue, as_object, get_bool, get_str


if TYPE_CHECKING:
    from ci.autoresearch.context import QuietContext, RunContext
    from ci.rpc_client import RpcClient


# 16384-byte staging buffer, 8 SPI bytes per LED data byte.
CHUNK_BYTES = 2048
# WS2812B-V5 bits are 1225 ns; the SPI clock divider makes that 1200 ns.
BIT_US = 1.2
CHUNK_US = CHUNK_BYTES * 8 * BIT_US
# How far the real boundary may be from that time after show() returns. A C6 is
# up to 1.1 ms early, because sending starts before show() returns.
BOUNDARY_SLACK_US = 1500
ARM_BEFORE_US = 3000

FRAME_KEYS = (
    "armedUs",
    "spanUs",
    "gapNs",
    "gapAtUs",
    "idleMidFrame",
    "truncated",
    "lineIdle",
)

# The longest LOW inside normal data is one bit's LOW, under 1.3 us.
NO_GAP_NS = 2_000
# Reset time of the original WS2812. WS2812B-V5 needs 280 us.
RESET_NS = 50_000
V5_RESET_NS = 280_000

RPC_TIMEOUT_S = 60.0


@dataclass(frozen=True)
class GapCase:
    name: str
    leds: int
    busy_us: int = 0
    informational: bool = False
    boundary: int = 1  # which chunk boundary to look at

    @property
    def crosses_chunk(self) -> bool:
        return self.leds * 3 > CHUNK_BYTES

    @property
    def boundary_us(self) -> float:
        return self.boundary * CHUNK_US

    @property
    def arm_us(self) -> int:
        return int(self.boundary_us) - ARM_BEFORE_US if self.crosses_chunk else 11_000


CASES = (
    GapCase("one-chunk", 600),
    GapCase("two-chunks", 1000),
    GapCase("busy-loop", 1000, busy_us=30_000, informational=True),
    GapCase("three-chunks", 1500, boundary=2),
    GapCase("busy-three", 1500, busy_us=50_000, informational=True, boundary=2),
)


@dataclass(frozen=True)
class GapVerdict:
    ok: bool
    message: str


def _ints(result: JsonObject, key: str) -> list[int]:
    value = result.get(key)
    if not isinstance(value, list):
        return []
    return [int(v) for v in value if isinstance(v, (int, float))]


def frame_gaps(case: GapCase, result: JsonObject) -> list[int | None]:
    """Gap of each frame in ns, or None when the capture proves nothing.

    The receiver stops at a LOW longer than ``limitNs``. A capture that ends at
    the chunk boundary is a gap of at least that length, but only if the device
    saw the receiver stop there (``idleMidFrame``) and the capture buffer had not
    filled up before (``truncated``). Any other capture that misses the boundary
    proves nothing, and so does one armed while the line was silent
    (``lineIdle``).
    """
    limit = result.get("limitNs")
    limit_ns = int(limit) if isinstance(limit, (int, float)) else 0
    gaps: list[int | None] = []
    boundary = case.boundary_us
    armed_us, span_us, gap_ns, gap_at_us, idles, truncations, line_idles = (
        _ints(result, key) for key in FRAME_KEYS
    )
    times = zip(armed_us, span_us, gap_ns, gap_at_us, strict=True)
    flags = zip(idles, truncations, line_idles, strict=True)
    for (armed, span, gap, gap_at), (idle, truncated, line_idle) in zip(
        times, flags, strict=True
    ):
        end = armed + span
        at_boundary = abs(gap_at - boundary) <= BOUNDARY_SLACK_US
        if span == 0 or line_idle or armed > boundary - BOUNDARY_SLACK_US:
            gaps.append(None)
        elif not case.crosses_chunk:
            gaps.append(gap)
        elif gap >= NO_GAP_NS and at_boundary:
            gaps.append(gap)
        elif end > boundary + BOUNDARY_SLACK_US:
            gaps.append(gap)
        elif idle and not truncated and end >= boundary - BOUNDARY_SLACK_US:
            gaps.append(max(limit_ns, gap))
        else:
            gaps.append(None)
    return gaps


def nothing_was_sent(result: JsonObject) -> bool:
    """True if every frame has a working capture of a silent line."""
    spans, line_idles, captures_ok = (
        _ints(result, key) for key in ("spanUs", "lineIdle", "captureOk")
    )
    return (
        len(spans) == len(line_idles) == len(captures_ok) > 0
        and not any(spans)
        and all(line_idles)
        and all(captures_ok)
    )


def evaluate(
    case: GapCase, wifi: bool, result: JsonObject, refuses_long: bool = False
) -> GapVerdict:
    """Judge one case. ``refuses_long``: the chip sends no strip over one chunk."""
    label = f"{case.name} {case.leds} LEDs, Wi-Fi {'scanning' if wifi else 'off'}"
    if not get_bool(result, "success"):
        return GapVerdict(False, f"{label}: {get_str(result, 'error', 'no result')}")
    if get_str(result, "driver") != "SPI":
        return GapVerdict(False, f"{label}: ran on {get_str(result, 'driver')!r}")
    if get_bool(result, "networkActive") != wifi:
        return GapVerdict(False, f"{label}: Wi-Fi was not in that state; reset first")
    scans = result.get("wifiScans")
    if wifi and not scans:
        return GapVerdict(
            False,
            f"{label}: no Wi-Fi scan started (esp_err {result.get('wifiScanError')})",
        )

    if refuses_long and case.crosses_chunk and nothing_was_sent(result):
        return GapVerdict(True, f"{label}: not sent, too long for SPI on this chip")

    frames = frame_gaps(case, result)
    gaps = sorted(g for g in frames if g is not None)
    lost = len(frames) - len(gaps)
    # Wi-Fi interrupts cost the receiver some captures; the rest still count.
    if not gaps or lost * 2 > len(frames):
        return GapVerdict(
            False, f"{label}: only {len(gaps)} of {len(frames)} captures usable"
        )
    limit = result.get("limitNs")
    capped = isinstance(limit, (int, float)) and gaps[-1] >= limit
    summary = (
        f"{label}: longest LOW min/median/max "
        f"{gaps[0] / 1000:.1f}/{gaps[len(gaps) // 2] / 1000:.1f}/"
        f"{'>=' if capped else ''}{gaps[-1] / 1000:.1f} us; "
        f"{sum(g >= RESET_NS for g in gaps)} of {len(gaps)} frames >= 50 us, "
        f"{sum(g >= V5_RESET_NS for g in gaps)} >= 280 us; {lost} captures lost"
    )
    if not case.crosses_chunk:
        return GapVerdict(gaps[-1] < NO_GAP_NS, summary)
    return GapVerdict(case.informational or gaps[-1] < RESET_NS, summary)


async def run_spi_gap(
    ctx: "RunContext", client: "RpcClient", qctx: "QuietContext", wifi_load: bool
) -> bool:
    """Run every case, then again under Wi-Fi load if asked. True = pass."""
    print("\nSPI chunk gap (FastLED#2304)")
    passed = True
    # ESP32-C6 never starts a second chunk, and this run enables SPI only.
    refuses_long = "c6" in (ctx.final_environment or "").lower()
    for wifi in (False, True) if wifi_load else (False,):
        for case in CASES:
            response = await client.send(
                "spiGapBench",
                args={
                    "txPin": ctx.effective_tx_pin,
                    "rxPin": ctx.effective_rx_pin,
                    "ledCount": case.leds,
                    "frames": 50,
                    "armUs": case.arm_us,
                    "busyUs": case.busy_us,
                    "wifi": wifi,
                },
                timeout=RPC_TIMEOUT_S,
            )
            verdict = evaluate(
                case,
                wifi,
                as_object(cast(JsonValue, response.data)),
                refuses_long,
            )
            color = Fore.GREEN if verdict.ok else Fore.RED
            print(f"{color}{verdict.message}{Style.RESET_ALL}")
            qctx.emit(
                f"{'SPI GAP' if verdict.ok else 'FAILURE class=spi-gap'} "
                f"{verdict.message}"
            )
            passed = passed and verdict.ok
    return passed
