"""Run the `rmtWifiStress` bench with Wi-Fi off, on, then off again (#5714).

Flash AutoResearch first (`bash autoresearch <env> --rmt --upload-port PORT`).
The board finds its own TX->RX jumper unless --tx/--rx are given; without one,
the measured strip uses RMT's same-pin loopback on --loopback-pin. Extra strips
share the RMT pool with the measured one and are not captured.

Keep --leds at 128 or below on ESP32-C6: longer frames overrun the capture.

--parlio sends through PARLIO instead of RMT; --extra-ws2813 gives the extra
strips a different timing from the measured WS2812B-V5 one.

The receiver adds interrupts of its own, at the same priority as the TX refills.
On ESP32-C6 that alone can corrupt frames when each strip has one 48-word block,
so a failure there is a worst case, not proof that the strips glitch in use.

    uv run python -m ci.autoresearch.test_rmt_wifi_stress --port PORT --extra-pins 5

Prints one JSON line per phase. Exits 1 on any loopback mismatch, or when the RMT
channels of the first phase do not come back after Wi-Fi is turned off (#5712).
"""

from __future__ import annotations

import argparse
import json
from typing import cast

from ci.autoresearch.rpc_bench import RpcBench
from ci.util.json_types import JsonObject, JsonValue, as_object, get_bool


# (phase name, Wi-Fi up)
PHASES = [("wifi-off", False), ("wifi-on", True), ("wifi-off-again", False)]


class _Args(argparse.Namespace):
    port: str = ""
    tx: int | None = None
    rx: int | None = None
    loopback_pin: int = 4
    extra_pins: str = ""
    extra_first: bool = False
    extra_ws2813: bool = False
    parlio: bool = False
    leds: int = 128
    frames: int = 400
    critical_us: int = 0


# show() calls the firmware makes after the measured frames to time them.
PROBE_FRAMES = 200


def rpc_timeout_s(frames: int, leds: int, strips: int) -> float:
    """Deadline for one phase: Wi-Fi start-up plus a slow case for every frame.

    Per frame, allow sending all strips in turn (35 us per LED), then the
    firmware's capture wait, which is that same time again plus 25 ms.
    """
    frame_s = 2 * leds * strips * 35e-6 + 0.025
    return 60.0 + (frames + PROBE_FRAMES) * frame_s


def _call(bench: RpcBench, method: str, args: list[JsonObject]) -> JsonObject:
    return as_object(cast(JsonValue, bench.call(method, list(args))))


def channel_errors(phases: list[tuple[bool, JsonObject]]) -> list[str]:
    """Check that the RMT channels follow Wi-Fi: reduced with it, restored without."""
    errors: list[str] = []
    idle: JsonValue = None
    for wifi, result in phases:
        words = result.get("txChannelWords")
        if get_bool(result, "networkActive") != wifi:
            errors.append(f"driver saw network={not wifi} with Wi-Fi={wifi}")
        if wifi:
            continue
        if idle is None:
            idle = words
        elif words != idle:
            errors.append(f"Wi-Fi off left channels at {words}, expected {idle}")
    return errors


def mode_error(result: JsonObject, *, parlio: bool, extra_ws2813: bool) -> str | None:
    """Why the firmware did not run what was asked, or None. Old firmware
    ignores options that it does not know and answers success."""
    if parlio and result.get("driver") != "PARLIO":
        return f"ran on {result.get('driver')}, not PARLIO"
    if extra_ws2813 and not get_bool(result, "extraWs2813"):
        return "the extra strips did not use WS2813 timing"
    return None


def find_pins(bench: RpcBench, loopback_pin: int) -> tuple[int, int]:
    """Return the jumpered (tx, rx) pair, else one pin for same-pin loopback."""
    found = _call(bench, "findConnectedPins", [])
    tx, rx = found.get("txPin"), found.get("rxPin")
    if get_bool(found, "found") and isinstance(tx, int) and isinstance(rx, int):
        return tx, rx
    print(f"no jumper found; same-pin loopback on GPIO {loopback_pin}", flush=True)
    return loopback_pin, loopback_pin


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--tx", type=int)
    parser.add_argument("--rx", type=int)
    parser.add_argument("--loopback-pin", type=int, default=4)
    parser.add_argument("--extra-pins", default="", help="comma-separated TX pins")
    parser.add_argument("--extra-first", action="store_true")
    parser.add_argument("--extra-ws2813", action="store_true")
    parser.add_argument("--parlio", action="store_true")
    parser.add_argument("--leds", type=int, default=128)
    parser.add_argument("--frames", type=int, default=400)
    parser.add_argument("--critical-us", type=int, default=0)
    args = parser.parse_args(namespace=_Args())
    if (args.tx is None) != (args.rx is None):
        parser.error("--tx and --rx must be given together")
    extra: list[JsonValue] = [
        int(pin) for pin in args.extra_pins.split(",") if pin.strip()
    ]
    if args.extra_ws2813 and not extra:
        parser.error("--extra-ws2813 needs --extra-pins")
    if not 1 <= args.leds <= 1024 or not 1 <= args.frames <= 1_000_000:
        parser.error("--leds must be 1-1024 and --frames 1-1000000")

    timeout = rpc_timeout_s(args.frames, args.leds, len(extra) + 1)
    bench = RpcBench(args.port, timeout=timeout)
    failed = False
    phases: list[tuple[bool, JsonObject]] = []
    try:
        tx, rx = args.tx, args.rx
        if tx is None or rx is None:
            tx, rx = find_pins(bench, args.loopback_pin)
        for name, wifi in PHASES:
            result = _call(
                bench,
                "rmtWifiStress",
                [
                    {
                        "txPin": tx,
                        "rxPin": rx,
                        "extraTxPins": extra,
                        "extraFirst": args.extra_first,
                        "extraWs2813": args.extra_ws2813,
                        "parlio": args.parlio,
                        "ledCount": args.leds,
                        "frames": args.frames,
                        "startWifi": wifi,
                        "wifiScan": wifi,
                        "criticalUs": args.critical_us,
                    }
                ],
            )
            print(json.dumps({"phase": name, **result}), flush=True)
            phases.append((wifi, result))
            wrong_mode = mode_error(
                result, parlio=args.parlio, extra_ws2813=args.extra_ws2813
            )
            if wrong_mode:
                print(f"{name}: {wrong_mode}; flash current firmware", flush=True)
            failed = failed or bool(wrong_mode) or not get_bool(result, "success")
    finally:
        bench.close()
    errors = channel_errors(phases)
    for error in errors:
        print(f"ERROR: {error}", flush=True)
    return 1 if failed or errors else 0


if __name__ == "__main__":
    raise SystemExit(main())
