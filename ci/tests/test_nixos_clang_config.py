"""The NixOS compiler config must be complete, or building must stop."""

from __future__ import annotations

from collections.abc import Iterator
from dataclasses import replace
from pathlib import Path

import pytest
from clang_tool_chain.platform import nixos

from ci.meson import native_launchers


TOOLCHAIN = nixos.NixToolchain(
    gcc_root="/nix/gcc",
    gcc_install_dir="/nix/gcc/lib/gcc/x/15",
    gcc_lib_dir="/nix/gcc-lib/lib",
    libgcc_dir="/nix/gcc/lib/gcc/x/15",
    glibc_lib_dir="/nix/glibc/lib",
    glibc_include_dir="/nix/glibc-dev/include",
    nix_ld_lib_dirs=(),
)


class Probe:
    """Stand in for the gcc probe and count how often it runs."""

    def __init__(self, toolchain: nixos.NixToolchain | None) -> None:
        self.toolchain = toolchain
        self.calls = 0

    def __call__(self) -> nixos.NixToolchain | None:
        self.calls += 1
        return self.toolchain


def _install(
    monkeypatch: pytest.MonkeyPatch,
    tmp_path: Path,
    toolchain: nixos.NixToolchain | None,
    *,
    marker: bool = True,
) -> Probe:
    probe = Probe(toolchain)
    marker_path = tmp_path / "NIXOS"
    if marker:
        marker_path.touch()
    monkeypatch.setattr(native_launchers, "_NIXOS_MARKER", marker_path)
    monkeypatch.setattr(nixos, "is_nixos", lambda: True)
    monkeypatch.setattr(nixos, "discover_nix_toolchain", probe)
    monkeypatch.setattr(Path, "home", lambda: tmp_path)
    native_launchers.nixos_clang_config.cache_clear()
    return probe


@pytest.fixture(autouse=True)
def _fresh_cache() -> Iterator[None]:
    yield
    native_launchers.nixos_clang_config.cache_clear()


@pytest.mark.parametrize("toolchain", [None, replace(TOOLCHAIN, glibc_include_dir="")])
def test_incomplete_probe_stops_and_publishes_nothing(
    monkeypatch: pytest.MonkeyPatch,
    tmp_path: Path,
    toolchain: nixos.NixToolchain | None,
) -> None:
    """A timed-out probe once surfaced as a missing features.h in lint."""
    probe = _install(monkeypatch, tmp_path, toolchain)
    with pytest.raises(RuntimeError, match="gcc"):
        native_launchers.nixos_clang_config()
    assert not list(tmp_path.rglob("nixos.cfg"))

    probe.toolchain = TOOLCHAIN
    assert native_launchers.nixos_clang_config() is not None, "failure was cached"


def test_config_is_discovered_once(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    """Parallel lint workers must not each start gcc."""
    probe = _install(monkeypatch, tmp_path, TOOLCHAIN)
    first = native_launchers.nixos_clang_config()
    assert first is not None
    assert "/nix/glibc-dev/include" in first.read_text(encoding="utf-8")
    assert native_launchers.nixos_clang_config() == first
    assert probe.calls == 1


def test_other_linux_with_nix_ld_may_lack_the_include(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    """Without the NixOS marker, /usr/include can supply the headers."""
    _install(
        monkeypatch, tmp_path, replace(TOOLCHAIN, glibc_include_dir=""), marker=False
    )
    assert native_launchers.nixos_clang_config() is not None
