"""Survey an RPC sketch. Only --save with a matching --device can write."""

import argparse
import asyncio
import json
import re
from collections.abc import Awaitable, Callable
from pathlib import Path
from typing import cast

from ci.rpc_client import RpcClient
from ci.util.json_types import JsonObject, JsonValue, as_object, get_object, get_str


Call = Callable[[str, "JsonObject | None"], Awaitable[JsonObject]]
# Never dump an arbitrary status/config response or discovery manifest.
SUMMARY = {
    "status": ("ready", "platform", "rpcReady", "pinTx", "pinRx"),
    "getPins": ("txPin", "rxPin", "platform"),
    "getConfig": ("totalTestCases",),
    "heapCheck": ("intact", "free", "minFree", "largest", "loopStackHighWater"),
}


def _check(settings: JsonObject, levels: "JsonObject | None" = None) -> None:
    if settings.keys() != {"v", "pir", "ir", "intervalMs"} or not all(
        type(n) is int for n in settings.values()
    ):
        raise ValueError("expected integer v, pir, ir and intervalMs")
    pins = {cast(int, settings[k]) for k in ("pir", "ir")}
    if (
        settings["v"] != 1
        or len(pins) != 2
        or not all(0 <= p < 64 for p in pins)
        or not 50 <= cast(int, settings["intervalMs"]) <= 60000
    ):
        raise ValueError("invalid version, GPIO pair or interval")
    if levels is not None and any(str(pin) not in levels for pin in pins):
        raise ValueError("settings outside the firmware input allowlist")


def read_settings(path: Path) -> JsonObject:
    def unique(items: list[tuple[str, JsonValue]]) -> JsonObject:
        if len(dict(items)) != len(items):
            raise ValueError("duplicate JSON field")
        return dict(items)

    with path.open("rb") as stream:
        raw = stream.read(1025)
    if len(raw) > 1024:
        raise ValueError("settings file exceeds 1024 bytes")
    obj = as_object(
        cast(JsonValue, json.loads(raw.decode("utf-8"), object_pairs_hook=unique))
    )
    _check(obj)
    return obj


def _methods(reply: JsonObject) -> set[str]:
    schema = reply.get("schema")
    if not isinstance(schema, list) or len(schema) > 512:
        raise ValueError("invalid discovery schema")
    methods: set[str] = set()
    for entry in schema:
        if isinstance(entry, list) and entry:
            entry = entry[0]
        if isinstance(entry, dict):
            entry = entry.get("name")
        if isinstance(entry, str):
            methods.add(entry)
    return methods


