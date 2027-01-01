"""Shared context, constants, and display helpers for autoresearch."""

from __future__ import annotations

import re
from collections.abc import Mapping
from dataclasses import dataclass
from pathlib import Path
from typing import TYPE_CHECKING, Any

from colorama import Fore, Style

from ci.autoresearch.parlio_wire import MAX_LOW_NS


if TYPE_CHECKING:
    from ci.autoresearch.build_driver import BuildDriver


# ============================================================
# Constants
# ============================================================

# Legacy fallback GPIO pin definitions. Platform-aware code should use
# default_pins_for_environment() so host defaults stay synchronized with
# examples/AutoResearch/AutoResearchPlatform.h.
PIN_TX = 1
PIN_RX = 0


def _normalize_environment_name(environment: str | None) -> str:
    return (environment or "").lower().replace("-", "").replace("_", "")


def default_pins_for_environment(environment: str | None) -> tuple[int, int]:
    """Return AutoResearch firmware default TX/RX pins for a board environment."""
    env = _normalize_environment_name(environment)
    if env in {"native", "stub", "host"} or "stub" in env:
        return (1, 1)
    if "esp32s3" in env:
        return (1, 2)
    if "esp32p4" in env:
        return (5, 6)
    if env in {"teensy40", "teensy41"}:
        return (1, 2)
    if any(chip in env for chip in ("esp32s2", "esp32c6", "esp32c3")):
        return (1, 0)
    return (PIN_TX, PIN_RX)


# No legacy expect patterns — JSON-RPC test_complete is the authoritative
# completion signal.
DEFAULT_EXPECT_PATTERNS: list[str] = []

# Stop patterns — early exit when test suite completes
STOP_PATTERN = "TEST_COMPLETED_EXIT_(OK|ERROR)"

# Default fail-on pattern
DEFAULT_FAIL_ON_PATTERN = "ERROR"

# Exit-on-error patterns for immediate device failure detection
EXIT_ON_ERROR_PATTERNS = [
    "ClearCommError",  # Device stuck (ISR hogging CPU, crashed, etc.)
    "register dump",  # ESP32 panic/crash with register state dump
]

# Crash patterns checked against ALL stdout output
_STDOUT_CRASH_PATTERNS: list[re.Pattern[str]] = [
    re.compile(r"register dump", re.IGNORECASE),
    re.compile(r"Guru Meditation", re.IGNORECASE),
    re.compile(r"abort\(\) was called", re.IGNORECASE),
    re.compile(r"Panic cause:", re.IGNORECASE),
    re.compile(r"assert failed", re.IGNORECASE),
]

# Input-on-trigger configuration
INPUT_ON_TRIGGER = None  # No legacy START command needed


# ============================================================
# QuietContext
# ============================================================


class QuietContext:
    """Manage quiet-mode output for AI agents.

    In quiet mode, opens a log file for verbose fbuild output redirection.
    Use emit() for compact summary lines (always printed to stdout).
    Use log_file property to redirect subprocess output to the log.

    Does NOT redirect sys.stdout — CrashPatternInterceptor in main()
    needs to see serial output on the real stdout.

    Usage::

        with QuietContext(args.quiet) as qctx:
            run_fbuild_deploy(..., log_file=qctx.log_file)
            qctx.emit("BUILD+FLASH ok 12.3s")
    """

    def __init__(self, quiet: bool, log_path: Path | None = None) -> None:
        self.quiet = quiet
        self.log_path = log_path or Path(".autoresearch_last.log")
        self._log_file: Any = None

    def __enter__(self) -> "QuietContext":
        if self.quiet:
            self._log_file = open(self.log_path, "w", encoding="utf-8")  # noqa: SIM115
        return self

    def __exit__(self, *_args: Any) -> None:
        if self._log_file is not None:
            self._log_file.close()
            self._log_file = None

    @property
    def log_file(self) -> Any:
        """Log file handle (open in quiet mode, None otherwise)."""
        return self._log_file

    def emit(self, msg: str) -> None:
        """Print a compact summary line to stdout (always visible)."""
        print(msg)

    def emit_log_path(self) -> None:
        """Print log file path so agents know where to look on failure."""
        if self.quiet:
            print(f"LOG {self.log_path}")


