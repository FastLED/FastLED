"""Plan, capture or replay sensor evidence without controlling hardware."""

import argparse
import json
import socket
from collections.abc import Iterator
from ipaddress import IPv4Address
from pathlib import Path

from ci.sensor_preflight import preflight
from ci.sensor_telemetry import (
    EXCLUDED,
    MAX_RECORDS,
    XIAO,
    Evidence,
    Profile,
    Reading,
    Session,
    receive,
)
from ci.util.json_types import load_json


def lines(path: Path) -> Iterator[bytes]:
    with path.open("rb") as stream:
        for _ in range(MAX_RECORDS):
            row = stream.readline(4097)
            if not row:
                return
            if len(row) > 4096:
                raise ValueError("oversized record")
            yield row
        if stream.read(1):
            raise ValueError("too many records")


def legacy(path: Path, source: str, bias_boot: int) -> Iterator[dict[str, object]]:
    """Replay historical XIAO samples. Missing wire IDs prevent trial attribution."""
    if bias_boot < 1:
        raise ValueError("bias boot numbers start at one")
    session = Session(Profile("legacy"))
    epoch = -1.0
    boot = 1
    for row in lines(path):
        data = load_json(row.decode("utf-8"))
        if not isinstance(data, list) or len(data) != 4:
            raise ValueError("bad legacy row")
        stamp, ip, ms, pins = data
        if (
            ip != source
            or isinstance(stamp, bool)
            or not isinstance(stamp, (int, float))
            or not 0 <= stamp < 253402300800  # Unix seconds before year 10000
            or stamp <= epoch
        ):
            raise ValueError("wrong source or stale host timestamp")
        if (
            type(ms) is not int
            or not 0 <= ms <= 0xFFFFFFFF
            or not isinstance(pins, list)
            or len(pins) != 11
        ):
            raise ValueError("invalid XIAO capture")
        if ms < session.ms:
            yield session.report()
            session = Session(Profile("legacy"))
            boot += 1
        if ms == session.ms:
            raise ValueError("duplicate legacy uptime")
        session.ms = ms
        session.boot = str(boot)
        session.count += 1
        epoch = stamp
        phase = "baseline"
        if boot == bias_boot:
            phase = "up" if ms >= 60000 or ms // 10000 % 2 == 0 else "down"
        for label, raw in zip(XIAO, pins, strict=True):
            session.evidence.setdefault(label, Evidence()).observe(
                Reading.parse(raw), phase, 0
            )
    if bias_boot > boot or not session.count:
        raise ValueError("requested bias boot absent from capture")
    yield session.report()


class Args(argparse.Namespace):
    command: str
    device: str
    allow: str
    bias: str
    path: Path
    source: str
    bias_boot: int
    bind: str
    port: int
    seconds: float
    output: Path


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    for name in ("plan", "preflight", "collect", "replay", "legacy"):
        sub = commands.add_parser(name)
        if name != "legacy":
            sub.add_argument("--device", required=True)
            sub.add_argument(
                "--allow",
                default="",
                help="reviewed XIAO ESP32-S3 D labels, comma separated",
            )
            sub.add_argument(
                "--bias", default="", help="pins separately approved for weak bias"
            )
        if name in ("replay", "legacy", "preflight"):
            sub.add_argument("path", type=Path)
        if name in ("collect", "legacy"):
            sub.add_argument("--source", required=True)
        if name == "legacy":
            sub.add_argument("--bias-boot", type=int, required=True)
        if name == "collect":
            sub.add_argument("--bind", default="127.0.0.1")
            sub.add_argument("--port", type=int, default=41939)
            sub.add_argument("--seconds", type=float, default=30)
            sub.add_argument("--output", type=Path, required=True)
    args = parser.parse_args(argv, namespace=Args())
    try:
        if args.command == "legacy":
            reports = list(
                legacy(args.path, str(IPv4Address(args.source)), args.bias_boot)
            )
            print(json.dumps(reports))
            return 0
        profile = Profile(args.device, args.allow, args.bias)
        if args.command == "plan":
            print(
                json.dumps(
                    {
                        "board": "XIAO ESP32-S3",
                        "passive": profile.pins,
                        "bias": sorted(profile.bias),
                        "excluded": EXCLUDED,
                        "stages": [
                            "verify power and identity",
                            "baseline",
                            "check coupling and held inputs before sensor trials",
                            "repeat isolated trials",
                            "verify restoration",
                        ],
                    }
                )
            )
            return 0
        if not profile.pins:
            raise ValueError("pass an explicit --allow list")
        if args.command == "preflight":
            report = preflight(profile, lines(args.path))
            print(json.dumps(report))
            return int(
                bool(report["hold"] or report["variable"] or report["passive_only"])
            )
        session = Session(profile)
        if args.command == "replay":
            for row in lines(args.path):
                session.accept(row.rstrip(b"\r\n"))
        else:
            if not 0 < args.seconds <= 600 or not 1 <= args.port <= 65535:
                raise ValueError("invalid duration or port")
            source = str(IPv4Address(args.source))
            with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as sock:
                sock.bind((str(IPv4Address(args.bind)), args.port))
                with args.output.open("x", encoding="utf-8") as stream:
                    receive(sock, source, session, stream, args.seconds)
        print(json.dumps(session.report()))
        return 0 if session.count else 1
    except (OSError, ValueError, RecursionError) as error:
        parser.error(str(error))


if __name__ == "__main__":
    raise SystemExit(main())
