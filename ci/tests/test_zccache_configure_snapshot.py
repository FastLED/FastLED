"""A zccache configure snapshot must not touch the PCH (#3129, zccache#710)."""

import os
import shutil
from pathlib import Path

import pytest

from ci.meson.compiler import get_meson_executable
from ci.meson.meson_setup_execute import run_meson_setup_command
from ci.meson.meson_setup_phases import (
    CompilerDetection,
    MarkerPaths,
    SourceHashes,
)


_PCH_FILES = ("test_pch.h.pch", "test_pch.h.pch.input_hash", "test_pch.h.d.cache")


def test_snapshot_keeps_current_pch_and_never_restores_an_old_one(
    tmp_path: Path, capfd: pytest.CaptureFixture[str]
) -> None:
    zccache = shutil.which("zccache")
    assert zccache is not None, "zccache is a pinned dependency"
    build_dir = tmp_path / "build"
    pch_dir = build_dir / "tests"
    (tmp_path / "meson.build").write_text("project('snapshot')\n")
    inputs = tmp_path / "inputs.hash"
    env = {**os.environ, "ZCCACHE_CACHE_DIR": str(tmp_path / "cache")}

    def configure(*args: str) -> str:
        assert run_meson_setup_command(
            cmd=[
                zccache,
                "meson",
                "configure",
                "--source-dir",
                ".",
                "--build-dir",
                str(build_dir),
                "--meson-bin",
                get_meson_executable(),
                "--no-walk",
                "--input-file",
                "meson.build",
                "--input-file",
                str(inputs),
                "--",
                *args,
            ],
            source_dir=tmp_path,
            build_dir=build_dir,
            env=env,
            markers=MarkerPaths.for_build_dir(build_dir),
            hashes=SourceHashes("", "", "", [], 0.0),
            debug=False,
            check=False,
            build_mode="quick",
            native_linker="",
            native_linker_identity="",
            native_linker_changed=False,
            enable_examples=False,
            enable_full_examples=False,
            enable_unit_tests=True,
            use_thin_archives=False,
            compiler=CompilerDetection("", "", "", None, None, "", ""),
        )
        return capfd.readouterr().out

    inputs.write_text("one")
    configure()
    pch_dir.mkdir()
    for name in _PCH_FILES:
        (pch_dir / name).write_text("built")

    # Capture a snapshot while the build directory holds a built PCH.
    inputs.write_text("two")
    assert "[zccache-meson] miss" in configure("--reconfigure")

    # A hit must neither delete nor overwrite the PCH built since then.
    for name in _PCH_FILES:
        (pch_dir / name).write_text("rebuilt")
    assert "[zccache-meson] hit" in configure("--reconfigure")
    contents = {p.name: p.read_text() for p in pch_dir.iterdir()}
    assert contents == dict.fromkeys(_PCH_FILES, "rebuilt")

    # After a clean, the same snapshot must not bring the old PCH back.
    shutil.rmtree(build_dir)
    assert "[zccache-meson] hit" in configure("--reconfigure")
    assert (build_dir / "build.ninja").is_file()
    assert not pch_dir.exists()