# ============================================================
# RunContext
# ============================================================


@dataclass
class RunContext:
    """State passed between autoresearch pipeline phases."""

    args: Any  # Args (avoid circular import)
    drivers: list[str]
    json_rpc_commands: list[dict[str, Any]]
    expect_keywords: list[str]
    fail_keywords: list[str]
    timeout_seconds: float
    build_dir: Path

    # Mode flags
    simd_test_mode: bool
    coroutine_test_mode: bool
    ieee754_test_mode: bool
    math_test_mode: bool
    fft_test_mode: bool
    # Wave2D perf benchmark — None disables, otherwise (W, H).
    # See issue #3124 for the planned --perf-XX convention rename.
    perf_wave2d_grid: tuple[int, int] | None
    net_server_mode: bool
    net_client_mode: bool
    net_loopback_mode: bool
    net_peer_mode: bool
    ota_mode: bool
    ble_mode: bool
    ble_lifecycle: bool
    decode_mode: bool
    gpio_only_mode: bool
    parallel_mode: bool
    mp3_test_mode: bool = False
    rpc_smoke_mode: bool = False
    watchdog_soak_mode: bool = False

    # Resolved after port/environment detection
    final_environment: str | None = None
    upload_port: str | None = None
    use_fbuild: bool = False

    # Build driver (set during _resolve_port_and_environment)
    build_driver: BuildDriver | None = None

    # Set during pin setup
    serial_iface: Any = None
    crash_decoder: Any = None
    effective_tx_pin: int | None = None
    effective_rx_pin: int | None = None
    discovery_client: Any = None
    pins_discovered: bool = False

    # `--timeout N` is a TOTAL post-flash budget, not a per-call timeout.
    # `deadline_epoch` is set to `time.monotonic() + timeout_seconds`
    # immediately after deploy returns and the board has entered its
    # pre-connect state. Every downstream RPC call computes its own
    # per-call budget as `remaining_seconds()` so the user-supplied
    # `--timeout` is honored as a hard wall. A wrapper-level watchdog
    # task (`_watchdog_task`) fires at `deadline_epoch + 20s` to force
    # an error + serial-port release if normal teardown wedges.
    deadline_epoch: float | None = None
    _watchdog_task: Any = None  # asyncio.Task[None] set by start_watchdog()

    def start_timeout_epoch(self) -> None:
        """Stamp the post-flash deadline. Call exactly once, after deploy."""
        import time as _time

        self.deadline_epoch = _time.monotonic() + self.timeout_seconds

    def remaining_seconds(self, *, minimum: float = 0.0) -> float:
        """Time left until the user-supplied --timeout expires.

        Returns 0.0 if the deadline has already passed (so an RPC call
        will fail fast rather than block). `minimum` clamps the returned
        value upward for callers that need a non-zero budget to do
        anything useful at all (e.g. a 0.5 s floor for ping).
        """
        import time as _time

        if self.deadline_epoch is None:
            # Not in a deadline-tracked phase (e.g. compile-only).
            # Fall back to the full timeout so legacy callers still work.
            return max(minimum, float(self.timeout_seconds))
        remaining = self.deadline_epoch - _time.monotonic()
        return max(minimum, remaining)


# ============================================================
# Display Helpers
# ============================================================


