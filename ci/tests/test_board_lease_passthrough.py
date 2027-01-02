"""The holder of a board lease can use that board through our tooling."""

from __future__ import annotations

import sys
import types
from pathlib import Path

import pytest

from ci import debug_attached
from ci.autoresearch import net
from ci.util import fbuild_runner, serial_interface


class _Stop(Exception):
    pass


@pytest.mark.parametrize(
    ("value", "expected"),
    [(None, None), ("", None), ("  ", None), ("lease-1", "lease-1")],
)
def test_lease_id_comes_from_environment(
    monkeypatch: pytest.MonkeyPatch, value: str | None, expected: str | None
) -> None:
    if value is None:
        monkeypatch.delenv("FBUILD_LEASE_ID", raising=False)
    else:
        monkeypatch.setenv("FBUILD_LEASE_ID", value)
    assert fbuild_runner.board_lease_id() == expected


@pytest.mark.parametrize("lease", ["", "lease-1"])
def test_deploy_names_the_lease(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path, lease: str
) -> None:
    seen: list[list[str]] = []

    def record(command: list[str], *_args: object, **_kwargs: object) -> None:
        seen.append(list(command))
        raise _Stop

    monkeypatch.setenv("FBUILD_LEASE_ID", lease)
    monkeypatch.setattr(fbuild_runner, "get_fbuild_executable", lambda: "fbuild")
    monkeypatch.setattr(fbuild_runner, "RunningProcess", record)
    try:
        fbuild_runner.run_fbuild_deploy(
            build_dir=tmp_path, environment="esp32s3", upload_port="TEST_PORT"
        )
    except _Stop:
        pass
    assert len(seen) == 1
    if lease:
        at = seen[0].index("--lease-id")
        assert seen[0][at + 1] == lease
    else:
        assert "--lease-id" not in seen[0]


@pytest.mark.parametrize(
    ("adapter", "monitor"),
    [
        ("FbuildSerialAdapter", "SerialMonitor"),
        ("NativeFbuildSerialAdapter", "AsyncSerialMonitor"),
    ],
)
def test_serial_attach_names_the_lease(
    monkeypatch: pytest.MonkeyPatch, adapter: str, monitor: str
) -> None:
    seen: dict[str, object] = {}

    class _Monitor:
        def __init__(self, **kwargs: object) -> None:
            seen.update(kwargs)

    fake_api = types.ModuleType("fbuild.api")
    setattr(fake_api, monitor, _Monitor)
    monkeypatch.setitem(sys.modules, "fbuild.api", fake_api)
    monkeypatch.setenv("FBUILD_LEASE_ID", "lease-1")
    getattr(serial_interface, adapter)("TEST_PORT")
    assert seen["lease_id"] == "lease-1"


LOCKS_IDLE = "Port Locks: (none)\nProject Locks: (none)\n"
LOCKS_OWN = "Port Locks:\n  OWN [HELD] open=true\nProject Locks: (none)\n"
LOCKS_OTHER = "Port Locks:\n  OTHER [HELD] open=true\nProject Locks: (none)\n"
LOCKS_BUILD = "Port Locks: (none)\nProject Locks:\n  /some/project [HELD]\n"
LOCKS_ATTACH = (
    "Port Locks: (none)\nPending Serial Attaches:\n"
    "  #1 port={} client=peer age=0s\nProject Locks: (none)\n"
)
LOCKS_FINISHED = "Port Locks: (none)\nProject Locks:\n  /some/project [FREE]\n"


@pytest.mark.parametrize(
    ("locks", "stops"),
    [
        ("", False),  # the command failed
        (LOCKS_IDLE, True),
        (LOCKS_OWN, True),
        (LOCKS_FINISHED, True),
        ("daemon is not running\n", False),  # also printed for a busy daemon
        (LOCKS_ATTACH.format("OWN"), True),
        (LOCKS_ATTACH.format("OTHER"), False),
        (LOCKS_ATTACH.format("unknown"), False),
        (LOCKS_OTHER, False),
        (LOCKS_BUILD, False),
    ],
)
def test_p4_deploy_never_stops_a_daemon_others_use(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path, locks: str, stops: bool
) -> None:
    ran: list[list[str]] = []

    class _Runner:
        def __init__(self, *_args: object, **_kwargs: object) -> None:
            raise _Stop

        @staticmethod
        def run(command: list[str], **_kwargs: object) -> types.SimpleNamespace:
            ran.append(command[1:])
            return types.SimpleNamespace(
                stdout=locks, stderr="", returncode=0 if locks else 1
            )

    for name in ("FBUILD_USE_ESPFLASH_VERIFY", "FBUILD_USE_ESPFLASH_WRITE"):
        monkeypatch.delenv(name, raising=False)
    monkeypatch.setattr(fbuild_runner, "get_fbuild_executable", lambda: "fbuild")
    monkeypatch.setattr(fbuild_runner, "RunningProcess", _Runner)
    try:
        fbuild_runner.run_fbuild_deploy(
            build_dir=tmp_path, environment="esp32p4", upload_port="OWN"
        )
    except _Stop:
        pass
    assert (["daemon", "stop"] in ran) is stops


@pytest.mark.parametrize(
    ("locks", "restarts"), [(LOCKS_OWN, True), (LOCKS_OTHER, False), ("", False)]
)
def test_reclaiming_ports_never_stops_a_daemon_others_use(
    monkeypatch: pytest.MonkeyPatch, locks: str, restarts: bool
) -> None:
    calls: list[str] = []

    class _Runner:
        @staticmethod
        def run(_command: list[str], **_kwargs: object) -> types.SimpleNamespace:
            return types.SimpleNamespace(
                stdout=locks, stderr="", returncode=0 if locks else 1
            )

    monkeypatch.setattr(fbuild_runner, "get_fbuild_executable", lambda: "fbuild")
    monkeypatch.setattr(fbuild_runner, "RunningProcess", _Runner)
    monkeypatch.setattr(net, "_port_is_locked", lambda port: port == "OWN")
    monkeypatch.setattr(
        fbuild_runner.Daemon, "stop", staticmethod(lambda: calls.append("stop"))
    )
    monkeypatch.setattr(
        fbuild_runner.Daemon,
        "ensure_running",
        staticmethod(lambda: calls.append("start")),
    )
    assert net._reclaim_stale_port_locks(["OWN", "PEER"]) is restarts
    assert calls == (["stop", "start"] if restarts else [])


def test_debug_monitor_names_the_lease(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    seen: dict[str, object] = {}

    def record(**kwargs: object) -> None:
        seen.update(kwargs)
        raise SystemExit

    monkeypatch.setenv("FBUILD_LEASE_ID", "lease-1")
    monkeypatch.setattr(debug_attached, "SerialMonitor", record)
    with pytest.raises(SystemExit):
        debug_attached.run_monitor(tmp_path, monitor_port="TEST_PORT")
    assert seen["lease_id"] == "lease-1"
