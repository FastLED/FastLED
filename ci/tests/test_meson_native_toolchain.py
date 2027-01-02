"""Regression coverage for platform-specific Meson compiler selection."""

from __future__ import annotations

import os
import unittest
from contextlib import ExitStack
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest.mock import patch

from ci.meson.meson_setup_execute import (
    _resolve_xcode_sdk_root,
    _resolve_xcode_tool,
    build_setup_env,
    detect_compiler_and_cache,
    write_meson_native_file,
)
from ci.meson.meson_setup_phases import CompilerDetection, MarkerPaths
from ci.meson.native_launchers import SoldrClang
from ci.meson.runner_helpers import _start_zccache_session
from ci.meson.sanitizer_env import setup_sanitizer_env


class TestMesonNativeToolchain(unittest.TestCase):
    def test_unknown_compiler_marker_forces_fresh_meson_discovery(self) -> None:
        """Missing and unreadable identities must not bless Meson's old compiler."""
        from ci.meson.build_config import setup_meson_build

        for unreadable in (False, True):
            with self.subTest(unreadable=unreadable), TemporaryDirectory() as temp_dir:
                root = Path(temp_dir)
                (root / "meson-info").mkdir()
                markers = MarkerPaths.for_build_dir(root)
                if unreadable:
                    markers.compiler_version.mkdir()
                with ExitStack() as stack:
                    for name, result in {
                        "resolve_native_linker": ("reld", "reld"),
                        "check_meson_version_compatibility": (True, ""),
                        "compute_source_hashes": SimpleNamespace(max_tests_dir_mtime=0),
                        "check_reconfigure_markers": SimpleNamespace(
                            force_reconfigure=False
                        ),
                        "check_meson_build_modified": False,
                        "detect_test_file_changes": False,
                        "detect_example_file_changes": None,
                        "check_obsolete_zig_wrappers": None,
                        "detect_compiler_and_cache": self._compiler(),
                        "cleanup_build_artifacts": None,
                        "write_meson_native_file": None,
                        "build_setup_env": {},
                        "run_meson_setup_command": True,
                    }.items():
                        stack.enter_context(
                            patch(f"ci.meson.build_config.{name}", return_value=result)
                        )
                    command = stack.enter_context(
                        patch(
                            "ci.meson.build_config.build_meson_setup_cmd",
                            return_value=["meson"],
                        )
                    )
                    self.assertTrue(setup_meson_build(root, root, build_mode="quick"))
                    self.assertTrue(command.call_args.kwargs.get("wipe", False))
                    self.assertFalse(command.call_args.kwargs["reconfigure"])

    def test_same_version_provider_switch_invalidates_cached_compiler(self) -> None:
        """Switch both directions even when compiler versions and marker ages match."""
        with TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            markers = MarkerPaths.for_build_dir(root)
            ctc = root / "ctc-clang++"
            soldr = root / "soldr-clang++"
            ctc.touch()
            soldr.touch()

            def selected_compiler() -> str:
                """Return the raw compiler of the selected provider."""
                provider = os.environ["FASTLED_NATIVE_CLANG"]
                return str(soldr if provider == "soldr" else ctc)

            with (
                patch("ci.meson.meson_setup_execute.sys.platform", "linux"),
                patch(
                    "ci.meson.meson_setup_execute.shutil.which", return_value=str(ctc)
                ),
                patch(
                    "ci.meson.meson_setup_execute._find_zccache_binary",
                    return_value="/venv/zccache",
                ),
                patch(
                    "ci.meson.meson_setup_execute.get_zccache_version",
                    return_value="1.15.6",
                ),
                patch(
                    "ci.meson.meson_setup_execute._resolve_fast_compiler_binary",
                    side_effect=selected_compiler,
                ),
                patch(
                    "ci.meson.meson_setup_execute.get_compiler_version",
                    return_value="clang version 21.1.5",
                ) as get_version,
            ):
                identities: list[str] = []
                for provider in (
                    "clang-tool-chain",
                    "soldr",
                    "clang-tool-chain",
                    "clang-tool-chain",
                ):
                    with patch.dict(os.environ, {"FASTLED_NATIVE_CLANG": provider}):
                        detected = detect_compiler_and_cache(markers, False, "quick")
                    identities.append(detected.compiler_version)
                    markers.compiler_version.write_text(
                        detected.compiler_version, encoding="utf-8"
                    )
                    newer = max(ctc.stat().st_mtime, soldr.stat().st_mtime) + 10
                    os.utime(markers.compiler_version, (newer, newer))

                changed = ctc.stat().st_mtime + 20
                os.utime(ctc, (changed, changed))
                with patch.dict(
                    os.environ, {"FASTLED_NATIVE_CLANG": "clang-tool-chain"}
                ):
                    updated = detect_compiler_and_cache(markers, False, "quick")

            self.assertNotEqual(identities[0], identities[1])
            self.assertEqual(identities[0], identities[2])
            self.assertEqual(identities[2], identities[3])
            self.assertNotEqual(identities[3], updated.compiler_version)
            self.assertEqual(get_version.call_count, 4)

    def test_soldr_build_needs_no_clang_tool_chain_wrappers(self) -> None:
        with TemporaryDirectory() as temp_dir:
            root = Path(temp_dir)
            soldr = SoldrClang(
                cc=(root / "clang").as_posix(),
                cxx=(root / "clang++").as_posix(),
                ar=(root / "llvm-ar").as_posix(),
            )
            Path(soldr.cxx).touch()
            native_file = root / "native.ini"
            with (
                patch.dict(os.environ, {"FASTLED_NATIVE_CLANG": "soldr"}),
                patch("ci.meson.meson_setup_execute.sys.platform", "linux"),
                patch("ci.meson.meson_setup_execute.shutil.which", return_value=None),
                patch(
                    "ci.meson.meson_setup_execute.resolve_soldr_clang",
                    return_value=soldr,
                ),
                patch(
                    "ci.meson.native_launchers.resolve_soldr_clang",
                    return_value=soldr,
                ),
                patch(
                    "ci.meson.meson_setup_execute._find_zccache_binary",
                    return_value="/venv/zccache",
                ),
                patch(
                    "ci.meson.meson_setup_execute.get_zccache_version",
                    return_value="1.15.6",
                ),
                patch(
                    "ci.meson.meson_setup_execute.get_compiler_version",
                    return_value="clang version 21.1.5",
                ),
            ):
                compiler = detect_compiler_and_cache(
                    MarkerPaths.for_build_dir(root), False, "quick"
                )
                write_meson_native_file(
                    native_file_path=native_file,
                    compiler=compiler,
                    build_mode="quick",
                )
                env = build_setup_env(compiler, build_mode="quick")
            content = native_file.read_text(encoding="utf-8")

        self.assertIn(soldr.cxx, content)
        self.assertNotIn("clang-tool-chain-", content)
        self.assertEqual(
            (env["CC"], env["CXX"], env["AR"]), (soldr.cc, soldr.cxx, soldr.ar)
        )

    def test_clang_tool_chain_hosts_still_require_the_wrappers(self) -> None:
        for host, provider in (
            ("linux", "clang-tool-chain"),
            ("darwin", "soldr"),
            ("win32", "soldr"),
        ):
            with (
                self.subTest(host=host, provider=provider),
                TemporaryDirectory() as temp_dir,
                patch.dict(os.environ, {"FASTLED_NATIVE_CLANG": provider}),
                patch("ci.meson.meson_setup_execute.sys.platform", host),
                patch("ci.meson.meson_setup_execute.shutil.which", return_value=None),
                patch(
                    "ci.meson.meson_setup_execute._find_zccache_binary",
                    return_value="/venv/zccache",
                ),
                self.assertRaisesRegex(RuntimeError, "clang-tool-chain wrapper"),
            ):
                detect_compiler_and_cache(
                    MarkerPaths.for_build_dir(Path(temp_dir)), False, "quick"
                )

    def test_docker_selects_zccache_for_pch_consumers(self) -> None:
        with (
            TemporaryDirectory() as temp_dir,
            patch.dict(os.environ, {"FASTLED_DOCKER": "1"}),
        ):
            detected = detect_compiler_and_cache(
                MarkerPaths.for_build_dir(Path(temp_dir)),
                verbose=False,
                build_mode="quick",
            )
        self.assertIsNotNone(detected.cache_binary)
        self.assertEqual(detected.cache_name, "zccache")

    def test_missing_zccache_fails_during_setup(self) -> None:
        with (
            TemporaryDirectory() as temp_dir,
            patch(
                "ci.meson.meson_setup_execute._find_zccache_binary", return_value=None
            ),
        ):
            with self.assertRaisesRegex(RuntimeError, "zccache.*required"):
                detect_compiler_and_cache(
                    MarkerPaths.for_build_dir(Path(temp_dir)),
                    verbose=False,
                    build_mode="quick",
                )

    def test_old_or_unknown_zccache_fails_during_setup(self) -> None:
        for version in ("zccache 1.15.5", "", "unknown"):
            with self.subTest(version=version), TemporaryDirectory() as temp_dir:
                markers = MarkerPaths.for_build_dir(Path(temp_dir))
                markers.zccache_version.write_text("zccache 1.15.6", encoding="utf-8")
                with patch(
                    "ci.meson.meson_setup_execute.get_zccache_version",
                    return_value=version,
                ):
                    with self.assertRaisesRegex(RuntimeError, "1.15.6"):
                        detect_compiler_and_cache(
                            markers,
                            verbose=False,
                            build_mode="quick",
                        )

    @staticmethod
    def _compiler() -> CompilerDetection:
        return CompilerDetection(
            clang_wrapper="/venv/clang-tool-chain-c",
            clangxx_wrapper="/venv/clang-tool-chain-cpp",
            llvm_ar_wrapper="/venv/clang-tool-chain-ar",
            cache_binary=None,
            cache_name=None,
            compiler_version="clang 19",
            zccache_version="",
        )

    def test_xcode_tool_resolution_uses_running_process(self) -> None:
        completed = SimpleNamespace(
            returncode=0,
            stdout="/Applications/Xcode.app/usr/bin/clang\n",
            stderr="",
        )
        with patch(
            "ci.meson.meson_setup_execute.RunningProcess.run",
            return_value=completed,
        ) as run:
            path = _resolve_xcode_tool("clang")

        self.assertEqual(path, "/Applications/Xcode.app/usr/bin/clang")
        run.assert_called_once_with(
            ["xcrun", "--find", "clang"],
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            text=True,
            timeout=10,
            check=False,
        )

    def test_xcode_tool_resolution_propagates_failure(self) -> None:
        completed = SimpleNamespace(returncode=1, stdout="", stderr="not found")
        with (
            patch(
                "ci.meson.meson_setup_execute.RunningProcess.run",
                return_value=completed,
            ),
            self.assertRaisesRegex(RuntimeError, "not found"),
        ):
            _resolve_xcode_tool("clang")

    def test_xcode_sdk_root_resolution_uses_running_process(self) -> None:
        completed = SimpleNamespace(
            returncode=0,
            stdout="/Applications/Xcode.app/SDKs/MacOSX.sdk\n",
            stderr="",
        )
        with patch(
            "ci.meson.meson_setup_execute.RunningProcess.run",
            return_value=completed,
        ) as run:
            path = _resolve_xcode_sdk_root()

        self.assertEqual(path, "/Applications/Xcode.app/SDKs/MacOSX.sdk")
        run.assert_called_once_with(
            ["xcrun", "--sdk", "macosx", "--show-sdk-path"],
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            text=True,
            timeout=10,
            check=False,
        )

    def test_apple_debug_uses_one_xcode_toolchain(self) -> None:
        """Sanitized Apple objects and runtimes must have matching ASan ABIs."""
        compiler = self._compiler()
        xcode_tools = {
            "clang": "/Applications/Xcode.app/usr/bin/clang",
            "clang++": "/Applications/Xcode.app/usr/bin/clang++",
            "ar": "/Applications/Xcode.app/usr/bin/ar",
        }

        with TemporaryDirectory() as temp_dir:
            native_file = Path(temp_dir) / "native.ini"
            with (
                patch("ci.meson.meson_setup_execute.sys.platform", "darwin"),
                patch("ci.meson.meson_setup_execute.os.name", "posix"),
                patch(
                    "ci.meson.meson_setup_execute._resolve_xcode_tool",
                    side_effect=xcode_tools.__getitem__,
                ),
                patch(
                    "ci.meson.meson_setup_execute._resolve_xcode_sdk_root",
                    return_value="/Applications/Xcode.app/SDKs/MacOSX.sdk",
                ),
            ):
                write_meson_native_file(
                    native_file_path=native_file,
                    compiler=compiler,
                    build_mode="debug",
                )

            content = native_file.read_text(encoding="utf-8")

        self.assertIn("c = ['/Applications/Xcode.app/usr/bin/clang']", content)
        self.assertIn("cpp = ['/Applications/Xcode.app/usr/bin/clang++']", content)
        self.assertIn("ar = ['/Applications/Xcode.app/usr/bin/ar']", content)
        self.assertIn("system = 'darwin'", content)
        self.assertIn(
            "cpp_args = ['-isysroot', '/Applications/Xcode.app/SDKs/MacOSX.sdk']",
            content,
        )
        self.assertIn(
            "cpp_link_args = ['-isysroot', '/Applications/Xcode.app/SDKs/MacOSX.sdk']",
            content,
        )
        self.assertNotIn("clang-tool-chain-cpp", content)

    def test_apple_debug_ignores_stale_compiler_version_marker(self) -> None:
        """Migrating from Clang 19 must invalidate incompatible ASan objects."""
        with TemporaryDirectory() as temp_dir:
            temp_path = Path(temp_dir)
            markers = MarkerPaths.for_build_dir(temp_path)
            xcode_clangxx = temp_path / "Xcode" / "usr" / "bin" / "clang++"
            xcode_clangxx.parent.mkdir(parents=True)
            xcode_clangxx.touch()
            markers.compiler_version.write_text("clang 19", encoding="utf-8")
            newer_marker_time = xcode_clangxx.stat().st_mtime + 10
            os.utime(markers.compiler_version, (newer_marker_time, newer_marker_time))

            wrappers = {
                "clang-tool-chain-c": "/venv/clang-tool-chain-c",
                "clang-tool-chain-cpp": "/venv/clang-tool-chain-cpp",
                "clang-tool-chain-ar": "/venv/clang-tool-chain-ar",
            }
            with (
                patch("ci.meson.meson_setup_execute.sys.platform", "darwin"),
                patch(
                    "ci.meson.meson_setup_execute.shutil.which",
                    side_effect=wrappers.get,
                ),
                patch(
                    "ci.meson.meson_setup_execute._resolve_xcode_tool",
                    return_value=str(xcode_clangxx),
                ),
                patch(
                    "ci.meson.meson_setup_execute._find_zccache_binary",
                    return_value="/venv/zccache",
                ),
                patch(
                    "ci.meson.meson_setup_execute.get_zccache_version",
                    return_value="1.15.6",
                ),
                patch(
                    "ci.meson.meson_setup_execute.get_compiler_version",
                    return_value="Apple clang 17.0.0",
                ) as get_version,
            ):
                detected = detect_compiler_and_cache(
                    markers, verbose=False, build_mode="debug"
                )

        self.assertEqual(detected.compiler_version, "Apple clang 17.0.0")
        get_version.assert_called_once_with(str(xcode_clangxx))

    def test_apple_debug_setup_environment_uses_xcode_tools(self) -> None:
        xcode_tools = {
            "clang": "/Xcode/usr/bin/clang",
            "clang++": "/Xcode/usr/bin/clang++",
            "ar": "/Xcode/usr/bin/ar",
        }
        with (
            patch("ci.meson.meson_setup_execute.sys.platform", "darwin"),
            patch(
                "ci.meson.meson_setup_execute._resolve_xcode_tool",
                side_effect=xcode_tools.__getitem__,
            ),
            patch(
                "ci.meson.meson_setup_execute._resolve_xcode_sdk_root",
                return_value="/Xcode/SDKs/MacOSX.sdk",
            ),
            patch(
                "ci.meson.meson_setup_execute._resolve_fast_compiler_binary"
            ) as resolve_fast,
        ):
            env = build_setup_env(self._compiler(), build_mode="debug")

        self.assertEqual(env["CC"], xcode_tools["clang"])
        self.assertEqual(env["CXX"], xcode_tools["clang++"])
        self.assertEqual(env["AR"], xcode_tools["ar"])
        self.assertEqual(env["SDKROOT"], "/Xcode/SDKs/MacOSX.sdk")
        resolve_fast.assert_not_called()

    def test_custom_pch_commands_inherit_native_cpp_args(self) -> None:
        project_root = Path(__file__).parents[2]
        for relative_path in (
            Path("ci/meson/native/meson.build"),
            Path("tests/meson.build"),
        ):
            with self.subTest(meson_file=relative_path.as_posix()):
                content = (project_root / relative_path).read_text(encoding="utf-8")
                self.assertIn("get_option('cpp_args')", content)

    def test_apple_debug_disables_unsupported_leak_detection(self) -> None:
        import clang_tool_chain

        prepared = {
            "ASAN_OPTIONS": "fast_unwind_on_malloc=0:symbolize=1:detect_leaks=1",
            "LSAN_OPTIONS": "symbolize=1",
        }
        with (
            TemporaryDirectory() as temp_dir,
            patch("ci.meson.sanitizer_env.sys.platform", "darwin"),
            patch.dict(
                clang_tool_chain.__dict__,
                {"prepare_sanitizer_environment": lambda **_kwargs: prepared},
            ),
            patch.dict(os.environ, {}, clear=True),
        ):
            source_dir = Path(temp_dir)
            suppressions = source_dir / "tests" / "lsan_suppressions.txt"
            suppressions.parent.mkdir()
            suppressions.write_text("leak:known_false_positive\n", encoding="utf-8")
            setup_sanitizer_env(source_dir, verbose=False)
            options = os.environ["ASAN_OPTIONS"].split(":")
            lsan_options = os.environ["LSAN_OPTIONS"]

        self.assertIn("fast_unwind_on_malloc=0", options)
        self.assertIn("symbolize=1", options)
        self.assertIn("detect_leaks=0", options)
        self.assertNotIn("detect_leaks=1", options)
        self.assertNotIn("suppressions=", lsan_options)

    def test_linux_keeps_default_asan_link_order_check(self) -> None:
        from ci.meson import sanitizer_env

        with (
            TemporaryDirectory() as temp_dir,
            patch("ci.meson.sanitizer_env.sys.platform", "linux"),
            patch(
                "ci.meson.native_launchers.resolve_soldr_tool",
                return_value="/soldr/llvm-symbolizer",
            ),
            patch(
                "ci.meson.native_launchers._soldr_print",
                return_value="/soldr/runtime/libclang_rt.asan.so",
            ) as query,
            patch.dict("sys.modules", {"clang_tool_chain": None}),
            patch.dict(os.environ, {"LD_LIBRARY_PATH": "/user/lib"}, clear=True),
        ):
            self.assertFalse(hasattr(sanitizer_env, "_LD_SO_PRELOAD"))
            self.assertFalse(hasattr(sanitizer_env, "_has_system_preload"))
            setup_sanitizer_env(Path(temp_dir), verbose=False)
            options = os.environ["ASAN_OPTIONS"].split(":")
            query.assert_called_once_with("--print-file-name=libclang_rt.asan.so")
            self.assertEqual(
                os.environ["LD_LIBRARY_PATH"],
                os.pathsep.join([str(Path("/soldr/runtime")), "/user/lib"]),
            )
            self.assertEqual(
                os.environ["LSAN_OPTIONS"], "fast_unwind_on_malloc=0:symbolize=1"
            )
            symbolizer = os.environ["ASAN_SYMBOLIZER_PATH"]

        self.assertIn("detect_leaks=1", options)
        self.assertNotIn("verify_asan_link_order=0", options)
        self.assertEqual(symbolizer, "/soldr/llvm-symbolizer")

    def test_soldr_preserves_sanitizer_overrides(self) -> None:
        overrides = {
            "ASAN_SYMBOLIZER_PATH": "/custom/tool",
            "ASAN_OPTIONS": "detect_leaks=0",
            "LSAN_OPTIONS": "verbosity=1",
        }
        with (
            TemporaryDirectory() as temp_dir,
            patch("ci.meson.sanitizer_env.sys.platform", "linux"),
            patch(
                "ci.meson.native_launchers.resolve_soldr_tool",
                return_value="/soldr/llvm-symbolizer",
            ),
            patch(
                "ci.meson.native_launchers._soldr_print",
                return_value="/soldr/runtime/libclang_rt.asan.so",
            ),
            patch.dict(os.environ, overrides, clear=True),
        ):
            setup_sanitizer_env(Path(temp_dir), verbose=False)
            for key, value in overrides.items():
                self.assertEqual(os.environ[key], value)

            for flag in (
                "CLANG_TOOL_CHAIN_NO_AUTO",
                "CLANG_TOOL_CHAIN_NO_SANITIZER_ENV",
            ):
                with patch.dict(os.environ, {flag: "YES"}, clear=True):
                    setup_sanitizer_env(Path(temp_dir), verbose=False)
                    self.assertNotIn("ASAN_OPTIONS", os.environ)
                    self.assertNotIn("LSAN_OPTIONS", os.environ)
                    self.assertNotIn("LD_LIBRARY_PATH", os.environ)

    def test_unit_and_example_runners_share_sanitizer_setup(self) -> None:
        project_root = Path(__file__).parents[2]
        for relative_path in (
            Path("ci/meson/runner.py"),
            Path("ci/util/meson_example_runner.py"),
        ):
            with self.subTest(runner=relative_path.as_posix()):
                content = (project_root / relative_path).read_text(encoding="utf-8")
                self.assertIn("setup_sanitizer_env(source_dir, verbose)", content)
                self.assertNotIn("prepare_sanitizer_environment", content)

    def test_apple_non_debug_keeps_clang_tool_chain(self) -> None:
        compiler = self._compiler()
        with TemporaryDirectory() as temp_dir:
            native_file = Path(temp_dir) / "native.ini"
            with (
                patch("ci.meson.meson_setup_execute.sys.platform", "darwin"),
                patch("ci.meson.meson_setup_execute.os.name", "posix"),
                patch(
                    "ci.meson.meson_setup_execute._resolve_fast_native_entries",
                    return_value=SimpleNamespace(cc=None, cxx=None, ar=None),
                ),
                patch(
                    "ci.meson.meson_setup_execute._resolve_xcode_tool"
                ) as resolve_xcode,
            ):
                write_meson_native_file(
                    native_file_path=native_file,
                    compiler=compiler,
                    build_mode="quick",
                )

            content = native_file.read_text(encoding="utf-8")

        self.assertIn("c = ['/venv/clang-tool-chain-c']", content)
        self.assertIn("cpp = ['/venv/clang-tool-chain-cpp']", content)
        resolve_xcode.assert_not_called()

    def test_no_platform_sets_link_deploy_cmd(self) -> None:
        for platform, build_mode in (
            ("linux", "debug-thin"),
            ("linux", "quick"),
            ("darwin", "debug"),
            ("darwin", "quick"),
            ("win32", "quick"),
            ("win32", "debug"),
        ):
            for preset in (
                {"ZCCACHE_LINK_DEPLOY_CMD": "clang-tool-chain-libdeploy"},
                {},
            ):
                with (
                    self.subTest(
                        platform=platform, build_mode=build_mode, preset=preset
                    ),
                    patch("ci.meson.runner_helpers.sys.platform", platform),
                    patch(
                        "ci.meson.runner_helpers._find_zccache_binary",
                        return_value=None,
                    ),
                    patch.dict(os.environ, preset, clear=not preset),
                ):
                    _start_zccache_session(Path("unused"), build_mode=build_mode)
                    self.assertIsNone(os.environ.get("ZCCACHE_LINK_DEPLOY_CMD"))

    def test_start_zccache_session_defaults_and_preserves_path_remap(self) -> None:
        with (
            patch(
                "ci.meson.runner_helpers._find_zccache_binary",
                return_value=None,
            ),
            patch.dict(os.environ, {}, clear=True),
        ):
            _start_zccache_session(Path("unused"), build_mode="quick")
            self.assertEqual(os.environ.get("ZCCACHE_PATH_REMAP"), "auto")

        with (
            patch(
                "ci.meson.runner_helpers._find_zccache_binary",
                return_value=None,
            ),
            patch.dict(os.environ, {"ZCCACHE_PATH_REMAP": "off"}, clear=True),
        ):
            _start_zccache_session(Path("unused"), build_mode="quick")
            self.assertEqual(os.environ.get("ZCCACHE_PATH_REMAP"), "off")

    def test_meson_has_no_deploy_dependencies_flag(self) -> None:
        meson = Path("ci/meson/native/meson.build").read_text(encoding="utf-8")
        self.assertNotIn("--deploy-dependencies", meson)
        self.assertNotIn("deploy_link_args", meson)

    def test_examples_meson_ino_path_is_project_relative(self) -> None:
        examples_meson = Path("examples/meson.build").read_text(encoding="utf-8")
        self.assertNotIn(
            "ino_file = project_root / example_root",
            examples_meson,
        )
        self.assertIn(
            "ino_file = example_root_key + '/' + example_name + '.ino'",
            examples_meson,
        )


if __name__ == "__main__":
    unittest.main()