def display_pattern_details(result: dict[str, Any]) -> None:
    """Display per-pattern error details from enriched RPC response."""
    patterns = result.get("patterns")
    if not patterns:
        return

    driver = result.get("driver", "?")
    lane_count = result.get("laneCount", 0)
    lane_sizes = result.get("laneSizes", [])
    total_leds = sum(lane_sizes) if lane_sizes else 0
    frame_count = result.get("frameCount", 1)

    print()
    print("=" * 62)
    header = f"{driver} — {lane_count} lane(s), {total_leds} LEDs"
    if frame_count and frame_count > 1:
        header += f", frames={frame_count}"
    print(header)
    print("=" * 62)

    agg_total_bytes = 0
    agg_mismatched_bytes = 0
    agg_lsb_only = 0

    for pat in patterns:
        name = pat.get("name", "Unknown")
        passed = pat.get("passed", False)
        run_number = pat.get("runNumber")
        status = (
            f"{Fore.GREEN}PASS{Style.RESET_ALL}"
            if passed
            else f"{Fore.RED}FAIL{Style.RESET_ALL}"
        )

        frame_suffix = f" [frame {run_number}]" if run_number else ""
        print(f"\n  {name}{frame_suffix}  {status}")

        if passed:
            num_leds = pat.get("totalLeds", 0)
            print(f"    All {num_leds} LEDs match")
            agg_total_bytes += pat.get("totalBytes", num_leds * 3)
            continue

        num_leds = pat.get("totalLeds", 0)
        mismatched_leds = pat.get("mismatchedLeds", 0)
        total_bytes = pat.get("totalBytes", num_leds * 3)
        mismatched_bytes = pat.get("mismatchedBytes", 0)
        lsb_only = pat.get("lsbOnlyErrors", 0)
        captured_bytes = pat.get("capturedBytes")
        capture_failed = bool(pat.get("captureFailed", False))

        agg_total_bytes += total_bytes
        agg_mismatched_bytes += mismatched_bytes
        agg_lsb_only += lsb_only

        byte_pct = 100.0 * mismatched_bytes / total_bytes if total_bytes > 0 else 0.0
        lsb_pct = 100.0 * lsb_only / mismatched_bytes if mismatched_bytes > 0 else 0.0

        print(f"    Mismatched LEDs:  {mismatched_leds}/{num_leds}")
        if captured_bytes is not None:
            print(f"    Captured bytes:   {captured_bytes}/{total_bytes}")
        capture_wait = pat.get("captureWaitResult")
        raw_edges = pat.get("rawEdgesAfterWait")
        if capture_wait is not None or raw_edges is not None:
            print(f"    RX wait/raw:      {capture_wait}/{raw_edges}")
        begin_error = pat.get("rxBeginError")
        if begin_error:
            print(f"    RX begin error:   {begin_error}")
        decode_ok = pat.get("decodeOk")
        decode_error = pat.get("decodeError")
        decode_bytes = pat.get("decodeBytes")
        decode_capacity = pat.get("decodeOutputCapacity")
        if (
            decode_ok is not None
            or decode_error is not None
            or decode_bytes is not None
            or decode_capacity is not None
        ):
            print(
                "    Decode status:    "
                f"ok={decode_ok} error={decode_error} "
                f"bytes={decode_bytes}/{decode_capacity}"
            )
        raw_sample = pat.get("rawEdgeSample")
        if raw_sample:
            print(f"    Raw sample:       {raw_sample}")
        if capture_failed:
            print(f"    Capture status:   RX produced no decodable bytes")
        print(
            f"    Byte corruption:  {mismatched_bytes}/{total_bytes} bytes ({byte_pct:.1f}%)"
        )
        print(
            f"    1-bit LSB errors: {lsb_only}/{mismatched_bytes} mismatched ({lsb_pct:.1f}%)"
        )

        errors = pat.get("errors", [])
        if errors:
            print(f"    First {len(errors)} errors:")
            for e in errors:
                led_idx = e.get("led", 0)
                exp = e.get("expected", [0, 0, 0])
                act = e.get("actual", [0, 0, 0])
                xor_vals = [exp[i] ^ act[i] for i in range(3)]
                print(
                    f"      LED[{led_idx}]  "
                    f"expected (0x{exp[0]:02X},0x{exp[1]:02X},0x{exp[2]:02X}) "
                    f"got (0x{act[0]:02X},0x{act[1]:02X},0x{act[2]:02X})  "
                    f"XOR (0x{xor_vals[0]:02X},0x{xor_vals[1]:02X},0x{xor_vals[2]:02X})"
                )

    # Aggregate summary
    print()
    print("-" * 62)
    print("  AGGREGATE")
    if agg_total_bytes > 0:
        agg_byte_pct = 100.0 * agg_mismatched_bytes / agg_total_bytes
        print(
            f"    Byte corruption: {agg_byte_pct:.1f}% ({agg_mismatched_bytes}/{agg_total_bytes} total bytes)"
        )
    if agg_mismatched_bytes > 0:
        agg_lsb_pct = 100.0 * agg_lsb_only / agg_mismatched_bytes
        print(
            f"    1-bit LSB errors: {agg_lsb_pct:.1f}% of mismatches ({agg_lsb_only}/{agg_mismatched_bytes})"
        )
        if agg_lsb_pct == 100.0:
            print(f"    Diagnosis: All corrupted bits are LSB 0->1 flips")
        elif agg_lsb_pct > 90.0:
            print(f"    Diagnosis: Predominantly LSB corruption ({agg_lsb_pct:.1f}%)")
        else:
            print(f"    Diagnosis: Mixed corruption pattern")
    elif agg_total_bytes > 0:
        print(f"    No byte-level corruption detected")
    print("-" * 62)


