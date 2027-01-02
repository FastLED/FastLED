#!/usr/bin/env python3
"""Execution-side helpers for ``setup_meson_build``.

Companion module to ``meson_setup_phases.py``. Where the phases module
handles *detection* (hashes, markers, file changes), this module handles
*execution*: compiler/cache discovery, native-file writing, environment
construction, the skip-setup branch, and the actual ``meson setup`` call.
"""
# pyright: reportMissingImports=false, reportUnknownVariableType=false

import hashlib
import os
import platform
import re
import shutil
import sys
from pathlib import Path
from typing import NamedTuple, Optional, cast

from running_process import CalledProcessError, RunningProcess, TimeoutExpired

from ci.meson.compiler import (
    get_compiler_version,
    get_meson_executable,
)
from ci.meson.io_utils import write_if_different
from ci.meson.meson_markers import (
    _write_configuration_markers,
    inject_ar_optimization_patches,
    inject_zccache_wrapping,
)
from ci.meson.meson_setup_phases import (
    CompilerDetection,
    MarkerPaths,
    SourceHashes,
)
from ci.meson.native_launchers import (
    _find_zccache_binary,
    _resolve_fast_compiler_binary,
    _resolve_fast_native_entries,
    get_zccache_version,
    resolve_soldr_clang,
    resolve_soldr_linker,
    soldr_clang_requested,
)
from ci.meson.output import print_banner
from ci.meson.path_normalization import (
    _enforce_strict_path_violations,
    normalize_meson_private_include_paths,
)
from ci.tools.reld import bridge_linker, ensure_reld
from ci.util.global_interrupt_handler import handle_keyboard_interrupt
from ci.util.output_formatter import TimestampFormatter
from ci.util.timestamp_print import ts_print as _ts_print


_RELD_NAMES = frozenset({"reld", "reld.exe"})


