"""The zccache version probe must say why it failed (stub binaries, no mocks)."""

from __future__ import annotations

from pathlib import Path

import pytest

from ci.meson import native_launchers
from ci.meson.native_launchers import get_zccache_version


pytestmark = pytest.mark.skipif(
    native_launchers.sys.platform == "win32", reason="stubs are shell scripts"
)


def _stub(tmp_path: Path, body: str) -> str:
    path = tmp_path / "zccache"
    path.write_text(f"#!/bin/sh\n{body}\n", encoding="utf-8")
    path.chmod(0o755)
    return str(path)


def test_slow_first_launch_is_waited_for(tmp_path: Path) -> None:
    # A merge-queue runner needed more than 10 s for the first launch.
    stub = _stub(tmp_path, "sleep 11\necho 'zccache 1.15.29'")
    assert get_zccache_version(stub) == "zccache 1.15.29"


def test_timeout_is_reported_as_a_timeout(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(native_launchers, "ZCCACHE_VERSION_TIMEOUT_S", 1)
    stub = _stub(tmp_path, "exec sleep 20")
    with pytest.raises(RuntimeError, match="did not answer within 1 s"):
        _ = get_zccache_version(stub)


def test_failing_binary_reports_exit_code_and_stderr(tmp_path: Path) -> None:
    stub = _stub(tmp_path, "echo 'bad glibc' >&2\nexit 3")
    with pytest.raises(RuntimeError, match="exited with code 3: bad glibc"):
        _ = get_zccache_version(stub)


def test_unlaunchable_binary_reports_the_cause(tmp_path: Path) -> None:
    with pytest.raises(RuntimeError, match="could not be started"):
        _ = get_zccache_version(str(tmp_path / "missing"))
