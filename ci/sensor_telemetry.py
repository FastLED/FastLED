"""Strict input-only sensor telemetry. No device control or deployment."""

import json
import re
import socket
import time
from dataclasses import dataclass, field
from typing import TextIO, cast

from ci.sensor_boards.xiao_esp32s3 import EXCLUDED
from ci.sensor_boards.xiao_esp32s3 import PINS as XIAO
from ci.util.json_types import JsonObject, JsonValue, as_object, get_object, get_str


MAX_PACKET = 1200
MAX_RECORDS = 10000


def _labels(csv: str) -> set[str]:
    if not csv:
        return set()
    labels = csv.split(",")
    if len(set(labels)) != len(labels) or set(labels) - XIAO.keys():
        raise ValueError("expected unique XIAO D labels")
    return set(labels)


def _identifier(name: str) -> bool:
    return re.fullmatch(r"[A-Za-z0-9_-]{1,48}", name) is not None


class Profile:
    def __init__(self, device: str, allow: str = "", bias: str = "") -> None:
        if not _identifier(device):
            raise ValueError("invalid device name")
        self.device = device
        labels = _labels(allow)
        self.bias = _labels(bias)
        if labels & EXCLUDED.keys() or not self.bias <= labels:
            raise ValueError("reserved pin or bias outside passive allowlist")
        self.pins = {k: v for k, v in XIAO.items() if k in labels}


def _uint(value: JsonValue) -> bool:
    return type(value) is int and 0 <= value <= 0xFFFFFFFF


@dataclass(frozen=True)
class Reading:
    level: int
    edges: int
    shortest: int
    longest: int

    @classmethod
    def parse(cls, raw: JsonValue) -> "Reading":
        if not isinstance(raw, list) or len(raw) != 4 or not all(_uint(n) for n in raw):
            raise ValueError("bad pin counters")
        level, edges, low, high = cast(list[int], raw)
        if level > 1 or low > high or (not edges and high) or (not low and high):
            raise ValueError("bad level or pulse range")
        return cls(level, edges, low, high)


@dataclass
class Evidence:
    up: set[int] = field(default_factory=set)
    down: set[int] = field(default_factory=set)
    baseline: set[int] = field(default_factory=set)
    baseline_edges: int = 0
    edges: int = 0
    longest_us: int = 0
    responses: set[str] = field(default_factory=set)
    trials: dict[str, set[int]] = field(
        default_factory=lambda: {"pir": set(), "ir": set()}
    )

    def observe(self, reading: Reading, phase: str, trial: int) -> None:
        self.edges += reading.edges
        self.longest_us = max(self.longest_us, reading.longest)
        if phase == "baseline":
            self.baseline.add(reading.level)
            self.baseline_edges += reading.edges
        elif phase == "up":
            self.up.add(reading.level)
        elif phase == "down":
            self.down.add(reading.level)
        elif self.baseline:
            # IR receivers emit pulse trains. A PIR should change the sampled level.
            burst = reading.edges >= 4 and reading.shortest > 0
            held = reading.level not in self.baseline
            # Any response challenges isolation, even if the waveform does
            # not qualify as positive evidence for the competing stimulus.
            if reading.edges or held:
                self.responses.add(phase)
            if trial and ((phase == "ir" and burst) or (phase == "pir" and held)):
                self.trials[phase].add(trial)

    def bias_response(self) -> str:
        if not self.up or not self.down:
            return "inconclusive"
        if self.up == {1} and self.down == {0}:
            return "follows bias (possibly floating)"
        if self.up == self.down == {0}:
            return "held low"
        if self.up == self.down == {1}:
            return "held high"
        return "changed"


def _unique(pairs: list[tuple[str, JsonValue]]) -> JsonObject:
    obj = dict(pairs)
    if len(obj) != len(pairs):
        raise ValueError("duplicate field")
    return obj