def _sha256_file(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def resolve_native_linker(build_mode: str) -> tuple[str, str]:
    """Select reld, FastLED's only native linker, and identify its contents.

    reld links every host build on Linux, macOS and Windows; it routes ThinLTO
    and non-ELF links to the selected compiler provider's bridge exported as
    ``RELD_BRIDGE_LINKER``. ``FASTLED_NATIVE_LINKER`` may point at a different
    reld build (e.g. a local checkout) but never at another linker.
    """
    del build_mode  # every mode, including ThinLTO release, links through reld
    requested = os.environ.get("FASTLED_NATIVE_LINKER")
    if requested is None:
        path = ensure_reld()
    else:
        path = Path(requested)
        if not path.is_absolute():
            raise ValueError("FASTLED_NATIVE_LINKER must be an absolute path")
        if path.name.lower() not in _RELD_NAMES:
            raise ValueError(
                f"FASTLED_NATIVE_LINKER must be a reld executable, got {path.name}"
            )
    if not path.is_file() or not os.access(path, os.X_OK):
        raise ValueError(f"native linker {path} is not an executable file")
    # Always overwrite: a stale RELD_BRIDGE_LINKER inherited from an older
    # shell must never win over the pinned toolchain. Every supported build
    # entry point (bash test / compile / profile) resolves this before Ninja
    # runs, and Ninja inherits it; bare `ninja` is banned by repo policy.
    soldr_linker = resolve_soldr_linker()
    bridge = Path(soldr_linker) if soldr_linker is not None else bridge_linker()
    os.environ["RELD_BRIDGE_LINKER"] = str(bridge)
    # The identity covers reld *and* its bridge, so a changed bridge relinks.
    return str(
        path
    ), f"{path}:{_sha256_file(path)}|bridge={bridge}:{_sha256_file(bridge)}"


def invalidate_native_link_outputs(build_dir: Path) -> int:
    """Relink when linker contents changed without discarding compiled objects."""
    graph = (build_dir / "build.ninja").read_text(encoding="utf-8")
    outputs = re.findall(r"^build ([^ :]+): cpp_LINKER\b", graph, re.MULTILINE)
    count = 0
    for output in outputs:
        relative = Path(output)
        if relative.is_absolute() or ".." in relative.parts:
            raise ValueError(f"Unsafe native link output in Ninja graph: {output}")
        target = build_dir / relative
        if target.is_file():
            target.unlink()
            count += 1
    return count


def _resolve_xcode_tool(tool: str) -> str:
    """Return the selected Xcode tool path without relying on PATH shims."""
    try:
        result = RunningProcess.run(
            ["xcrun", "--find", tool],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=10,
            check=False,
        )
    except KeyboardInterrupt as ki:
        handle_keyboard_interrupt(ki)
        raise
    except (CalledProcessError, TimeoutExpired, OSError, RuntimeError) as error:
        raise RuntimeError(f"Unable to resolve Xcode tool {tool!r}: {error}") from error

    if result.returncode != 0:
        detail = result.stderr.strip() if result.stderr else "unknown xcrun error"
        raise RuntimeError(f"Unable to resolve Xcode tool {tool!r}: {detail}")

    path = result.stdout.strip()
    if not path:
        raise RuntimeError(f"xcrun returned no path for Xcode tool {tool!r}")
    return path


def _resolve_xcode_sdk_root() -> str:
    """Return the active macOS SDK root for direct Xcode compiler calls."""
    try:
        result = RunningProcess.run(
            ["xcrun", "--sdk", "macosx", "--show-sdk-path"],
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=10,
            check=False,
        )
    except KeyboardInterrupt as ki:
        handle_keyboard_interrupt(ki)
        raise
    except (CalledProcessError, TimeoutExpired, OSError, RuntimeError) as error:
        raise RuntimeError(f"Unable to resolve the macOS SDK root: {error}") from error

    if result.returncode != 0:
        detail = result.stderr.strip() if result.stderr else "unknown xcrun error"
        raise RuntimeError(f"Unable to resolve the macOS SDK root: {detail}")

    path = result.stdout.strip()
    if not path:
        raise RuntimeError("xcrun returned no macOS SDK root")
    return path


def detect_compiler_and_cache(
    markers: MarkerPaths, verbose: bool, build_mode: str
) -> CompilerDetection:
    """Detect the compiler + zccache + version strings.

    Cache the compiler version via marker mtimes. Probe the selected zccache
    directly: a fallback binary can predate a marker written for another path.
    """
    # Private PCH inputs require the same wrapper for producers and consumers,
    # including Docker. Reject an incomplete installation during setup.
    cache_binary = _find_zccache_binary()
    if cache_binary is None:
        raise RuntimeError(
            "zccache is required for safe PCH compilation; run: bash ./install"
        )
    cache_name = "zccache"

    # soldr supplies every native tool path, so its builds need no wrappers.
    clang_wrapper = clangxx_wrapper = llvm_ar_wrapper = ""
    if not soldr_clang_requested():
        clang_wrapper = shutil.which("clang-tool-chain-c")
        clangxx_wrapper = shutil.which("clang-tool-chain-cpp")
        llvm_ar_wrapper = shutil.which("clang-tool-chain-ar")

        if not clang_wrapper or not clangxx_wrapper or not llvm_ar_wrapper:
            _ts_print(
                "[MESON] ERROR: clang-tool-chain wrapper commands not found in PATH"
            )
            _ts_print(
                "[MESON] Install clang-tool-chain with: uv pip install clang-tool-chain"
            )
            _ts_print("[MESON] Missing commands:")
            if not clang_wrapper:
                _ts_print("[MESON]   - clang-tool-chain-c")
            if not clangxx_wrapper:
                _ts_print("[MESON]   - clang-tool-chain-cpp")
            if not llvm_ar_wrapper:
                _ts_print("[MESON]   - clang-tool-chain-ar")
            raise RuntimeError("clang-tool-chain wrapper commands not available")

    apple_debug = sys.platform == "darwin" and build_mode == "debug"
    current_compiler_version = ""
    version_from_cache = False
    fast_compiler = None if apple_debug else _resolve_fast_compiler_binary()
    selected_clangxx = (
        _resolve_xcode_tool("clang++")
        if apple_debug
        else fast_compiler or clangxx_wrapper
    )
    clangxx_path = Path(selected_clangxx)
    compiler_identity = ""
    if sys.platform.startswith("linux"):
        provider = "soldr" if soldr_clang_requested() else "clang-tool-chain"
        modified = clangxx_path.stat().st_mtime_ns if clangxx_path.exists() else 0
        compiler_identity = f"{provider}:{selected_clangxx}:{modified}|"
    # Always query Apple debug clang. A marker written by the former Clang 19
    # toolchain can be newer than the selected Xcode binary, and reusing that
    # marker would retain ASan objects with an incompatible runtime ABI.
    if not apple_debug and markers.compiler_version.exists() and clangxx_path.exists():
        try:
            compiler_mtime = clangxx_path.stat().st_mtime
            marker_mtime = markers.compiler_version.stat().st_mtime
            if compiler_mtime < marker_mtime:
                cached_ver = markers.compiler_version.read_text(
                    encoding="utf-8"
                ).strip()
                if (
                    cached_ver
                    and cached_ver != f"{compiler_identity}unknown"
                    and cached_ver.startswith(compiler_identity)
                ):
                    current_compiler_version = cached_ver
                    version_from_cache = True
        except OSError:
            pass
    if not version_from_cache:
        current_compiler_version = compiler_identity + get_compiler_version(
            selected_clangxx
        )

    current_zccache_version = get_zccache_version(cache_binary)

    version_match = re.fullmatch(
        r"(?:zccache\s+)?(\d+)\.(\d+)\.(\d+)", current_zccache_version.strip()
    )
    if version_match is None or tuple(map(int, version_match.groups())) < (1, 15, 6):
        raise RuntimeError(
            "zccache >= 1.15.6 is required for safe PCH compilation; "
            f"selected {cache_binary} reports {current_zccache_version!r}"
        )

    if verbose:
        print(
            f"Toolchain: {current_compiler_version.removeprefix(compiler_identity)} + {cache_name}"
        )

    return CompilerDetection(
        clang_wrapper=clang_wrapper,
        clangxx_wrapper=clangxx_wrapper,
        llvm_ar_wrapper=llvm_ar_wrapper,
        cache_binary=cache_binary,
        cache_name=cache_name,
        compiler_version=current_compiler_version,
        zccache_version=current_zccache_version,
    )


def write_meson_native_file(
    *,
    native_file_path: Path,
    compiler: CompilerDetection,
    build_mode: str,
) -> None:
    """Generate/update the Meson native file with tool paths + platform info.

    The compiler entries point at the BARE ctc-clang/ctc-clang++ binaries.
    zccache wrapping is applied later as a post-patch on ``build.ninja`` via
    ``inject_zccache_wrapping`` so the meson configure-phase probes (e.g.
    ``-xc++ -E -v -``) run against the bare compiler and complete in <1s
    instead of timing out under zccache. See issue #2714.
    """
    try:
        is_windows = sys.platform.startswith("win") or os.name == "nt"
        is_darwin = sys.platform == "darwin"
        apple_builtin_options = ""

        if is_darwin and build_mode == "debug":
            # macOS 26.4 deadlocks before main() with older ASan runtimes
            # (LLVM #200447). Xcode 26.4+ contains Apple's fixed compiler-rt,
            # so compile and link sanitized Apple targets with the selected
            # Xcode toolchain as one ABI-compatible unit.
            c_compiler = f"['{_resolve_xcode_tool('clang')}']"
            cpp_compiler = f"['{_resolve_xcode_tool('clang++')}']"
            ar_tool = f"['{_resolve_xcode_tool('ar')}']"
            sdk_root = _resolve_xcode_sdk_root()
            # Directly invoking the Xcode toolchain binary does not select an
            # SDK. Apply the active macOS SDK to compiler probes, compilation,
            # and links so libc++, system libraries, and frameworks resolve.
            apple_builtin_options = f"""
[built-in options]
c_args = ['-isysroot', '{sdk_root}']
cpp_args = ['-isysroot', '{sdk_root}']
c_link_args = ['-isysroot', '{sdk_root}']
cpp_link_args = ['-isysroot', '{sdk_root}']
"""
        else:
            fast = _resolve_fast_native_entries()
            if fast.cc is not None:
                c_compiler = fast.cc
                cpp_compiler = fast.cxx
                ar_tool = fast.ar
            else:
                c_compiler = f"['{compiler.clang_wrapper}']"
                cpp_compiler = f"['{compiler.clangxx_wrapper}']"
                ar_tool = f"['{compiler.llvm_ar_wrapper}']"

        machine = platform.machine().lower()
        if machine in ("x86_64", "amd64"):
            cpu_family = "x86_64"
            cpu = "x86_64"
        elif machine in ("arm64", "aarch64"):
            cpu_family = "aarch64"
            cpu = "aarch64"
        else:
            cpu_family = "x86_64"
            cpu = "x86_64"

        if is_windows:
            host_system = "windows"
        elif is_darwin:
            host_system = "darwin"
        else:
            host_system = "linux"

        native_file_content = f"""# ============================================================================
# Meson Native Build Configuration for FastLED (Auto-generated)
# ============================================================================
# This file is auto-generated by meson_runner.py to configure tool paths.
# It persists across build regenerations when ninja detects meson.build changes.
#
# Builds link with reld. Apple debug builds use Xcode clang + ld64 so the
# compiler instrumentation and fixed platform sanitizer runtime match.

[binaries]
c = {c_compiler}
cpp = {cpp_compiler}
ar = {ar_tool}
{apple_builtin_options}

[host_machine]
system = '{host_system}'
cpu_family = '{cpu_family}'
cpu = '{cpu}'
endian = 'little'

[properties]
# No additional properties needed - compiler flags are in meson.build
"""
        native_file_path.parent.mkdir(parents=True, exist_ok=True)
        native_file_changed = write_if_different(native_file_path, native_file_content)
        if native_file_changed:
            _ts_print(f"[MESON] Regenerated native file: {native_file_path}")
    except (OSError, IOError) as e:
        _ts_print(f"[MESON] Warning: Could not write native file: {e}", file=sys.stderr)


def build_setup_env(compiler: CompilerDetection, build_mode: str) -> dict[str, str]:
    """Build the environment dict for ``meson setup``.

    Uses raw compiler binaries when resolvable (avoids ~3.6s Python wrapper
    overhead) but falls back to the wrappers if clang_tool_chain isn't
    available.
    """
    env = os.environ.copy()
    if compiler.cache_binary:
        env.setdefault("ZCCACHE_STRICT_PATHS", "absolute")
        env.setdefault("ZCCACHE_PATH_REMAP", "auto")

    if sys.platform == "darwin" and build_mode == "debug":
        env["CC"] = _resolve_xcode_tool("clang")
        env["CXX"] = _resolve_xcode_tool("clang++")
        env["AR"] = _resolve_xcode_tool("ar")
        env["SDKROOT"] = _resolve_xcode_sdk_root()
        return env

    soldr_clang = resolve_soldr_clang()
    if soldr_clang is not None:
        env["CC"] = soldr_clang.cc
        env["CXX"] = soldr_clang.cxx
        env["AR"] = soldr_clang.ar
        return env

    fast_compiler = _resolve_fast_compiler_binary()
    if fast_compiler:
        try:
            from clang_tool_chain.platform.paths import find_tool_binary

            fast_c = str(find_tool_binary("clang"))
            fast_ar = str(find_tool_binary("llvm-ar"))
            env["CC"] = fast_c
            env["CXX"] = fast_compiler
            env["AR"] = fast_ar
        except KeyboardInterrupt as ki:
            handle_keyboard_interrupt(ki)
        except Exception:
            env["CC"] = compiler.clang_wrapper
            env["CXX"] = compiler.clangxx_wrapper
            env["AR"] = compiler.llvm_ar_wrapper
    else:
        env["CC"] = compiler.clang_wrapper
        env["CXX"] = compiler.clangxx_wrapper
        env["AR"] = compiler.llvm_ar_wrapper

    return env


def handle_skip_meson_setup(
    *,
    build_dir: Path,
    source_dir: Path,
    use_thin_archives: bool,
    markers: MarkerPaths,
    hashes: SourceHashes,
    debug: bool,
    check: bool,
    build_mode: str,
    native_linker_identity: str,
    enable_examples: bool,
    enable_full_examples: bool,
    enable_unit_tests: bool,
    compiler: CompilerDetection,
) -> None:
    """Handle the skip-setup branch: thin archive cleanup + missing markers + ar patches."""
    libfastled_a = build_dir / "libfastled.a"
    if libfastled_a.exists():
        try:
            with open(libfastled_a, "rb") as f:
                header = f.read(8)
                is_thin_archive = header == b"!<thin>\n"

            if is_thin_archive and not use_thin_archives:
                _ts_print("[MESON] ⚠️  Detected thin archive from previous build")
                _ts_print(
                    "[MESON] 🗑️  Deleting libfastled.a to force rebuild with regular archive"
                )
                libfastled_a.unlink()
            elif not is_thin_archive and use_thin_archives:
                _ts_print("[MESON] ℹ️  Detected regular archive from previous build")
                _ts_print(
                    "[MESON] 🗑️  Deleting libfastled.a to force rebuild with thin archive"
                )
                libfastled_a.unlink()
        except (OSError, IOError) as e:
            _ts_print(f"[MESON] Warning: Could not check/delete libfastled.a: {e}")

    _write_configuration_markers(
        build_mode_marker=markers.build_mode,
        build_mode=build_mode,
        native_linker_marker=markers.native_linker,
        native_linker_identity=native_linker_identity,
        thin_archive_marker=markers.thin_archive,
        use_thin_archives=use_thin_archives,
        debug_marker=markers.debug,
        debug=debug,
        check_marker=markers.check,
        check=check,
        source_files_marker=markers.source_files,
        current_source_hash=hashes.source_hash,
        current_source_files=hashes.source_files,
        src_files_marker=markers.src_files,
        current_src_hash=hashes.src_hash,
        test_files_marker=markers.test_files,
        current_test_hash=hashes.test_hash,
        compiler_version_marker=markers.compiler_version,
        current_compiler_version=compiler.compiler_version,
        zccache_version_marker=markers.zccache_version,
        current_zccache_version=compiler.zccache_version or None,
        enable_examples_marker=markers.enable_examples,
        enable_examples=enable_examples,
        enable_full_examples_marker=markers.enable_full_examples,
        enable_full_examples=enable_full_examples,
        enable_unit_tests_marker=markers.enable_unit_tests,
        enable_unit_tests=enable_unit_tests,
        only_missing=True,
        verb="Created",
    )

    inject_ar_optimization_patches(build_dir, source_dir)
    if compiler.cache_binary and not inject_zccache_wrapping(
        build_dir, compiler.cache_binary
    ):
        _ts_print(
            f"[MESON] Warning: Failed to inject zccache wrapping into build.ninja "
            f"(build_dir={build_dir}, zccache={compiler.cache_binary})",
            file=sys.stderr,
        )
    if normalize_meson_private_include_paths(build_dir):
        _ts_print("[MESON] Normalized private include paths for zccache strict mode")
    _enforce_strict_path_violations(build_dir)


# FastLED's Meson configuration inputs, relative to the source dir
# (the project root). Listed explicitly so the wrapper can be invoked
# with `--no-walk` and avoid the recursive `--source-dir` traversal
# whose dominant cost was walking `.venv/` (~100k Python files, ~5s
# cold-with-cache). Keep the Meson files in sync with
# `find . -name meson.build` (excluding scratch/worktree copies), and
# include non-Meson inputs that affect target generation. See zackees/zccache#659.
FASTLED_MESON_BUILD_FILES: tuple[str, ...] = (
    "meson.build",
    "meson.options",
    "tests/meson.build",
    "tests/profile/meson.build",
    "examples/meson.build",
    "ci/examples/example_groups.py",
    "ci/meson/compile_tests/meson.build",
    "ci/meson/native/meson.build",
    "ci/meson/shared/meson.build",
    "ci/meson/wasm/meson.build",
)


class ZccacheCapability(NamedTuple):
    """Result of probing the venv zccache binary.

    ``path`` — absolute path to the binary.
    ``supports_no_walk`` — True when the binary's ``meson configure``
    subcommand accepts ``--no-walk`` (zccache 1.11.14+,
    zackees/zccache#660). Older wrappers (1.11.12 / 1.11.13) still work,
    they just walk ``--source-dir`` and pay the directory-traversal cost
    on every invocation.
    """

    path: Path
    supports_no_walk: bool


def _get_zccache_meson_configure_path() -> Optional[ZccacheCapability]:
    """Resolve the venv zccache binary IF it supports `meson configure`.

    Returns a ``ZccacheCapability`` only when the binary is found and is
    recent enough to ship the configure-cache wrapper (zccache 1.11.12+,
    zackees/zccache#649). Returns ``None`` otherwise so the caller falls
    back to a plain ``meson setup`` invocation.

    Detection is intentionally cheap: we don't parse the version string —
    instead we read ``zccache meson configure --help`` and look for the
    wrapper's docstring (any wrapper-equipped binary) plus the ``--no-walk``
    flag name (1.11.14+). That sidesteps the upgrade window where the
    binary is installed but predates a flag we want to use.
    """
    script_dir = Path(__file__).resolve().parent
    project_root = script_dir.parent.parent
    is_windows = sys.platform.startswith("win") or os.name == "nt"
    venv_zccache = (
        project_root
        / ".venv"
        / "Scripts"
        / ("zccache.exe" if is_windows else "zccache")
    )
    if not venv_zccache.exists():
        return None
    try:
        # Cheap probe: ask zccache to describe its meson configure subcommand.
        # The wrapper-equipped binary prints "Cache-aware `meson setup`..." at
        # the top; a passthrough binary forwards to real meson which prints
        # "usage: meson [-h]..." instead.
        result = RunningProcess.run(
            [str(venv_zccache), "meson", "configure", "--help"],
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            timeout=10,
            check=False,
        )
    except KeyboardInterrupt as ki:
        handle_keyboard_interrupt(ki)
        raise ki
    except (CalledProcessError, TimeoutExpired, OSError, RuntimeError):
        return None
    if "Cache-aware" not in result.stdout:
        return None
    return ZccacheCapability(
        path=venv_zccache,
        supports_no_walk="--no-walk" in result.stdout,
    )


def _write_zccache_input_sidecar(
    *,
    build_dir: Path,
    build_mode: str,
    source_hashes: "SourceHashes",
    native_linker_identity: str,
) -> Optional[Path]:
    """Persist FastLED's source/test/example hashes to a sidecar file the
    zccache configure-cache wrapper can hash via ``--input-file``.

    The sidecar lives in ``build_dir.parent`` (typically ``.build/``) so
    it survives ``bash test --clean`` (which wipes the inner build dir
    but leaves ``.build/`` intact). The per-build-mode suffix prevents
    cross-mode cache pollution. Returns the sidecar path on success or
    ``None`` if the parent isn't writable (in which case the caller
    falls back to the non-input-file wrapper invocation).
    """
    sidecar_dir = build_dir.parent
    try:
        sidecar_dir.mkdir(parents=True, exist_ok=True)
    except OSError:
        return None
    sidecar = sidecar_dir / f".zccache-meson-inputs-{build_mode}.hash"
    payload = "\n".join(
        [
            f"src={source_hashes.src_hash}",
            f"test={source_hashes.test_hash}",
            f"source={source_hashes.source_hash}",
            f"native_linker={native_linker_identity}",
        ]
    )
    try:
        sidecar.write_text(payload, encoding="utf-8")
    except OSError:
        return None
    return sidecar


def build_meson_setup_cmd(
    *,
    native_file_path: Path,
    build_dir: Path,
    build_mode: str,
    native_linker: str,
    native_linker_identity: str,
    enable_examples: bool,
    enable_unit_tests: bool,
    reconfigure: bool,
    enable_full_examples: bool = True,
    source_hashes: Optional["SourceHashes"] = None,
    wipe: bool = False,
) -> list[str]:
    """Build the ``meson setup [--reconfigure] ...`` command list.

    When the venv ships a zccache (>= 1.11.13) that supports the
    ``meson configure`` wrapper (zackees/zccache#649) plus ``--input-file``
    (zackees/zccache#655, closes zackees/zccache#654), route the
    invocation through that wrapper AND extend the cache key with a
    sidecar file containing FastLED's source/test/example hashes. The
    sidecar lets the wrapper correctly invalidate the cached configure
    tree when those globs change — so the reconfigure path also benefits
    from cache restoration instead of having to bypass the wrapper.

    When the wrapper is 1.11.14+ (zackees/zccache#660), pass ``--no-walk``
    plus an explicit ``--input-file`` for each of FastLED's known
    meson.build paths (see ``FASTLED_MESON_BUILD_FILES``). This skips
    the wrapper's recursive ``--source-dir`` walk entirely — that walk
    was dominated by ``.venv/`` traversal (~100k Python files, ~5s on
    cold-with-cache) and is pure overhead given we already enumerate
    the input set.

    When ``source_hashes`` is unavailable (caller didn't supply, or
    sidecar write failed), the reconfigure path falls back to a direct
    ``meson setup --reconfigure`` invocation. The non-reconfigure path
    still uses the wrapper without the sidecar (the wrapper hashes
    meson.build either way, which is stable for non-source-trigger
    configures).
    """
    meson_exe = get_meson_executable()
    meson_args: list[str] = [
        "--native-file",
        str(native_file_path),
        f"-Dbuild_mode={build_mode}",
        f"-Dnative_linker={native_linker}",
        f"-Denable_examples={str(enable_examples).lower()}",
        f"-Denable_unit_tests={str(enable_unit_tests).lower()}",
        f"-Denable_full_examples={str(enable_full_examples).lower()}",
    ]

    if wipe:
        # Reconfigure retains Meson's cached compiler; a provider change must
        # rediscover it, without restoring an old configure-cache entry.
        return [meson_exe, "setup", "--wipe", str(build_dir), *meson_args]

    capability = _get_zccache_meson_configure_path()
    sidecar: Optional[Path] = None
    if capability is not None and source_hashes is not None:
        sidecar = _write_zccache_input_sidecar(
            build_dir=build_dir,
            build_mode=build_mode,
            source_hashes=source_hashes,
            native_linker_identity=native_linker_identity,
        )

    # Wrapper path: requires zccache+wrapper. The sidecar is OPTIONAL —
    # without it, the wrapper still works but only invalidates on
    # meson.build changes, so we keep the old reconfigure-bypass guard
    # to avoid stale-tree hits on source-trigger reconfigures.
    if capability is not None and (sidecar is not None or not reconfigure):
        wrapped: list[str] = [
            str(capability.path),
            "meson",
            "configure",
            "--source-dir",
            ".",
            "--build-dir",
            str(build_dir),
            "--meson-bin",
            meson_exe,
        ]
        if capability.supports_no_walk:
            # 1.11.14+: skip the recursive walk; we enumerate inputs.
            wrapped.append("--no-walk")
            for meson_file in FASTLED_MESON_BUILD_FILES:
                wrapped.extend(["--input-file", meson_file])
        if sidecar is not None:
            wrapped.extend(["--input-file", str(sidecar)])
        # `--` separates wrapper flags from the trailing meson args.
        wrapped.append("--")
        # `--reconfigure` must survive the wrapper. Without it the wrapper runs
        # a plain `meson setup` against an already-configured dir, meson prints
        # "Directory already configured" and regenerates nothing -- so a
        # source-triggered reconfigure (e.g. a newly added test file) is
        # detected, reported, and then silently dropped. Only `--clean` picked
        # the file up.
        if reconfigure:
            wrapped.append("--reconfigure")
        wrapped.extend(meson_args)
        return wrapped

    cmd: list[str] = [meson_exe, "setup"]
    if reconfigure:
        cmd.append("--reconfigure")
    cmd.extend([*meson_args[:2], str(build_dir), *meson_args[2:]])
    return cmd


_ZCCACHE_MESON_HIT_MARKER = "[zccache-meson] hit"
_PCH_ARTIFACT_SUFFIXES = (
    ".pch",
    ".pch.input_hash",
    ".pch.flags_hash",
    ".pch.inputs.json",
    ".pch.zccache-imports.json",
    ".d.cache",
)


def _migrate_native_linker_option(
    *,
    build_dir: Path,
    marker: Path,
    native_linker: str,
    source_dir: Path,
    env: dict[str, str],
) -> bool:
    """Register the new project option in build dirs created before it existed."""
    if marker.exists() or not (build_dir / "build.ninja").exists():
        return True
    _ts_print("[MESON] Registering native_linker option in existing build directory")
    bootstrap = RunningProcess(
        [get_meson_executable(), "setup", "--reconfigure", str(build_dir)],
        cwd=source_dir,
        timeout=600,
        auto_run=True,
        check=False,
        env=env,
        output_formatter=TimestampFormatter(),
    )
    if bootstrap.wait(echo=True) != 0:
        _ts_print("[MESON] Native linker option migration failed", file=sys.stderr)
        return False
    proc = RunningProcess(
        [
            get_meson_executable(),
            "configure",
            str(build_dir),
            f"-Dnative_linker={native_linker}",
        ],
        cwd=source_dir,
        timeout=600,
        auto_run=True,
        check=False,
        env=env,
        output_formatter=TimestampFormatter(),
    )
    if proc.wait(echo=True) != 0:
        _ts_print("[MESON] Native linker option migration failed", file=sys.stderr)
        return False
    return True


def _purge_restored_pch_artifacts(build_dir: Path) -> None:
    """Delete PCH binaries and their compile_pch.py sidecars from build_dir.

    zccache meson snapshots capture the whole build dir (zackees/zccache#710),
    so a restore can resurrect a stale clang PCH whose embedded file identities
    silently defeat ``#pragma once`` dedup — along with the ``.input_hash`` /
    ``.d.cache`` sidecars that make ``compile_pch.py`` skip rebuilding it
    forever. Purging after a snapshot hit forces a fresh PCH compile.
    """
    removed = 0
    for root, _dirs, files in os.walk(build_dir):
        for name in files:
            if name.endswith(_PCH_ARTIFACT_SUFFIXES):
                path = Path(root) / name
                try:
                    path.unlink()
                    removed += 1
                except OSError as e:
                    _ts_print(
                        f"[MESON] Warning: could not delete {path}: {e}",
                        file=sys.stderr,
                    )
    if removed:
        _ts_print(
            f"[MESON] Purged {removed} PCH artifact(s) restored by zccache "
            f"meson snapshot (zackees/zccache#710)"
        )


def run_meson_setup_command(
    *,
    cmd: list[str],
    source_dir: Path,
    build_dir: Path,
    env: dict[str, str],
    markers: MarkerPaths,
    hashes: SourceHashes,
    debug: bool,
    check: bool,
    build_mode: str,
    native_linker: str,
    native_linker_identity: str,
    native_linker_changed: bool,
    enable_examples: bool,
    enable_full_examples: bool,
    enable_unit_tests: bool,
    use_thin_archives: bool,
    compiler: CompilerDetection,
) -> bool:
    """Run ``meson setup``, with one self-healing retry, then persist markers."""
    print_banner("MESON CONFIGURATION", "⚙️")

    if not _migrate_native_linker_option(
        build_dir=build_dir,
        marker=markers.native_linker,
        native_linker=native_linker,
        source_dir=source_dir,
        env=env,
    ):
        return False

    def _run_meson_setup() -> tuple[int, str]:
        proc = RunningProcess(
            cmd,
            cwd=source_dir,
            timeout=600,
            auto_run=True,
            check=False,
            env=env,
            output_formatter=TimestampFormatter(),
        )
        returncode = cast(int, proc.wait(echo=True))
        return returncode, str(proc.stdout)

    def _clear_stale_caches() -> None:
        _ts_print("[MESON] 🔄 Clearing stale test metadata caches...")
        cache_files = [
            build_dir / "tests" / "test_metadata.cache",
            build_dir / "test_list_cache.txt",
            markers.source_files,
        ]
        for cache_file in cache_files:
            if cache_file.exists():
                try:
                    cache_file.unlink()
                    _ts_print(f"[MESON]   Deleted: {cache_file.name}")
                except (OSError, IOError) as e:
                    _ts_print(
                        f"[MESON]   Warning: Could not delete {cache_file.name}: {e}"
                    )

    try:
        returncode, stdout = _run_meson_setup()

        if returncode != 0 and "does not exist" in stdout:
            _ts_print(
                "[MESON] ⚠️  Setup failed due to missing file (stale cache detected)"
            )
            _clear_stale_caches()
            _ts_print("[MESON] 🔄 Retrying meson setup...")
            returncode, stdout = _run_meson_setup()

        if returncode != 0:
            _ts_print(
                f"[MESON] Setup failed with return code {returncode}", file=sys.stderr
            )
            return False

        _ts_print("[MESON] Setup successful")

        if _ZCCACHE_MESON_HIT_MARKER in stdout:
            _purge_restored_pch_artifacts(build_dir)

        # Keep the previous identity marker until stale outputs are gone. If
        # setup is interrupted here, the next invocation must retry the relink.
        if native_linker_changed:
            removed = invalidate_native_link_outputs(build_dir)
            _ts_print(
                f"[MESON] Native linker changed; invalidated {removed} link outputs"
            )

        _write_configuration_markers(
            build_mode_marker=markers.build_mode,
            build_mode=build_mode,
            native_linker_marker=markers.native_linker,
            native_linker_identity=native_linker_identity,
            thin_archive_marker=markers.thin_archive,
            use_thin_archives=use_thin_archives,
            debug_marker=markers.debug,
            debug=debug,
            check_marker=markers.check,
            check=check,
            source_files_marker=markers.source_files,
            current_source_hash=hashes.source_hash,
            current_source_files=hashes.source_files,
            src_files_marker=markers.src_files,
            current_src_hash=hashes.src_hash,
            test_files_marker=markers.test_files,
            current_test_hash=hashes.test_hash,
            compiler_version_marker=markers.compiler_version,
            current_compiler_version=compiler.compiler_version,
            zccache_version_marker=markers.zccache_version,
            current_zccache_version=compiler.zccache_version or None,
            enable_examples_marker=markers.enable_examples,
            enable_examples=enable_examples,
            enable_full_examples_marker=markers.enable_full_examples,
            enable_full_examples=enable_full_examples,
            enable_unit_tests_marker=markers.enable_unit_tests,
            enable_unit_tests=enable_unit_tests,
            only_missing=False,
            verb="Saved",
        )

        inject_ar_optimization_patches(build_dir, source_dir)
        if compiler.cache_binary and not inject_zccache_wrapping(
            build_dir, compiler.cache_binary
        ):
            _ts_print(
                f"[MESON] Warning: Failed to inject zccache wrapping into build.ninja "
                f"(build_dir={build_dir}, zccache={compiler.cache_binary})",
                file=sys.stderr,
            )
        if normalize_meson_private_include_paths(build_dir):
            _ts_print(
                "[MESON] Normalized private include paths for zccache strict mode"
            )
        _enforce_strict_path_violations(build_dir)
        return True

    except KeyboardInterrupt as ki:
        handle_keyboard_interrupt(ki)
        raise
    except Exception as e:
        _ts_print(f"[MESON] Setup failed with exception: {e}", file=sys.stderr)
        return False
