"""Linux native builds take soldr's managed clang by default (soldr#4127)."""

from __future__ import annotations

import os
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from typing import cast
from unittest.mock import patch

from mesonbuild.machinefile import parse_machine_files
from running_process import PIPE, RunningProcess

from ci.meson import native_launchers
from ci.meson.meson_setup_execute import build_setup_env
from ci.meson.meson_setup_phases import CompilerDetection
from ci.meson.native_launchers import (
    SOLDR_CLANG_ENV,
    _resolve_fast_compiler_binary,
    _resolve_fast_native_entries,
    resolve_soldr_clang,
    resolve_soldr_linker,
    resolve_soldr_tool,
    soldr_clang_requested,
)


@unittest.skipUnless(sys.platform.startswith("linux"), "soldr clang gate is Linux-only")
class TestSoldrClangGate(unittest.TestCase):
    """Exercise native compiler selection and fail-closed tool discovery."""

    def setUp(self) -> None:
        """Test the plain Linux paths; NixOS has its own test below."""
        config = patch.object(native_launchers, "nixos_clang_config", return_value=None)
        config.start()
        self.addCleanup(config.stop)

    def test_soldr_is_the_linux_default(self) -> None:
        """Only Linux uses soldr, and only an explicit request leaves it."""
        for value, platform, expected in (
            (None, "linux", True),
            ("", "linux", True),
            ("soldr", "linux", True),
            ("clang-tool-chain", "linux", False),
            (None, "darwin", False),
            ("soldr", "win32", False),
        ):
            with (
                self.subTest(value=value, platform=platform),
                patch.dict(os.environ),
                patch.object(native_launchers.sys, "platform", platform),
            ):
                os.environ.pop(SOLDR_CLANG_ENV, None)
                if value is not None:
                    os.environ[SOLDR_CLANG_ENV] = value
                self.assertIs(soldr_clang_requested(), expected)

    def test_unknown_provider_is_rejected(self) -> None:
        """A misspelled way back must not silently select soldr."""
        with patch.dict(os.environ, {SOLDR_CLANG_ENV: "ctc"}):
            with self.assertRaisesRegex(ValueError, "clang-tool-chain"):
                resolve_soldr_clang()

    def test_way_back_selects_clang_tool_chain(self) -> None:
        """The opt-out must not touch soldr at all."""
        with (
            patch.dict(os.environ, {SOLDR_CLANG_ENV: "clang-tool-chain"}),
            patch.object(native_launchers, "_soldr_print", side_effect=AssertionError),
        ):
            self.assertIsNone(resolve_soldr_clang())
            self.assertIsNone(resolve_soldr_linker())
            self.assertIsNone(resolve_soldr_tool("clang-query"))

    def test_other_tools_come_from_the_same_bundle(self) -> None:
        """Find sibling tools, and name the tool a bundle does not have."""
        with TemporaryDirectory() as tmp:
            query = Path(tmp) / "clang-query"
            query.touch()
            with (
                patch.dict(os.environ, {SOLDR_CLANG_ENV: "soldr"}),
                patch.object(
                    native_launchers,
                    "_soldr_print",
                    return_value=str(Path(tmp) / "llvm-ar"),
                ),
            ):
                self.assertEqual(resolve_soldr_tool("clang-query"), str(query))
                with self.assertRaisesRegex(RuntimeError, "llvm-symbolizer"):
                    resolve_soldr_tool("llvm-symbolizer")

    def test_nixos_launcher_passes_the_config_and_all_arguments(self) -> None:
        """The launcher must run the driver with exact arguments and status."""
        with TemporaryDirectory() as tmp:
            driver = Path(tmp) / "bundle's dir" / "clang++"
            driver.parent.mkdir()
            driver.write_text(
                "#!/bin/sh\nprintf '%s\\n' \"$@\"\nexit 7\n", encoding="utf-8"
            )
            driver.chmod(0o755)
            config = Path(tmp) / "nixos.cfg"
            launcher = native_launchers._with_config(str(driver), config)
            self.assertEqual(Path(launcher).name, "clang++")
            self.assertEqual(
                launcher, native_launchers._with_config(str(driver), config)
            )
            result = RunningProcess.run(
                [launcher, "-DX='a b'", "x.cpp"],
                stdout=PIPE,
                stderr=PIPE,
                text=True,
                encoding="utf-8",
                check=False,
            )
            self.assertEqual(result.returncode, 7)
            self.assertEqual(
                cast(str, result.stdout).splitlines(),
                [f"--config={config}", "-DX='a b'", "x.cpp"],
            )

    def test_opt_in_uses_soldr_print_paths(self) -> None:
        """Preserve tool paths through Meson parsing and setup environment."""
        with TemporaryDirectory() as tmp:
            bundle = Path(tmp) / "llvm's\\bundle"
            bundle.mkdir()
            tools: dict[str, str] = {}
            for flag, name in (
                ("--print-cc", "clang"),
                ("--print-cxx", "clang++"),
                ("--print-ar", "llvm-ar"),
                ("--print-linker", "bridge-linker"),
            ):
                path = bundle / name
                path.write_text("", encoding="utf-8")
                tools[flag] = str(path)

            def fake_run(cmd: list[str], **_: object) -> SimpleNamespace:
                """Return real fixture paths using the soldr print interface."""
                self.assertEqual(cmd[1:3], ["c++", "--clang"])
                timeout = _.get("timeout")
                self.assertTrue(
                    isinstance(timeout, (int, float)) and 0 < timeout <= 600
                )
                return SimpleNamespace(
                    returncode=0, stdout=tools[cmd[3]] + "\n", stderr=""
                )

            with (
                patch.dict(os.environ, {SOLDR_CLANG_ENV: "soldr"}),
                patch.object(
                    native_launchers.shutil, "which", return_value="/bin/soldr"
                ),
                patch.object(
                    native_launchers.RunningProcess, "run", side_effect=fake_run
                ),
            ):
                entries = _resolve_fast_native_entries()
                native_file = Path(tmp) / "native.ini"
                native_file.write_text(
                    f"[binaries]\nc = {entries.cc}\ncpp = {entries.cxx}\nar = {entries.ar}\n",
                    encoding="utf-8",
                )
                parsed = parse_machine_files([str(native_file)], tmp)["binaries"]
                self.assertEqual(parsed["c"], [tools["--print-cc"]])
                self.assertEqual(parsed["cpp"], [tools["--print-cxx"]])
                self.assertEqual(parsed["ar"], [tools["--print-ar"]])
                self.assertEqual(_resolve_fast_compiler_binary(), tools["--print-cxx"])
                self.assertEqual(resolve_soldr_linker(), tools["--print-linker"])
                compiler = CompilerDetection("", "", "", None, None, "", "")
                env = build_setup_env(compiler, build_mode="quick")
                self.assertEqual(env["CC"], tools["--print-cc"])
                self.assertEqual(env["CXX"], tools["--print-cxx"])
                self.assertEqual(env["AR"], tools["--print-ar"])

    def test_opt_in_without_soldr_fails_loudly(self) -> None:
        """Do not silently select another compiler when soldr is missing."""
        with (
            patch.dict(os.environ, {SOLDR_CLANG_ENV: "soldr"}),
            patch.object(native_launchers.shutil, "which", return_value=None),
        ):
            with self.assertRaises(RuntimeError):
                resolve_soldr_clang()

    def test_invalid_soldr_output_fails_loudly(self) -> None:
        """Reject failed queries and paths that do not name a regular file."""
        with TemporaryDirectory() as tmp:
            executable = Path(tmp) / "clang"
            executable.touch()
            for returncode, output in ((1, str(executable)), (0, tmp), (0, "")):
                with (
                    self.subTest(returncode=returncode, output=output),
                    patch.dict(os.environ, {SOLDR_CLANG_ENV: "soldr"}),
                    patch.object(
                        native_launchers.shutil, "which", return_value="/bin/soldr"
                    ),
                    patch.object(
                        native_launchers.RunningProcess,
                        "run",
                        return_value=SimpleNamespace(
                            returncode=returncode, stdout=output, stderr="query failed"
                        ),
                    ),
                ):
                    with self.assertRaisesRegex(RuntimeError, "failed"):
                        resolve_soldr_clang()
                    with self.assertRaisesRegex(RuntimeError, "failed"):
                        resolve_soldr_linker()


if __name__ == "__main__":
    unittest.main()