@dataclass
class Session:
    profile: Profile
    boot: str = ""
    seq: int = -1
    ms: int = -1
    count: int = 0
    missing: int = 0
    rejected: int = 0
    evidence: dict[str, Evidence] = field(default_factory=dict)
    previous: tuple[str, int] = ("", 0)
    controlled: bool = False

    def accept(self, data: bytes) -> "JsonObject | None":
        """Ignore malformed and out-of-order samples. Stop on identity or boot change."""
        try:
            if len(data) > MAX_PACKET:
                raise ValueError("oversized")
            obj = as_object(
                cast(
                    JsonValue,
                    json.loads(data.decode("utf-8"), object_pairs_hook=_unique),
                )
            )
            phase = get_str(obj, "phase")
            expected = {"v", "device", "boot", "seq", "ms", "phase", "pins"}
            if phase in ("pir", "ir"):
                expected.add("trial")
            elif phase not in ("up", "down", "baseline"):
                raise ValueError("bad phase")
            if obj.keys() != expected or not _uint(obj["v"]) or obj["v"] != 1:
                raise ValueError("bad schema")
            boot = get_str(obj, "boot")
            if not _identifier(boot) or not _identifier(get_str(obj, "device")):
                raise ValueError("bad identity")
            if not all(_uint(obj[k]) for k in ("ms", "seq")) or not _uint(
                obj.get("trial", 0)
            ):
                raise ValueError("bad counter")
            trial = cast(int, obj.get("trial", 0))
            if "trial" in obj and not trial:
                raise ValueError("bad trial")
            pins = get_object(obj, "pins")
            mapping = self.profile.pins
            if not pins or pins.keys() != {str(g) for g in mapping.values()}:
                raise ValueError("unexpected pin map")
            if phase in ("up", "down") and mapping.keys() != self.profile.bias:
                raise ValueError("bias requires separate approval for all sampled pins")
            readings = {
                label: Reading.parse(pins[str(gpio)]) for label, gpio in mapping.items()
            }
        except (ValueError, RecursionError):
            self.rejected += 1
            return None
        if obj["device"] != self.profile.device:
            raise ValueError("device mismatch")
        seq, ms = cast(int, obj["seq"]), cast(int, obj["ms"])
        if self.boot and (self.boot != boot or (seq > self.seq and ms < self.ms)):
            raise ValueError("reset or clock regression")
        if seq <= self.seq or ms <= self.ms:
            self.rejected += 1
            return None
        if self.count:
            self.missing += seq - self.seq - 1
        self.boot, self.seq, self.ms = boot, seq, ms
        self.count += 1
        if self.previous != (phase, trial):
            self.controlled = self.previous[0] == "baseline"
            self.previous = (phase, trial)
        for label, reading in readings.items():
            self.evidence.setdefault(label, Evidence()).observe(
                reading, phase, trial if self.controlled else 0
            )
        return obj

    def roles(self) -> dict[str, str]:
        if self.missing:
            return {}
        result: dict[str, str] = {}
        for name, ev in self.evidence.items():
            if ev.baseline_edges or len(ev.baseline) != 1:
                continue
            for role, other in (("pir", "ir"), ("ir", "pir")):
                if len(ev.trials[role]) >= 2 and other not in ev.responses:
                    result[name] = role
        # Do not label simultaneous responses on multiple pins as a unique match.
        return {
            name: role
            for name, role in result.items()
            if sum(role in e.responses for e in self.evidence.values()) == 1
        }

    def report(self) -> dict[str, object]:
        return {
            "status": "observed" if self.count else "no data",
            "boot": self.boot,
            "samples": self.count,
            "missing": self.missing,
            "rejected": self.rejected,
            "candidates": [k for k, e in self.evidence.items() if e.up & e.down],
            "correlations": self.roles(),
            "pins": {
                k: {
                    "gpio": XIAO[k],
                    "response": e.bias_response(),
                    "edges": e.edges,
                    "longest_us": e.longest_us,
                    "baseline_edges": e.baseline_edges,
                    "trials": {r: len(ids) for r, ids in e.trials.items()},
                }
                for k, e in self.evidence.items()
            },
        }


def receive(
    sock: socket.socket,
    source: str,
    session: Session,
    output: TextIO | None,
    seconds: float,
) -> None:
    """Read bounded UDP samples. Silence or a malformed flood cannot extend the deadline."""
    deadline = time.monotonic() + seconds
    stale = time.monotonic() + 5
    for _ in range(MAX_RECORDS):
        now = time.monotonic()
        if now >= deadline:
            return
        if now >= stale:
            raise ValueError("no fresh telemetry for five seconds")
        sock.settimeout(min(deadline, stale) - now)
        try:
            data, addr = cast(
                tuple[bytes, tuple[str, int]], sock.recvfrom(MAX_PACKET + 1)
            )
        except TimeoutError:
            continue
        except OSError as exc:
            # Winsock raises WSAEMSGSIZE instead of returning a truncated packet.
            if getattr(exc, "winerror", None) != 10040:
                raise
            session.rejected += 1
            continue
        if addr[0] != source:
            session.rejected += 1
            continue
        accepted = session.accept(data)
        if accepted is not None:
            stale = time.monotonic() + 5
            if output is not None:
                output.write(json.dumps(accepted, separators=(",", ":")) + "\n")
                output.flush()