async def survey(
    call: Call,
    *,
    device: str | None = None,
    samples: int = 1,
    interval_ms: int = 500,
    save: "JsonObject | None" = None,
) -> dict[str, object]:
    """Call an ID-correlated transport. Never retry a potentially committed save."""
    if not 1 <= samples <= 100 or not 50 <= interval_ms <= 60000:
        raise ValueError("expected 1..100 samples at 50..60000 ms")
    if device is not None and not re.fullmatch(r"[A-Za-z0-9_-]{1,32}", device):
        raise ValueError("invalid device name")
    if save is not None:
        if not device:
            raise ValueError("--save requires --device")
        _check(save)

    async def request(name: str, args: "JsonObject | None" = None) -> JsonObject:
        nonlocal device
        reply = await asyncio.wait_for(call(name, args), timeout=5)
        if reply.get("success", True) is not True:
            raise ValueError(f"{name} failed")
        if name.startswith("sensor") or "device" in reply:
            identity = get_str(reply, "device")
            if not re.fullmatch(r"[A-Za-z0-9_-]{1,32}", identity) or (
                device and device != identity
            ):
                raise ValueError(f"{name} device mismatch")
            device = identity
        return reply

    methods = _methods(await request("rpc.discover"))
    if (
        save is not None
        and not {"sensorRead", "sensorConfigGet", "sensorConfigSave"} <= methods
    ):
        raise ValueError("firmware does not advertise the full sensor save path")
    if not {"ping", "sensorRead"} & methods:
        raise ValueError("no supported liveness check")
    result: dict[str, object] = {"saveSupported": "sensorConfigSave" in methods}
    last = -1
    levels: JsonObject = {}
    changes: dict[str, int] = {}

    async def observe(name: str, *, same_tick: bool = False) -> None:
        nonlocal last, levels
        reply = await request(name)
        ms = reply.get("uptimeMs")
        minimum = last if same_tick else last + 1
        if type(ms) is not int or not minimum <= ms <= 0xFFFFFFFF:
            raise ValueError("invalid or stalled uptime, possible reset")
        last = ms
        if name == "sensorRead":
            pins = get_object(reply, "levels")
            if not 1 <= len(pins) <= 64 or (levels and levels.keys() != pins.keys()):
                raise ValueError("missing or changed GPIO map")
            for key, level in pins.items():
                if (
                    not re.fullmatch(r"0|[1-9][0-9]{0,1}", key)
                    or int(key) >= 64
                    or type(level) is not int
                    or level not in (0, 1)
                ):
                    raise ValueError("invalid digital sample")
                changes[key] = changes.get(key, 0) + int(
                    key in levels and levels[key] != level
                )
            levels = pins

    if "ping" in methods:
        await observe("ping")
        await asyncio.sleep(0.05)
        await observe("ping")
    if "sensorRead" in methods:
        count = max(samples, 2 if "ping" not in methods else 1)
        for i in range(count):
            if i:
                await asyncio.sleep(interval_ms / 1000)
            await observe("sensorRead", same_tick=i == 0 and "ping" in methods)
        result.update(
            levels=levels,
            changes=changes,
            samples=count,
            caveat="Snapshots can miss short pulses, including IR bursts.",
        )
    for name, keys in SUMMARY.items():
        if name in methods:
            info = await request(name)
            if name == "status" and any(
                info.get(k, True) is not True for k in ("ready", "rpcReady")
            ):
                raise ValueError("board not ready")
            if name == "heapCheck" and info.get("intact") is not True:
                raise ValueError("heap integrity check failed")
            summary: JsonObject = {}
            for key in keys:
                value = info.get(key)
                if isinstance(value, int) or (
                    key == "platform" and isinstance(value, str) and len(value) <= 96
                ):
                    summary[key] = value
            result[name] = summary

    async def readback() -> "JsonObject | None":
        reply = await request("sensorConfigGet")
        if "settings" not in reply:
            raise ValueError("missing settings")
        settings = reply["settings"]
        if settings is None:
            return None
        obj = as_object(settings)
        _check(obj, levels or None)
        return obj

    if "sensorConfigGet" in methods:
        current = await readback()
        if save is not None:
            _check(save, levels)
            result["changed"] = False
            if current != save:
                ack = await request(
                    "sensorConfigSave", {"device": device, "settings": save}
                )
                if (
                    ack.get("success") is not True
                    or type(ack.get("changed")) is not bool
                ):
                    raise ValueError(
                        "uncertain write, inspect settings before retrying"
                    )
                current = await readback()
                if current != save:
                    raise ValueError("settings readback mismatch")
                result["changed"] = ack["changed"]
        result["settings"] = current
    if device:
        result["device"] = device
    result["uptimeMs"] = last
    return result


class Args(argparse.Namespace):
    port: str
    device: str | None
    samples: int
    interval_ms: int
    save: Path | None


async def serial_survey(args: Args) -> dict[str, object]:
    settings = read_settings(args.save) if args.save else None
    async with RpcClient(args.port, timeout=4) as client:

        async def call(name: str, params: "JsonObject | None") -> JsonObject:
            response = await client.send(name, params, timeout=4, retries=1)
            if not response.success:
                raise ValueError(f"{name} failed")
            value = cast(JsonValue, response.data)
            if name == "rpc.discover" and isinstance(value, list):
                return {"schema": value}
            return as_object(value)

        return await survey(
            call,
            device=args.device,
            samples=args.samples,
            interval_ms=args.interval_ms,
            save=settings,
        )


def main(argv: list[str] | None = None) -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", required=True)
    parser.add_argument("--device")
    parser.add_argument("--samples", type=int, default=1)
    parser.add_argument("--interval-ms", type=int, default=500)
    parser.add_argument("--save", type=Path, metavar="FILE")
    args = parser.parse_args(argv, namespace=Args())
    if args.save and not args.device:
        parser.error("--save requires --device")
    try:
        print(json.dumps(asyncio.run(serial_survey(args))))
    except (OSError, RuntimeError, ValueError, asyncio.TimeoutError):
        parser.error(
            "survey failed. Check the target, capabilities and input. Read back before retrying any save."
        )


if __name__ == "__main__":
    main()
