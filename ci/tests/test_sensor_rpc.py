"""Exercise method discovery and the one-write transaction without hardware."""

import asyncio
from pathlib import Path

import pytest

from ci.sensor_rpc import read_settings, survey
from ci.util.json_types import JsonObject


SETTINGS: JsonObject = {"v": 1, "pir": 6, "ir": 9, "intervalMs": 500}


class Instrument:
    def __init__(self) -> None:
        self.methods = [
            "ping",
            "status",
            "getPins",
            "getConfig",
            "heapCheck",
            "sensorRead",
            "sensorConfigGet",
            "sensorConfigSave",
            "findConnectedPins",
        ]
        self.calls: list[str] = []
        self.saved: "JsonObject | None" = None
        self.break_method = ""
        self.broken: JsonObject = {}
        self.t = 0

    async def call(self, name: str, args: "JsonObject | None") -> JsonObject:
        self.calls.append(name)
        if name == "rpc.discover":
            return {"schema": [[method, "args"] for method in self.methods]}
        assert name in self.methods
        self.t += 100
        if name == self.break_method:
            return self.broken
        if name == "sensorRead":
            return {
                "device": "bench",
                "uptimeMs": self.t,
                "levels": {"6": 0, "9": self.calls.count(name) % 2},
            }
        if name == "sensorConfigGet":
            return {"device": "bench", "settings": self.saved}
        if name == "sensorConfigSave":
            assert args == {"device": "bench", "settings": SETTINGS}
            self.saved = SETTINGS.copy()
            return {"device": "bench", "success": True, "changed": True}
        if name == "ping":
            return {"uptimeMs": self.t}
        return {"success": True, "secret": "redacted-value", "intact": True}


def test_reads_only_advertised_capabilities_and_counts_changes() -> None:
    board = Instrument()
    result = asyncio.run(survey(board.call, samples=3, interval_ms=50))
    assert result["changes"] == {"6": 0, "9": 2}
    assert board.calls == [
        "rpc.discover",
        "ping",
        "ping",
        "sensorRead",
        "sensorRead",
        "sensorRead",
        "status",
        "getPins",
        "getConfig",
        "heapCheck",
        "sensorConfigGet",
    ]
    assert "redacted-value" not in str(result)


def test_legacy_rpc_survey() -> None:
    board = Instrument()
    board.methods = ["ping", "status", "getPins", "getConfig"]
    result = asyncio.run(survey(board.call))
    assert "levels" not in result
    assert board.calls == [
        "rpc.discover",
        "ping",
        "ping",
        "status",
        "getPins",
        "getConfig",
    ]


def test_no_ping_uses_sensor_clock_and_writes_once() -> None:
    board = Instrument()
    board.methods.remove("ping")
    result = asyncio.run(survey(board.call, device="bench", save=SETTINGS))
    assert board.calls.count("sensorRead") >= 2
    assert board.calls[-3:] == [
        "sensorConfigGet",
        "sensorConfigSave",
        "sensorConfigGet",
    ]
    assert result["settings"] == SETTINGS
    asyncio.run(survey(board.call, device="bench", save=SETTINGS))
    assert board.calls.count("sensorConfigSave") == 1


@pytest.mark.parametrize(
    ("method", "broken"),
    [
        ("ping", {"uptimeMs": 1}),
        ("heapCheck", {"intact": False}),
        (
            "sensorRead",
            {"device": "other", "uptimeMs": 9999, "levels": {"6": 0, "9": 1}},
        ),
        (
            "sensorRead",
            {"device": "bench", "uptimeMs": 9999, "levels": {"6": True, "9": 1}},
        ),
        ("sensorRead", {"device": "bench", "uptimeMs": 9999, "levels": {"6": 1}}),
        ("sensorConfigGet", {"device": "other", "settings": None}),
        ("sensorConfigGet", {"device": "bench", "settings": {**SETTINGS, "v": True}}),
        ("sensorConfigGet", {"device": "bench"}),
        ("sensorConfigSave", {"device": "bench", "success": 1, "changed": True}),
        ("sensorConfigSave", {"device": "bench", "success": True, "changed": True}),
    ],
)
def test_fails_closed(method: str, broken: JsonObject) -> None:
    board = Instrument()
    board.break_method = method
    board.broken = broken
    with pytest.raises(ValueError):
        asyncio.run(survey(board.call, device="bench", save=SETTINGS))
    assert board.calls.count("sensorConfigSave") == int(method == "sensorConfigSave")


@pytest.mark.parametrize(
    "payload",
    [
        "{}",
        " " * 1025,
        '{"v":1,"pir":64,"ir":9,"intervalMs":500}',
        '{"v":true,"pir":6,"ir":9,"intervalMs":500}',
        '{"v":1,"pir":6,"ir":6,"intervalMs":500}',
        '{"v":1,"pir":6,"ir":9,"intervalMs":60001}',
        '{"v":1,"pir":6,"ir":9,"intervalMs":49}',
        '{"v":1,"pir":6,"ir":9,"intervalMs":500,"pir":8}',
    ],
)
def test_invalid_file(tmp_path: Path, payload: str) -> None:
    path = tmp_path / "in.json"
    path.write_text(payload)
    with pytest.raises(ValueError):
        read_settings(path)


def test_no_target_no_write() -> None:
    board = Instrument()
    with pytest.raises(ValueError):
        asyncio.run(survey(board.call, save=SETTINGS))
    assert board.calls == []


def test_unready_or_read_only_adapter_never_saves() -> None:
    board = Instrument()
    board.broken = {"ready": False}
    board.break_method = "status"
    with pytest.raises(ValueError):
        asyncio.run(survey(board.call, device="bench", save=SETTINGS))
    assert "sensorConfigSave" not in board.calls
    board.methods.remove("sensorConfigSave")
    board.break_method = ""
    with pytest.raises(ValueError):
        asyncio.run(survey(board.call, device="bench", save=SETTINGS))


def test_readback_must_not_confuse_bool_with_int() -> None:
    board = Instrument()

    async def call(name: str, args: "JsonObject | None") -> JsonObject:
        reply = await board.call(name, args)
        if name == "sensorConfigGet" and board.saved:
            reply["settings"] = {**board.saved, "v": True}
        return reply

    with pytest.raises(ValueError):
        asyncio.run(survey(call, device="bench", save=SETTINGS))
    assert board.calls.count("sensorConfigSave") == 1


def test_uncertain_save_never_retried() -> None:
    board = Instrument()

    async def call(name: str, args: "JsonObject | None") -> JsonObject:
        result = await board.call(name, args)
        if name == "sensorConfigSave":
            raise asyncio.TimeoutError
        return result

    with pytest.raises(asyncio.TimeoutError):
        asyncio.run(survey(call, device="bench", save=SETTINGS))
    assert board.calls.count("sensorConfigSave") == 1
    result = asyncio.run(survey(board.call, device="bench"))
    assert result["settings"] == SETTINGS


def test_first_read_can_share_ping_tick_but_later_samples_must_advance() -> None:
    board = Instrument()
    board.break_method = "sensorRead"
    board.broken = {"device": "bench", "uptimeMs": 200, "levels": {"6": 0}}
    assert asyncio.run(survey(board.call))["uptimeMs"] == 200
    board.t = 0
    with pytest.raises(ValueError, match="stalled uptime"):
        asyncio.run(survey(board.call, samples=2, interval_ms=50))
    board.t = 0
    board.broken["uptimeMs"] = 199
    with pytest.raises(ValueError, match="stalled uptime"):
        asyncio.run(survey(board.call))