def display_longest_low(result: Mapping[str, object]) -> None:
    """Report idle time inside a PARLIO frame, which the decoder accepts up to 100 us."""
    low_ns = result.get("longestLowNs")
    if not isinstance(low_ns, int):
        return
    line = f"Longest LOW in a frame: {low_ns / 1000:.1f} us"
    if low_ns > MAX_LOW_NS:
        print(f"   {Fore.YELLOW}WARNING: {line}, sent in pieces{Style.RESET_ALL}")
    else:
        print(f"   {line}")


def display_tight_timing(result: dict[str, Any]) -> None:
    """Display tight timing metrics from runSingleTest responses."""
    metric = result.get("tightTiming")
    if not isinstance(metric, dict):
        return

    if not metric.get("supported", False):
        reason = metric.get("message", "unsupported")
        print(f"   Tight timing: unsupported ({reason})")
        return

    status = "PASS" if metric.get("passed", False) else "FAIL"
    max_overhead = metric.get("max_overhead_us", "?")
    max_allowed = metric.get("max_allowed_overhead_us", "?")
    expected = metric.get("expected_wire_us", "?")
    avg_total = metric.get("avg_total_us", "?")
    print(
        f"   Tight timing: {status} max overhead {max_overhead}us "
        f"(limit {max_allowed}us, wire {expected}us, avg total {avg_total}us)"
    )


