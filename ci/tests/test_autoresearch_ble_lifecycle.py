"""`--ble --ble-lifecycle` must prove each phase with its own pong (FastLED#3955)."""

import asyncio
import json
from collections.abc import AsyncIterator
from typing import ClassVar, cast

import pytest

from ci.autoresearch import ble
from ci.autoresearch.args import Args


async def _no_sleep(_seconds: float) -> None:
    return None


class FakeResponse:
    def __init__(self, data: dict[str, object]) -> None:
        self.data = data


class FakeSerial:
    calls: ClassVar[list[str]] = []

    def __init__(self, *_args: object, **_kwargs: object) -> None:
        pass

    async def connect(self, **_kwargs: object) -> None:
        pass

    async def close(self) -> None:
        pass

    async def send(
        self, method: str, _params: dict[str, object], timeout: float
    ) -> FakeResponse:
        del timeout
        self.calls.append(method)
        return FakeResponse({"success": True, "device_name": "FastLED-RP2350"})


class FakeGatt:
    """Keeps the last TX value across connections, as the peripheral does."""

    tx_value: ClassVar[bytes] = b""

    async def read_gatt_char(self, _uuid: str) -> bytes:
        return FakeGatt.tx_value


class FakeBle:
    connects: ClassVar[int] = 0
    dead_after: ClassVar[int] = 99
    replay_id: ClassVar[int | None] = None

    def __init__(self, **_kwargs: object) -> None:
        self._client = FakeGatt()
        self._pong: str | None = None

    async def connect(self) -> None:
        FakeBle.connects += 1

    async def close(self) -> None:
        pass

    async def write(self, data: str) -> None:
        if FakeBle.connects > FakeBle.dead_after:
            if FakeBle.replay_id is not None:
                self._pong = json.dumps(
                    {"id": FakeBle.replay_id, "result": {"message": "pong"}}
                )
            return
        request = cast(dict[str, object], json.loads(data))
        self._pong = json.dumps({"id": request["id"], "result": {"message": "pong"}})
        FakeGatt.tx_value = self._pong.encode()

    async def read_lines(self, timeout: float) -> AsyncIterator[str]:
        del timeout
        if self._pong is not None:
            yield self._pong


@pytest.fixture(autouse=True)
def fakes(monkeypatch: pytest.MonkeyPatch) -> None:
    FakeSerial.calls = []
    FakeGatt.tx_value = b""
    FakeBle.connects = 0
    FakeBle.dead_after = 99
    FakeBle.replay_id = None
    monkeypatch.setattr(ble, "RpcClient", FakeSerial)
    monkeypatch.setattr(ble, "BleInterface", FakeBle)
    monkeypatch.setattr(ble.asyncio, "sleep", _no_sleep)


def _run(lifecycle: bool) -> int:
    return asyncio.run(ble.run_ble_autoresearch("port", None, lifecycle=lifecycle))


def test_plain_ble_connects_once() -> None:
    assert _run(lifecycle=False) == 0
    assert FakeBle.connects == 1


def test_lifecycle_reconnects_then_restarts_without_reset() -> None:
    assert _run(lifecycle=True) == 0
    assert FakeBle.connects == 3
    changes = [c for c in FakeSerial.calls if c != "bleStatus"]
    assert changes[:3] == ["startBle", "stopBle", "startBle"]


def test_stale_pong_does_not_pass_a_dead_reconnect() -> None:
    FakeBle.dead_after = 1
    assert _run(lifecycle=True) == 1


def test_late_notification_from_an_earlier_phase_is_not_a_pong() -> None:
    FakeBle.dead_after = 1
    FakeBle.replay_id = 1
    assert _run(lifecycle=True) == 1


def test_lifecycle_flag_requires_ble() -> None:
    assert Args.parse_args(["rp2350w", "--ble", "--ble-lifecycle"]).ble_lifecycle
    with pytest.raises(SystemExit):
        Args.parse_args(["rp2350w", "--ble-lifecycle"])
