"""Replay settled, one-source-at-a-time input pulls. No hardware access."""

import json
from collections.abc import Iterable
from itertools import combinations
from typing import cast

from ci.sensor_telemetry import Profile
from ci.util.json_types import JsonObject, JsonValue, get_object, get_str


def _unique(items: list[tuple[str, JsonValue]]) -> JsonObject:
    obj = dict(items)
    if len(obj) != len(items):
        raise ValueError("duplicate preflight field")
    return obj


def preflight(profile: Profile, rows: Iterable[bytes]) -> JsonObject:
    """Require four sweeps in connector order, reversing polarity each pass."""
    pins = list(profile.pins)
    sources = [pin for pin in pins if pin in profile.bias]
    if len(sources) < 2:
        raise ValueError("need at least two separately reviewed bias pins")
    schedule = [("", "off")]
    for order in [("up", "down"), ("down", "up")] * 2:
        schedule.extend((pin, pull) for pin in sources for pull in order)
    schedule.append(("", "off"))

    # A mixed window cannot establish a clean response, even if its last sample matches.
    levels: dict[tuple[str, str, str], set[str]] = {}
    observed = {pin: set[str]() for pin in pins}
    last_ms = -1
    snapshots = 0
    boot = ""
    for (src, pull), raw in zip(schedule, rows, strict=True):
        obj = cast(JsonValue, json.loads(raw.decode(), object_pairs_hook=_unique))
        if not isinstance(obj, dict):
            raise ValueError("expected preflight object")
        ms, total = obj.get("ms"), obj.get("total")
        high = get_object(obj, "high")
        if last_ms < 0:
            boot = get_str(obj, "boot")
        if (
            not boot
            or obj.get("boot") != boot
            or obj.get("device") != profile.device
            or type(ms) is not int
            or ms <= last_ms
            or ms > 0xFFFFFFFF
            or type(total) is not int
            or not 2 <= total <= 0xFFFFFFFF
            or obj.get("source") != src
            or obj.get("pull") != pull
            or high.keys() != profile.pins.keys()
        ):
            raise ValueError("wrong identity, timing, pin set or pull schedule")
        snapshots += total
        last_ms = ms
        for pin, count in high.items():
            if type(count) is not int or not 0 <= count <= total:
                raise ValueError("invalid high count")
            level = "up" if count == total else "down" if count == 0 else "mixed"
            observed[pin].add(level)
            levels.setdefault((src, pin, pull), set()).add(level)

    def follows(src: str, pin: str) -> bool:
        return all(levels[src, pin, p] == {p} for p in ("up", "down"))

    low = [p for p in sources if observed[p] == {"down"}]
    high_pins = [p for p in sources if observed[p] == {"up"}]

    def tracks(src: str, pin: str) -> bool:
        return src in sources and follows(src, src) and follows(src, pin)

    def varies(pin: str) -> bool:
        # A clean self-pull can mask noise when the pin is released. Exclude
        # only the windows explained by self-pulls or a known follower.
        idle = levels["", pin, "off"].copy()
        for src in sources:
            if src != pin and not tracks(src, pin):
                for pull in ("up", "down"):
                    idle.update(levels[src, pin, pull])
        return (
            "mixed" in idle
            or len(idle) > 1
            or (pin in sources and not follows(pin, pin))
        )

    variable = [p for p in pins if p not in low + high_pins and varies(p)]
    hold = set(low + high_pins)
    coupled: list[JsonValue] = []
    one_way: list[JsonValue] = []
    for a, b in combinations(pins, 2):
        ab = tracks(a, b)
        ba = tracks(b, a)
        if ab or ba:
            hold.update((a, b))
            if ab and ba:
                coupled.append([a, b])
            else:
                one_way.append([a, b] if ab else [b, a])
    return {
        "device": profile.device,
        "boot": boot,
        "snapshots": snapshots,
        "coupled": coupled,
        "one_way": one_way,
        "held_low": list(low),
        "held_high": list(high_pins),
        "variable": list(variable),
        "passive_only": [p for p in pins if p not in sources],
        "hold": [p for p in pins if p in hold],
    }