def display_objectfled_diagnostics(result: dict[str, Any]) -> None:
    """Display ObjectFLED register snapshots attached to runSingleTest.

    Also dumps the FlexPWM RX diagnostics + standardGpioPadProbe if
    present, regardless of whether ObjectFLED was the test driver -- the
    FlexPWM RX block is useful for ANY Teensy driver that uses a
    FlexPWM-capable pin as the receiver (e.g. FlexIO TX -> pin 22 RX
    during #3410 bring-up).
    """
    diagnostics = result.get("objectFledDiagnostics")
    if isinstance(diagnostics, dict) and diagnostics.get("enabled") is True:
        event_count = diagnostics.get("eventCount", "?")
        overflow_count = diagnostics.get("overflowCount", "?")
        fmt = diagnostics.get("format", "unknown")
        snapshot = diagnostics.get("snapshot")

        print()
        print("  ObjectFLED diagnostics")
        print(f"    format: {fmt}")
        print(f"    events: {event_count}, overflow: {overflow_count}")
        if isinstance(snapshot, str) and snapshot:
            print("    snapshot:")
            for line in snapshot.splitlines():
                print(f"      {line}")

    stream = result.get("teensyStream")
    if isinstance(stream, dict):
        fields = " ".join(f"{key}={value}" for key, value in stream.items())
        print(f"  Teensy streaming RX/TX: {fields}")

    flex_diag = result.get("flexPwmRxDiagnostics")
    if isinstance(flex_diag, dict):
        print()
        print("  FlexPWM RX diagnostics")
        keys = (
            "format",
            "requestedPin",
            "requestedPinSupported",
            "requestedDmaSource",
            "requestedSubmodule",
            "requestedChannelB",
            "hasSelectRegister",
            "activeInstance",
            "activePin",
            "activePinMatches",
            "configured",
            "receiveDone",
            "ringPairs",
            "ringBytes",
            "decodedCapacity",
            "pairs",
            "bits",
            "bitErrors",
            "fullBytes",
            "halvesDone",
            "tailPairs",
            "overruns",
            "isrCount",
            "isrMaxCycles",
            "isrTotalCycles",
            "cpuHz",
            "isrPeakCyclesSinceBoot",
            "overrunsSinceBoot",
            "framesSinceBoot",
            "calibratedMidpointNs",
            "frameMidpointNs",
            "nearThresholdBits",
            "inexact",
            "activeSubmodule",
            "activeChannelB",
            "activeDmaSource",
            "activeMuxValueLive",
            "activeMuxValueExpected",
            "activeSelectValueLive",
            "activeSelectValueExpected",
            "mctrl",
            "ctrl",
            "ctrl2",
            "dmaen",
            "captctrla",
            "captctrlb",
            "captcompa",
            "captcompb",
            "cval2",
            "cval3",
            "cval4",
            "cval5",
            "dmaChannel",
            "dmaErq",
            "dmaHrs",
            "dmaInt",
            "dmaErr",
            "dmaEs",
            "dmamuxChcfg",
            "rxBit",
            "rxMask",
            "rxPadValue",
            "rxFastModeValue",
            "rxFastInputValue",
            "rxStandardModeValue",
            "rxStandardInputValue",
            "rxFastGpioBank",
            "rxStandardGpioBank",
            "rxGprValue",
            "rxMappedToStandard",
            "hasTcd",
            "saddr",
            "soff",
            "attr",
            "nbytes",
            "slast",
            "daddr",
            "doff",
            "citer",
            "dlastsga",
            "csr",
            "biter",
        )
        for key in keys:
            if key in flex_diag:
                print(f"    {key}: {flex_diag[key]}")

    flexio_diag = result.get("flexIoDiagnostics")
    if isinstance(flexio_diag, dict):
        print()
        print("  FlexIO2 register diagnostics")
        hex_keys = {
            "ctrl",
            "shiftstat",
            "shifterr",
            "timstat",
            "shiftsden",
            "shiftctl0",
            "shiftcfg0",
            "timctl0",
            "timcfg0",
            "timcmp0",
            "ccmCcgr3",
            "ccmCscmr2",
            "ccmCs1cdr",
            "muxRegValue",
            "padRegValue",
            "tcdSaddr",
            "tcdDaddr",
            "tcdCsr",
        }
        for key in (
            "initialized",
            "dmaComplete",
            "ctrl",
            "shiftstat",
            "shifterr",
            "timstat",
            "shiftsden",
            "shiftctl0",
            "shiftcfg0",
            "timctl0",
            "timcfg0",
            "timcmp0",
            "ccmCcgr3",
            "ccmCscmr2",
            "ccmCs1cdr",
            "muxRegValue",
            "padRegValue",
            "tcdSaddr",
            "tcdDaddr",
            "tcdCiter",
            "tcdBiter",
            "tcdCsr",
        ):
            if key in flexio_diag:
                val = flexio_diag[key]
                if key in hex_keys and isinstance(val, int):
                    print(f"    {key}: 0x{val & 0xFFFFFFFF:08X}")
                else:
                    print(f"    {key}: {val}")

    pad_probe = result.get("standardGpioPadProbe")
    if isinstance(pad_probe, dict):
        print()
        print("  Standard GPIO pad probe (TX manual drive via standard alias)")
        for key in (
            "supported",
            "txPin",
            "rxPin",
            "txBit",
            "txMask",
            "txOffset",
            "success",
            "error",
            "standardGpioRxInitial",
            "standardGpioRxHighCount",
            "standardGpioRxLowCount",
            "standardGpioConnected",
            "fastToggleIterations",
            "fastToggleHighSettled",
            "fastToggleLowSettled",
            "fastToggleHighZeroDelay",
            "fastToggleLowZeroDelay",
            "message",
        ):
            if key in pad_probe:
                print(f"    {key}: {pad_probe[key]}")


def print_run_summary(ctx: RunContext) -> None:
    """Print the compact configuration header."""
    print("\u2500" * 60)
    print("FastLED AutoResearch Test Runner")
    print("\u2500" * 60)
    env_str = ctx.final_environment or "auto-detect"
    print(f"  Target      {env_str} @ {ctx.upload_port}")
    print(f"  Drivers     {', '.join(ctx.drivers)}")
    print(f"  Timeout     {ctx.timeout_seconds}s")
    print(
        f"  Patterns    {len(ctx.expect_keywords)} expect, {len(ctx.fail_keywords)} fail, stop on '{STOP_PATTERN}'"
    )
    print("\u2500" * 60)
    print()
