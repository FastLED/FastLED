#!/usr/bin/env python3
"""
Thin WASM build orchestrator using Meson + Ninja.

This script replaces ~3000 lines of custom Python build logic with a thin
orchestrator that delegates compilation to Meson/Ninja and only handles:
  - Meson setup with emscripten cross file
  - Ninja invocation for library build
  - Sketch compilation (single emcc call)
  - Sketch linking (single emcc call)
  - Template file copying and manifest generation

All dependency tracking, parallel compilation, PCH management, and
incremental builds are handled by Ninja automatically.

Per-sketch artifacts are cached in .build/wasm/<SketchName>/ to enable
fast switching between sketches without recompilation.

Usage:
    uv run python ci/wasm_build.py --example Blink -o examples/Blink/fastled_js/fastled.js
    uv run python ci/wasm_build.py --example Blink -o output.js --mode debug
    uv run python ci/wasm_build.py --example Blink -o output.js --force
"""

# pyright: reportMissingImports=false

import argparse
import hashlib
import json
import os
import shutil
import sys
import time
from pathlib import Path

from running_process import PIPE, CompletedProcess, RunningProcess

from ci.wasm_flags import get_link_flags, get_sketch_compile_flags
from ci.wasm_tools import run_emcc


PROJECT_ROOT = Path(__file__).parent.parent
CROSS_FILE = PROJECT_ROOT / "ci" / "meson" / "wasm_cross_file.ini"
WASM_PCH_HEADER = (
    PROJECT_ROOT / "src" / "platforms" / "wasm" / "compiler" / "wasm_pch.h"
)

# Build modes map to meson build directories
BUILD_DIR_PREFIX = PROJECT_ROOT / ".build"


def get_build_dir(mode: str, defines: list[str] | None = None) -> Path:
    """Get the meson build directory for the given mode."""
    if not defines:
        return BUILD_DIR_PREFIX / f"meson-wasm-{mode}"
    define_key = hashlib.sha256(json.dumps(defines).encode()).hexdigest()[:12]
    return BUILD_DIR_PREFIX / f"meson-wasm-{mode}-{define_key}"


def resolve_example_dir(example_name: str) -> Path:
    """Resolve an example name to its directory.

    Examples live either directly under examples/ (e.g. examples/Blink/) or
    nested one or more levels deep (e.g. examples/Fx/FxCylon/). Accepts a bare
    name ("FxCylon") or a relative path ("Fx/FxCylon").
    """
    examples_root = PROJECT_ROOT / "examples"
    name = Path(example_name).name

    direct = examples_root / example_name
    if (direct / f"{name}.ino").exists():
        return direct

    for ino in examples_root.rglob(f"{name}.ino"):
        if ino.parent.name == name:
            return ino.parent

    raise FileNotFoundError(f"Sketch not found: {examples_root / example_name}")


def get_sketch_cache_dir(
    example_name: str, mode: str = "quick", defines: list[str] | None = None
) -> Path:
    """Get a per-sketch cache isolated by build mode and compiler defines."""
    ino_file = resolve_example_dir(example_name) / f"{Path(example_name).name}.ino"
    cache_name = "wasm"
    if mode != "quick" or defines:
        signature = mode
        if defines:
            define_key = hashlib.sha256(json.dumps(defines).encode()).hexdigest()[:12]
            signature = f"{signature}-{define_key}"
        cache_name = f"wasm-{signature}"
    d = ino_file.parent / ".build" / cache_name
    d.mkdir(parents=True, exist_ok=True)
    return d


def get_meson_executable() -> str:
    """Get the meson executable path."""
    # Use the same meson that the native build uses
    return "meson"


def _normalize_meson_private_paths(build_dir: Path) -> None:
    from ci.meson.build_config import (
        find_strict_path_violations,
        normalize_meson_private_include_paths,
    )

    if normalize_meson_private_include_paths(build_dir):
        print("[WASM] Normalized private include paths for strict path mode")

    violations = find_strict_path_violations(build_dir)
    if violations:
        sample = violations[:10]
        extra = len(violations) - len(sample)
        lines = [
            "[WASM] ZCCACHE_STRICT_PATHS=absolute would reject"
            f" {len(violations)} compile flag(s) in"
            " compile_commands.json (issue #2378):",
        ]
        lines.extend(f"  {flag}" for flag in sample)
        if extra > 0:
            lines.append(f"  ... {extra} more")
        message = "\n".join(lines)
        print(message)
        raise RuntimeError(message)


# ============================================================================
# Library fingerprint — skip meson/ninja when source tree hasn't changed
# ============================================================================


_cached_fingerprint: str | None = None
_cached_fingerprint_time: float = 0.0
_cached_js_fingerprint: str | None = None
_cached_js_fingerprint_time: float = 0.0
_cached_emcc_version_key: str | None = None
_cached_emcc_version_value: str | None = None
_cached_emcc_version_time: float = 0.0
_LINK_ENV_VARS = (
    "EMCC_CFLAGS",
    "EMCC_DEBUG",
    "EMSDK",
    "EM_CONFIG",
    "EMSDK_NODE",
    "LLVM_ROOT",
    "BINARYEN_ROOT",
)


def _compute_src_fingerprint() -> str:
    """Fast fingerprint of source tree based on file mtimes.

    Uses os.scandir (3x faster than os.walk on Windows — DirEntry.stat()
    reuses data from FindFirstFile, avoiding extra syscalls).
    Caches the result within the same process invocation (cleared after 0.5s).
    """
    global _cached_fingerprint, _cached_fingerprint_time
    now = time.monotonic()
    if _cached_fingerprint is not None and (now - _cached_fingerprint_time) < 0.5:
        return _cached_fingerprint

    h = hashlib.md5(usedforsecurity=False)
    src_dir = str(PROJECT_ROOT / "src")
    _EXTS = (".cpp", ".h", ".hpp", ".c")

    # Recursive scandir — on Windows, DirEntry.stat() is free (no extra syscall)
    def _scan(path: str) -> None:
        try:
            entries = sorted(os.scandir(path), key=lambda e: e.name)
        except OSError:
            return
        subdirs: list[str] = []
        for entry in entries:
            if entry.is_dir(follow_symlinks=False):
                subdirs.append(entry.path)
            elif entry.is_file(follow_symlinks=False) and entry.name.endswith(_EXTS):
                try:
                    st = entry.stat()
                    h.update(f"{entry.path}:{st.st_mtime:.6f}".encode())
                except OSError:
                    h.update(f"{entry.path}:MISSING".encode())
        for d in subdirs:
            _scan(d)

    _scan(src_dir)

    # Also hash build config files that affect the library
    for config_file in [
        PROJECT_ROOT / "src" / "platforms" / "wasm" / "compiler" / "build_flags.toml",
        PROJECT_ROOT / "meson.build",
        PROJECT_ROOT / "ci" / "meson" / "wasm" / "meson.build",
        PROJECT_ROOT / "ci" / "meson" / "wasm_cross_file.ini",
    ]:
        try:
            h.update(f"{config_file}:{config_file.stat().st_mtime:.6f}".encode())
        except OSError:
            h.update(f"{config_file}:MISSING".encode())

    _cached_fingerprint = h.hexdigest()
    _cached_fingerprint_time = now
    return _cached_fingerprint


def _iter_js_affecting_files() -> list[Path]:
    """Return files that can change Emscripten-generated JS glue."""
    files: list[Path] = []
    src_dir = PROJECT_ROOT / "src"
    macro_markers = ("EM_JS(", "EM_ASYNC_JS(", "EM_ASM(", "EMSCRIPTEN_BINDINGS(")

    compiler_js = src_dir / "platforms" / "wasm" / "compiler" / "js_library.js"
    if compiler_js.exists():
        files.append(compiler_js)

    build_flags = src_dir / "platforms" / "wasm" / "compiler" / "build_flags.toml"
    if build_flags.exists():
        files.append(build_flags)

    for path in src_dir.rglob("*"):
        if not path.is_file():
            continue
        if path.suffix not in (".cpp", ".hpp", ".h", ".ipp"):
            continue
        if path.name.endswith(".js.cpp.hpp"):
            files.append(path)
            continue
        try:
            text = path.read_text(encoding="utf-8", errors="ignore")
        except OSError:
            continue
        if any(marker in text for marker in macro_markers):
            files.append(path)

    return sorted(set(files))


def _compute_js_glue_fingerprint() -> str:
    """Fingerprint only sources that can affect generated JS glue."""
    global _cached_js_fingerprint, _cached_js_fingerprint_time
    now = time.monotonic()
    if _cached_js_fingerprint is not None and (now - _cached_js_fingerprint_time) < 0.5:
        return _cached_js_fingerprint

    digest = hashlib.md5(usedforsecurity=False)
    for path in _iter_js_affecting_files():
        try:
            st = path.stat()
            digest.update(f"{path}:{st.st_mtime:.6f}:{st.st_size}".encode())
        except OSError:
            digest.update(f"{path}:MISSING".encode())

    _cached_js_fingerprint = digest.hexdigest()
    _cached_js_fingerprint_time = now
    return _cached_js_fingerprint


def _clear_link_cache(build_dir: Path) -> None:
    for name in (
        "wasm_ld_args.json",
        "wasm_ld_args.key",
        "js_glue_fingerprint",
        "link_environment_fingerprint",
    ):
        (build_dir / name).unlink(missing_ok=True)


def _js_glue_fingerprint_matches(build_dir: Path) -> bool:
    fingerprint_file = build_dir / "js_glue_fingerprint"
    if not fingerprint_file.exists():
        return False
    try:
        stored = fingerprint_file.read_text(encoding="utf-8").strip()
    except OSError:
        return False
    return stored == _compute_js_glue_fingerprint()


def _get_emcc_version_signature() -> str:
    """Return a short cached signature of the active emcc version."""
    from ci.wasm_tools import get_emcc

    global \
        _cached_emcc_version_key, \
        _cached_emcc_version_value, \
        _cached_emcc_version_time
    emcc = get_emcc()
    now = time.monotonic()
    if (
        _cached_emcc_version_key == emcc
        and _cached_emcc_version_value is not None
        and (now - _cached_emcc_version_time) < 0.5
    ):
        return _cached_emcc_version_value

    try:
        result = RunningProcess.run(
            [emcc, "--version"],
            stdout=PIPE,
            stderr=PIPE,
            text=True,
            encoding="utf-8",
            errors="replace",
        )
        version_text = ((result.stdout or "") + (result.stderr or "")).strip()
    except (OSError, RuntimeError):
        version_text = "ERROR"

    _cached_emcc_version_key = emcc
    _cached_emcc_version_value = version_text
    _cached_emcc_version_time = now
    return version_text


def _compute_link_environment_fingerprint(mode: str) -> str:
    """Fingerprint link conditions that affect emcc/JS output."""
    digest = hashlib.md5(usedforsecurity=False)
    digest.update(f"mode:{mode}".encode())
    digest.update(json.dumps(get_link_flags(mode)).encode())
    digest.update(f"emcc_version:{_get_emcc_version_signature()}".encode())

    for key in _LINK_ENV_VARS:
        digest.update(f"{key}={os.environ.get(key, '')}".encode())

    return digest.hexdigest()


def _link_environment_fingerprint_matches(build_dir: Path, mode: str) -> bool:
    fingerprint_file = build_dir / "link_environment_fingerprint"
    if not fingerprint_file.exists():
        return False
    try:
        stored = fingerprint_file.read_text(encoding="utf-8").strip()
    except OSError:
        return False
    return stored == _compute_link_environment_fingerprint(mode)


# In-process memo for _compute_src_file_list_hash. Cache is keyed on the
# src/ directory's mtime + top-level entry count — captures most file-list
# changes (additions/removals at the top level rebump the mtime). For
# deeper-tree changes that don't bump src/'s own mtime, the cache may be
# stale but the next interpreter invocation rebuilds it. Cross-process
# callers (one Python process per build) pay the walk once and skip
# subsequent calls within the same process. Reset for tests via
# _src_file_list_hash_reset_for_tests().
_src_file_list_hash_cache: dict[str, tuple[float, int, str]] = {}


def _src_file_list_hash_reset_for_tests() -> None:
    _src_file_list_hash_cache.clear()


def _compute_src_file_list_hash() -> str:
    """Hash of sorted source file paths only (not content/mtimes).

    Detects file additions, removals, and renames — changes that require
    meson reconfiguration to update the build graph.  Content-only changes
    are handled by Ninja's dependency tracking and don't need this.

    Memoized per-process by (src_dir mtime, top-level count). The full
    recursive walk costs ~40 ms on a typical FastLED tree; the cache check
    is sub-millisecond.
    """
    src_dir = str(PROJECT_ROOT / "src")
    src_path = PROJECT_ROOT / "src"
    try:
        st = src_path.stat()
        top_count = sum(1 for _ in src_path.iterdir())
    except OSError:
        st = None  # type: ignore[assignment]
        top_count = -1

    cached = _src_file_list_hash_cache.get(src_dir)
    if (
        cached is not None
        and st is not None
        and cached[0] == st.st_mtime
        and cached[1] == top_count
    ):
        return cached[2]

    h = hashlib.md5(usedforsecurity=False)
    _EXTS = (".cpp", ".h", ".hpp", ".c")

    def _scan(path: str) -> list[str]:
        paths: list[str] = []
        try:
            entries = os.scandir(path)
        except OSError:
            return paths
        subdirs: list[str] = []
        for entry in entries:
            if entry.is_dir(follow_symlinks=False):
                subdirs.append(entry.path)
            elif entry.is_file(follow_symlinks=False) and entry.name.endswith(_EXTS):
                paths.append(entry.path)
        for d in sorted(subdirs):
            paths.extend(_scan(d))
        return paths

    for p in sorted(_scan(src_dir)):
        h.update(p.encode())
    digest = h.hexdigest()

    if st is not None:
        _src_file_list_hash_cache[src_dir] = (st.st_mtime, top_count, digest)
    return digest


def _library_is_fresh(build_dir: Path) -> bool:
    """Check if libfastled.a is up-to-date based on source fingerprint."""
    library_archive = build_dir / "ci" / "meson" / "wasm" / "libfastled.a"
    fingerprint_file = build_dir / "library_src_fingerprint"

    if not library_archive.exists() or not fingerprint_file.exists():
        return False

    try:
        stored = fingerprint_file.read_text(encoding="utf-8").strip()
        current = _compute_src_fingerprint()
        return stored == current
    except OSError:
        return False


def _save_library_fingerprint(build_dir: Path) -> None:
    """Save source fingerprint after successful library build."""
    fingerprint_file = build_dir / "library_src_fingerprint"
    try:
        fingerprint_file.write_text(_compute_src_fingerprint(), encoding="utf-8")
    except OSError:
        pass


def _finish_library_build(build_dir: Path) -> None:
    """Record a successful build, whose files ninja may have regenerated."""
    _normalize_meson_private_paths(build_dir)
    _save_library_fingerprint(build_dir)


# Error patterns that indicate stale build state (kept in sync with compile.py)
_STALE_BUILD_PATTERNS = [
    "missing and no known rule to make it",
    "no such file or directory",
    "file not found",
    "does not exist",
    "has been modified since the precompiled header",
    "function signature mismatch",
    "undefined symbol",
]


def _is_stale_build_error(output: str) -> bool:
    """Check if build output indicates a stale build state error."""
    output_lower = output.lower()
    return any(pattern in output_lower for pattern in _STALE_BUILD_PATTERNS)


def _recover_stale_wasm_build(build_dir: Path, mode: str) -> bool:
    """Recover from stale WASM build state by cleaning deps and reconfiguring.

    Returns True if recovery succeeded and caller should retry the build.
    """
    try:
        # Step 1: Clean stale ninja outputs
        ninja_exe = shutil.which("ninja") or str(
            Path(sys.prefix) / "Scripts" / "ninja.EXE"
        )
        try:
            RunningProcess.run(
                [ninja_exe, "-C", str(build_dir), "-t", "cleandead"],
                stdout=PIPE,
                stderr=PIPE,
                text=True,
                timeout=60,
                encoding="utf-8",
                errors="replace",
            )
            print("[WASM] Cleaned stale Ninja outputs")
        except Exception as e:
            print(f"[WASM] Warning: ninja cleandead failed: {e}")

        # Step 2: Delete .ninja_deps to force full dependency re-scan
        ninja_deps = build_dir / ".ninja_deps"
        if ninja_deps.exists():
            try:
                ninja_deps.unlink()
                print("[WASM] Deleted stale .ninja_deps")
            except OSError as e:
                print(f"[WASM] Warning: Could not delete .ninja_deps: {e}")

        # Step 3: Clear metadata caches
        for name in [
            "src_metadata.cache",
            ".source_files_hash",
            ".src_file_list_hash",
            "library_src_fingerprint",
        ]:
            cache_file = build_dir / name
            if cache_file.exists():
                try:
                    cache_file.unlink()
                    print(f"[WASM] Deleted cache: {name}")
                except OSError:
                    pass

        # Step 4: Force Meson reconfiguration
        print("[WASM] Forcing Meson reconfiguration...")
        generated_cross = _render_wasm_cross_file(build_dir)
        cmd = [
            get_meson_executable(),
            "setup",
            "--reconfigure",
            "--cross-file",
            str(generated_cross),
            str(build_dir),
            f"-Dbuild_mode={mode}",
        ]
        result = RunningProcess.run(cmd, cwd=PROJECT_ROOT)
        if result.returncode == 0:
            _normalize_meson_private_paths(build_dir)
            print("[WASM] Self-healing reconfiguration complete")
            return True
        else:
            print("[WASM] Self-healing reconfiguration failed")
            return False

    except Exception as e:
        print(f"[WASM] Self-healing failed: {e}")
        return False


# ============================================================================
# Cross-file generation
# ============================================================================


# Static sections (everything other than [binaries]) are kept in the
# checked-in template; only the [binaries] section is generated based on
# whether the native ctc-emcc launcher could be resolved.
_GENERATED_CROSS_FILE_NAME = "wasm_cross_file.generated.ini"


def _escape_meson_string(value: str) -> str:
    """Escape a string for safe insertion into a Meson .ini value.

    Meson INI uses single-quoted strings; backslashes need doubling and
    single quotes need escaping. Windows absolute paths are the common case.
    """
    return value.replace("\\", "\\\\").replace("'", "\\'")


_emscripten_patch_applied = False


def _ensure_emscripten_wasm_ld_patch() -> None:
    """Apply the EMCC_WASM_LD patch to the emscripten install.

    Idempotent — does nothing if the patch is already in place. Required
    so that ``shared.py`` honors the ``EMCC_WASM_LD`` env var we set below,
    routing emcc's internal wasm-ld invocation through our ctc-wasm-ld
    native launcher. Added in clang-tool-chain 1.5.1 (closes #22).
    """
    global _emscripten_patch_applied
    if _emscripten_patch_applied:
        return
    try:
        import platform as _platform_mod

        from clang_tool_chain.installers.emscripten import ensure_emscripten_available

        system = _platform_mod.system().lower()
        platform_name = (
            "win"
            if system == "windows"
            else ("darwin" if system == "darwin" else "linux")
        )
        machine = _platform_mod.machine().lower()
        arch = "x86_64" if machine in ("x86_64", "amd64") else "arm64"
        ensure_emscripten_available(platform_name, arch)
        _emscripten_patch_applied = True
    except KeyboardInterrupt:
        raise
    except Exception as e:
        # Patch is best-effort. Without it, EMCC_WASM_LD is ignored and emcc
        # falls back to the bundled wasm-ld — the build still works, just
        # without the ctc-wasm-ld speedup on link.
        print(f"[WASM] EMCC_WASM_LD patch attempt failed (non-fatal): {e}")


def _render_wasm_cross_file(build_dir: Path) -> Path:
    """Generate the WASM Meson cross-file with resolved compiler paths.

    clang-tool-chain >=1.5.5 is pinned and guarantees all seven native
    launchers; if resolution fails the function raises (no Python-wrapper
    fallback).

    Side effects: sets ``EMCC_WASM_LD`` in os.environ pointing at the
    resolved ctc-wasm-ld so emcc's internal linker invocation goes through
    it WHEN emcc.py is imported (cold-link path). The actual patch
    verification moved to ``run_emcc()`` in 1.5.5 — that's the only place
    emcc.py is read in-process, and gating the patch check there avoids
    paying ~1 ms on every warm build invocation just to confirm a
    1.5.5-marker-file flag.
    """
    from ci.meson.build_config import resolve_wasm_native_entries

    entries = resolve_wasm_native_entries(PROJECT_ROOT)
    os.environ["EMCC_WASM_LD"] = entries.wasm_ld

    print(f"[WASM] Using native ctc-emcc launcher: {entries.c}")
    for label, path in (
        ("emar", entries.ar),
        ("emstrip", entries.strip),
        ("emranlib", entries.ranlib),
        ("emnm", entries.nm),
        ("wasm-ld", entries.wasm_ld),
    ):
        print(f"[WASM] Using native ctc-{label} launcher: {path}")

    c_val = _escape_meson_string(entries.c)
    cpp_val = _escape_meson_string(entries.cpp)
    ar_val = _escape_meson_string(entries.ar)
    strip_val = _escape_meson_string(entries.strip)
    ranlib_val = _escape_meson_string(entries.ranlib)
    nm_val = _escape_meson_string(entries.nm)

    content = (
        "# ============================================================================\n"
        "# Meson Cross-Compilation File for Emscripten (WASM) [AUTO-GENERATED]\n"
        "# ============================================================================\n"
        "# Auto-generated by ci/wasm_build.py:_render_wasm_cross_file().\n"
        "# DO NOT EDIT — edit ci/meson/wasm_cross_file.ini (static template)\n"
        "# and the generator instead.\n"
        "#\n"
        "# The [binaries] section is dynamically resolved so we can point\n"
        "# meson at compiled ctc-* native launchers (near-zero startup) when\n"
        "# available, with automatic fallback to the clang-tool-chain Python\n"
        "# wrappers otherwise.\n"
        "# ============================================================================\n"
        "\n"
        "[binaries]\n"
        f"c = '{c_val}'\n"
        f"cpp = '{cpp_val}'\n"
        f"ar = '{ar_val}'\n"
        f"strip = '{strip_val}'\n"
        f"ranlib = '{ranlib_val}'\n"
        f"nm = '{nm_val}'\n"
        "# wasm-ld is invoked by emcc internally; integration is via the\n"
        "# EMCC_WASM_LD env var set in ensure_meson_configured() and honored\n"
        "# by the shared.py patch applied by ensure_emscripten_available().\n"
        "\n"
        "[host_machine]\n"
        "system = 'emscripten'\n"
        "cpu_family = 'wasm32'\n"
        "cpu = 'wasm32'\n"
        "endian = 'little'\n"
        "\n"
        "[properties]\n"
        "# Skip meson's compiler sanity check — emcc sometimes fails the default\n"
        "# test program due to missing emscripten runtime stubs at configure time.\n"
        "# The actual compilation validates the toolchain during build.\n"
        "skip_sanity_check = true\n"
        "\n"
        "# Emscripten executables need a JS runtime to run\n"
        "needs_exe_wrapper = true\n"
    )

    build_dir.mkdir(parents=True, exist_ok=True)
    generated = build_dir / _GENERATED_CROSS_FILE_NAME

    # Only write if changed — meson will not see a meaningful change and
    # avoid spurious reconfigures.
    try:
        existing = generated.read_text(encoding="utf-8")
    except OSError:
        existing = None
    if existing != content:
        generated.write_text(content, encoding="utf-8")
    return generated


# ============================================================================
# Build steps
# ============================================================================


def ensure_meson_configured(build_dir: Path, mode: str, force: bool = False) -> bool:
    """
    Ensure meson is configured for WASM cross-compilation.

    Returns True if configuration succeeded.
    """
    file_list_marker = build_dir / ".src_file_list_hash"

    if build_dir.exists() and (build_dir / "build.ninja").exists() and not force:
        # Check if source file list changed since last configure
        current_hash = _compute_src_file_list_hash()
        stored_hash = ""
        if file_list_marker.exists():
            try:
                stored_hash = file_list_marker.read_text(encoding="utf-8").strip()
            except OSError:
                pass
        if stored_hash == current_hash:
            # Re-render the generated cross-file so a freshly built or
            # repaired native launcher is picked up on the NEXT meson
            # invocation. We don't trigger a reconfigure here — the render
            # is cheap (writes a small ini), and the next `meson setup`
            # will see the updated paths automatically.
            _render_wasm_cross_file(build_dir)
            _normalize_meson_private_paths(build_dir)
            return True  # No file list changes, skip reconfigure

        # Source file list changed — need reconfigure
        print("[WASM] Source file list changed, forcing reconfiguration...")
        for cache_name in ["src_metadata.cache", "library_src_fingerprint"]:
            cache_file = build_dir / cache_name
            if cache_file.exists():
                try:
                    cache_file.unlink()
                except OSError:
                    pass
        generated_cross = _render_wasm_cross_file(build_dir)
        cmd = [
            get_meson_executable(),
            "setup",
            "--reconfigure",
            "--cross-file",
            str(generated_cross),
            str(build_dir),
            f"-Dbuild_mode={mode}",
        ]
        print(f"[WASM] Reconfiguring meson (mode: {mode})...")
        result = RunningProcess.run(cmd, cwd=PROJECT_ROOT)
        if result.returncode != 0:
            print(f"[WASM] Meson reconfiguration failed (rc {result.returncode})")
            return False
        _normalize_meson_private_paths(build_dir)
        try:
            file_list_marker.write_text(current_hash, encoding="utf-8")
        except OSError:
            pass
        print("[WASM] Meson reconfiguration successful")
        return True

    build_dir.mkdir(parents=True, exist_ok=True)
    generated_cross = _render_wasm_cross_file(build_dir)

    cmd = [
        get_meson_executable(),
        "setup",
        "--cross-file",
        str(generated_cross),
        str(build_dir),
        f"-Dbuild_mode={mode}",
    ]

    if build_dir.exists() and (build_dir / "build.ninja").exists():
        # Reconfigure existing build
        cmd.insert(2, "--reconfigure")

    print(f"[WASM] Configuring meson (mode: {mode})...")
    result = RunningProcess.run(cmd, cwd=PROJECT_ROOT)
    if result.returncode != 0:
        print(f"[WASM] Meson setup failed with return code {result.returncode}")
        return False
    _normalize_meson_private_paths(build_dir)

    # Write file list hash marker for future staleness detection
    try:
        file_list_marker.write_text(_compute_src_file_list_hash(), encoding="utf-8")
    except OSError:
        pass
    print("[WASM] Meson setup successful")
    return True


def build_library(
    build_dir: Path, mode: str, verbose: bool = False
) -> tuple[bool, bool]:
    """
    Build libfastled.a using ninja.

    Skips the build entirely if the source fingerprint hasn't changed.
    Returns (success, was_rebuilt) — was_rebuilt is True if sources changed.
    """
    # Fast path: skip meson/ninja if source tree hasn't changed
    if _library_is_fresh(build_dir):
        if verbose:
            print("[WASM] Library up-to-date (fingerprint match), skipping meson")
        else:
            print("[WASM] Library up-to-date")
        return True, False

    # Delete stale thin archive before rebuild. When sources change, the
    # existing thin archive may reference .o files from renamed/deleted
    # sources. The 'r' flag in emar reads existing members first and fails
    # on missing paths. Deleting forces a fresh archive.
    library_archive = build_dir / "ci" / "meson" / "wasm" / "libfastled.a"
    if library_archive.exists():
        try:
            library_archive.unlink()
            print("[WASM] Deleted stale archive (source fingerprint changed)")
        except OSError as e:
            print(f"[WASM] Warning: Could not delete stale archive: {e}")

    cmd = [get_meson_executable(), "compile", "-C", str(build_dir), "fastled"]
    if verbose:
        cmd.append("-v")

    print("[WASM] Building libfastled.a...")
    result = RunningProcess.run(
        cmd,
        cwd=PROJECT_ROOT,
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        encoding="utf-8",
        errors="replace",
    )
    if result.returncode != 0:
        # Print captured output so the user sees what happened
        if result.stdout:
            print(result.stdout, end="")
        if result.stderr:
            print(result.stderr, end="", file=sys.stderr)

        # Self-healing: detect stale build state (missing/renamed/deleted files)
        # and auto-reconfigure meson before retrying.
        combined_output = (result.stdout or "") + (result.stderr or "")
        if _is_stale_build_error(combined_output):
            print("[WASM] Stale build state detected, auto-recovering...")
            if _recover_stale_wasm_build(build_dir, mode):
                print("[WASM] Retrying build after recovery...")
                retry = RunningProcess.run(cmd, cwd=PROJECT_ROOT)
                if retry.returncode == 0:
                    _finish_library_build(build_dir)
                    print(
                        "[WASM] Library build successful (after stale build recovery)"
                    )
                    return True, True

        # Self-healing: if a thin archive exists after failure, it may have
        # stale member references. Delete and retry once.
        if library_archive.exists():
            try:
                with open(library_archive, "rb") as f:
                    is_thin = f.read(8) == b"!<thin>\n"
            except OSError:
                is_thin = False
            if is_thin:
                print("[WASM] Build failed with thin archive present, retrying...")
                try:
                    library_archive.unlink()
                except OSError:
                    pass
                retry = RunningProcess.run(cmd, cwd=PROJECT_ROOT)
                if retry.returncode == 0:
                    _finish_library_build(build_dir)
                    print("[WASM] Library build successful (after archive cleanup)")
                    return True, True
        print(f"[WASM] Library build failed with return code {result.returncode}")
        return False, False

    _finish_library_build(build_dir)
    print("[WASM] Library build successful")
    return True, True


def create_wrapper(example_name: str, sketch_cache_dir: Path) -> Path:
    """
    Create a wrapper .cpp that includes the sketch .ino file and any
    additional .cpp files in the example directory.

    Returns path to the wrapper file.
    """
    example_dir = resolve_example_dir(example_name)
    # Derive filenames from the resolved directory, not the caller's string: a
    # relative form like "Fx/FxCylon" would otherwise produce a nested wrapper
    # path (sketch_cache_dir/Fx/FxCylon_wrapper.cpp) instead of a flat one.
    sketch_name = example_dir.name
    ino_file = example_dir / f"{sketch_name}.ino"

    if not ino_file.exists():
        raise FileNotFoundError(f"Example not found: {ino_file}")

    # Discover additional .cpp files in the example directory tree (sorted for determinism)
    excluded_dirs = {".build", ".fbuild", ".vscode", "build", "fastled_js"}
    extra_cpps = sorted(
        f
        for f in example_dir.rglob("*.cpp")
        if not f.name.endswith(".ino.cpp")
        and all(part not in excluded_dirs for part in f.parts)
    )

    wrapper_path = sketch_cache_dir / f"{sketch_name}_wrapper.cpp"
    lines = [
        f"// Auto-generated wrapper for {sketch_name}.ino",
        "// C++20 header unit import — ~2x faster than PCH for sketch compilation.",
        '// The .ino\'s #include "FastLED.h" is a harmless no-op after this import.',
        'import "wasm_pch.h";',
        f'#include "{ino_file.as_posix()}"',
    ]
    for cpp in extra_cpps:
        lines.append(f'#include "{cpp.as_posix()}"')
    wrapper_content = "\n".join(lines) + "\n"

    # Only write if content changed (preserve timestamp for incremental builds)
    if wrapper_path.exists():
        existing = wrapper_path.read_text()
        if existing == wrapper_content:
            return wrapper_path

    wrapper_path.write_text(wrapper_content)
    return wrapper_path


def build_sketch_pch(
    build_dir: Path,
    mode: str,
    lib_was_rebuilt: bool = False,
    verbose: bool = False,
) -> Path | None:
    """
    Build a C++20 header unit (.pcm) from wasm_pch.h for sketch compilation.

    Uses -fmodules-codegen to pre-compile inline function bodies into a companion
    object file. This reduces sketch backend work by ~63% (509 → 187 codegen
    functions for Blink) while keeping header unit import fast (~6ms vs 34ms PCH).

    The companion object is added to libfastled.a so the linker picks up symbols
    naturally — no changes needed to link commands.

    Args:
        lib_was_rebuilt: If True, library sources changed — invalidate header unit
            since included headers may have changed.

    Returns path to the header unit BMI (.pcm), or None if build fails.
    """
    sketch_pcm_path = build_dir / "wasm_pch.h.pcm"
    sketch_pch_hash_path = build_dir / "sketch_pch.hash"
    pch_codegen_o = build_dir / "pch_codegen.o"

    sketch_flags = get_sketch_compile_flags(mode)
    # Combine flags + source fingerprint to detect both flag and header changes
    src_fp = _compute_src_fingerprint()
    combined = "\n".join(sketch_flags) + "\n" + src_fp
    current_hash = hashlib.sha256(combined.encode()).hexdigest()

    # Check if header unit BMI is up-to-date
    if (
        not lib_was_rebuilt
        and sketch_pcm_path.exists()
        and pch_codegen_o.exists()
        and sketch_pch_hash_path.exists()
    ):
        stored_hash = sketch_pch_hash_path.read_text(encoding="utf-8").strip()
        if stored_hash == current_hash:
            if verbose:
                print("[WASM] Sketch header unit is up-to-date")
            return sketch_pcm_path

    includes = [
        f"-I{PROJECT_ROOT / 'src'}",
        f"-I{PROJECT_ROOT / 'src' / 'platforms' / 'wasm' / 'compiler'}",
    ]

    # Meson-injected defaults that must match the compilation environment
    meson_defaults = [
        "-D_LIBCPP_HARDENING_MODE=_LIBCPP_HARDENING_MODE_FAST",
        "-D_FILE_OFFSET_BITS=64",
    ]

    emcc_args = (
        ["-fmodule-header=user", str(WASM_PCH_HEADER), "-o", str(sketch_pcm_path)]
        + meson_defaults
        + sketch_flags
        + includes
        + ["-Xclang", "-fmodules-codegen"]  # Pre-compile inline function bodies
    )

    if verbose:
        print(f"[WASM] Header unit args: {emcc_args}")

    print("[WASM] Building sketch header unit (.pcm)...")
    rc = run_emcc(emcc_args, cwd=str(PROJECT_ROOT))
    if rc != 0:
        print("[WASM] Header unit build failed")
        return None

    # Compile the .pcm to extract pre-compiled inline function bodies.
    # This produces a companion .o that the linker uses instead of
    # re-compiling inline functions in every sketch TU.
    print("[WASM] Compiling header unit codegen companion...")
    rc = run_emcc(
        ["-c", str(sketch_pcm_path), "-o", str(pch_codegen_o), "-O0", "-g0"],
        cwd=str(PROJECT_ROOT),
    )
    if rc != 0:
        print("[WASM] Codegen companion build failed, continuing without it")
        pch_codegen_o.unlink(missing_ok=True)
    else:
        # Add codegen companion into libfastled.a so linker picks up symbols.
        library_archive = build_dir / "ci" / "meson" / "wasm" / "libfastled.a"
        if library_archive.exists():
            from ci.wasm_tools import get_emar

            emar = get_emar()
            RunningProcess.run(
                [emar, "r", str(library_archive), str(pch_codegen_o)],
                cwd=str(PROJECT_ROOT),
                check=False,
            )

    sketch_pch_hash_path.write_text(current_hash, encoding="utf-8")
    print("[WASM] Sketch header unit built successfully")
    return sketch_pcm_path


def _parse_clang_from_verbose(stderr_text: str) -> list[str] | None:
    """Parse the clang command from emcc verbose stderr output.

    emcc with EMCC_VERBOSE=1 prints the child compiler commands to stderr.
    We look for the clang invocation that has -c (compile mode).
    """
    import shlex
    import sys

    # On Windows, use posix=False so backslash paths aren't treated as escape chars.
    # posix=False preserves literal quotes in tokens — strip them afterwards.
    posix = sys.platform != "win32"

    for line in stderr_text.splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        parts = stripped.split()
        if parts and "clang" in parts[0].lower() and "-c" in parts:
            try:
                tokens = shlex.split(stripped, posix=posix)
                if not posix:
                    # posix=False keeps outer quotes on tokens — strip them
                    tokens = [t.strip("'\"") for t in tokens]
                return tokens
            except ValueError:
                continue
    return None


def _compile_cache_key(emcc_args: list[str]) -> str:
    """Hash the emcc args to detect when flags change and cache needs refresh."""
    return hashlib.sha256(json.dumps(emcc_args).encode()).hexdigest()[:16]


def _fast_compile(
    wrapper_path: Path,
    object_path: Path,
    build_dir: Path,
    emcc_args: list[str],
    verbose: bool = False,
) -> bool:
    """Fast compile using cached clang args, bypassing emcc Python overhead.

    On first compile, emcc is run with EMCC_VERBOSE=1 to capture the clang
    command it invokes internally. The command is saved as a template with
    {input_cpp} and {output_o} placeholders. Subsequent compiles call clang
    directly (~0.45s vs ~0.9s with emcc).

    Returns True on success, False to fall back to full emcc compile.
    """
    cache_file = build_dir / "clang_compile_args.json"
    cache_key_file = build_dir / "clang_compile_args.key"
    if not cache_file.exists():
        return False

    # Invalidate cache if emcc args changed (new defines, flags, etc.)
    current_key = _compile_cache_key(emcc_args)
    if cache_key_file.exists():
        stored_key = cache_key_file.read_text(encoding="utf-8").strip()
        if stored_key != current_key:
            cache_file.unlink(missing_ok=True)
            cache_key_file.unlink(missing_ok=True)
            return False

    try:
        template_args: list[str] = json.loads(cache_file.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, OSError):
        return False

    cmd: list[str] = []
    for arg in template_args:
        arg = arg.replace("{input_cpp}", str(wrapper_path))
        arg = arg.replace("{output_o}", str(object_path))
        cmd.append(arg)

    if verbose:
        print(f"[WASM] Fast compile cmd: {cmd[:3]}...({len(cmd)} args)")

    try:
        result = RunningProcess.run(cmd, cwd=str(PROJECT_ROOT))
    except (OSError, RuntimeError):
        # Executable not found (e.g. stale cache with bad path) — fall back
        cache_file.unlink(missing_ok=True)
        cache_key_file.unlink(missing_ok=True)
        return False
    if result.returncode != 0:
        # Cache might be stale — delete it so next run recaptures
        cache_file.unlink(missing_ok=True)
        cache_key_file.unlink(missing_ok=True)
        return False
    return True


def _intercept_emcc_compile(
    emcc_args: list[str],
    wrapper_path: Path,
    object_path: Path,
    build_dir: Path,
) -> int:
    """Run emcc compile with verbose output to capture clang command.

    Runs emcc normally but with EMCC_VERBOSE=1 and EM_FORCE_RESPONSE_FILES=0
    so the full clang child command is printed to stderr. We parse it
    and save a template for future fast compiles via _fast_compile().

    Returns the emcc exit code.
    """
    from ci.wasm_tools import get_emcc

    emcc = get_emcc()

    env = os.environ.copy()
    env["EMCC_VERBOSE"] = "1"
    env["EM_FORCE_RESPONSE_FILES"] = "0"

    result = RunningProcess.run(
        [emcc] + emcc_args,
        cwd=str(PROJECT_ROOT),
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        env=env,
        encoding="utf-8",
        errors="replace",
    )
    if result.stdout:
        print(result.stdout)

    if result.returncode != 0:
        if result.stderr:
            print(result.stderr, file=sys.stderr, end="")
        return result.returncode

    # Parse and cache the clang command for future fast compiles
    clang_cmd = _parse_clang_from_verbose(result.stderr)
    if clang_cmd is None:
        return 0  # compile succeeded, just can't cache

    wrapper_str = str(wrapper_path)
    object_str = str(object_path)
    template: list[str] = []
    for arg in clang_cmd:
        arg = arg.replace(wrapper_str, "{input_cpp}")
        arg = arg.replace(object_str, "{output_o}")
        template.append(arg)

    cache_file = build_dir / "clang_compile_args.json"
    cache_file.write_text(json.dumps(template), encoding="utf-8")

    # Save the key so _fast_compile can detect flag changes
    cache_key_file = build_dir / "clang_compile_args.key"
    cache_key_file.write_text(_compile_cache_key(emcc_args), encoding="utf-8")

    return 0


def compile_sketch(
    wrapper_path: Path,
    build_dir: Path,
    sketch_cache_dir: Path,
    mode: str,
    verbose: bool = False,
) -> Path | None:
    """
    Compile the sketch wrapper to an object file.

    Two-tier compilation strategy:
    1. Fast path: run clang directly (~0.45s), bypassing emcc Python overhead
    2. Full path: run emcc with verbose capture (~0.9s), saves clang cmd for next time

    Sketch artifacts are cached per-sketch in sketch_cache_dir.
    Returns path to the object file, or None on failure.
    """
    object_path = sketch_cache_dir / "sketch.o"

    # Check if recompilation needed (mtime check against wrapper, .ino, extra .cpp, and library)
    library_archive = build_dir / "ci" / "meson" / "wasm" / "libfastled.a"
    # Find the .ino file that the wrapper #includes
    example_name = wrapper_path.stem.replace("_wrapper", "")
    # The wrapper records the resolved sketch, including scratch paths outside
    # examples/. Its basename alone loses that identity.
    included_ino = next(
        (
            line[len('#include "') : -1]
            for line in wrapper_path.read_text().splitlines()
            if line.startswith('#include "') and line.endswith('.ino"')
        ),
        None,
    )
    ino_file = (
        Path(included_ino)
        if included_ino
        else resolve_example_dir(example_name) / f"{Path(example_name).name}.ino"
    )
    example_dir = ino_file.parent
    if object_path.exists():
        object_mtime = object_path.stat().st_mtime
        wrapper_mtime = wrapper_path.stat().st_mtime
        ino_mtime = ino_file.stat().st_mtime if ino_file.exists() else 0
        lib_mtime = library_archive.stat().st_mtime if library_archive.exists() else 0
        # Check additional .cpp/.h files in the example directory tree
        extra_mtime = 0.0
        for ext in ("*.cpp", "*.h"):
            for f in example_dir.rglob(ext):
                if ".build" not in f.parts:
                    extra_mtime = max(extra_mtime, f.stat().st_mtime)
        if (
            wrapper_mtime <= object_mtime
            and ino_mtime <= object_mtime
            and lib_mtime <= object_mtime
            and extra_mtime <= object_mtime
        ):
            print("[WASM] Sketch is up-to-date")
            return object_path

    sketch_flags = get_sketch_compile_flags(mode)

    includes = [
        f"-I{PROJECT_ROOT / 'src'}",
        f"-I{PROJECT_ROOT / 'src' / 'platforms' / 'wasm' / 'compiler'}",
        f"-I{example_dir}",
    ]

    # Header unit usage: use the .pcm BMI built by build_sketch_pch()
    sketch_pcm_path = build_dir / "wasm_pch.h.pcm"
    pch_args = []
    if sketch_pcm_path.exists():
        pch_args = [
            f"-fmodule-file={sketch_pcm_path}",
        ]

    emcc_args = (
        ["-c", str(wrapper_path), "-o", str(object_path)]
        + sketch_flags
        + includes
        + pch_args
    )

    print(f"[WASM] Compiling sketch: {wrapper_path.name}")

    # Native path: ctc-emcc handles command capture + caching internally.
    # Only one command capture ever happens (inside ctc-emcc's auto-cache).
    from ci.wasm_tools import get_native_emcc

    native_emcc = get_native_emcc()
    if native_emcc is not None:
        if verbose:
            print(f"[WASM] Using native emcc: {native_emcc}")
        result = RunningProcess.run(
            [native_emcc] + emcc_args,
            cwd=str(PROJECT_ROOT),
        )
        if result.returncode == 0:
            return object_path
        print(f"[WASM] Sketch compilation failed with return code {result.returncode}")
        return None

    # Python fallback (no native tools): two-tier intercept
    if _fast_compile(wrapper_path, object_path, build_dir, emcc_args, verbose):
        return object_path

    if verbose:
        print(f"[WASM] Compile args: {emcc_args}")

    rc = _intercept_emcc_compile(emcc_args, wrapper_path, object_path, build_dir)
    if rc != 0:
        print(f"[WASM] Sketch compilation failed with return code {rc}")
        return None

    return object_path


def _parse_wasm_ld_from_verbose(stderr_text: str) -> list[str] | None:
    """Parse the wasm-ld command from emcc verbose stderr output.

    emcc with EMCC_VERBOSE=1 prints the child commands as:
      /path/to/wasm-ld.exe arg1 arg2 ...
    """
    import shlex
    import sys

    # On Windows, use posix=False so backslash paths aren't treated as escape chars.
    # posix=False preserves literal quotes in tokens — strip them afterwards.
    posix = sys.platform != "win32"

    for line in stderr_text.splitlines():
        stripped = line.strip()
        if not stripped:
            continue
        # emcc verbose output prefixes commands with a space
        if "wasm-ld" in stripped.split()[0] if stripped.split() else False:
            try:
                tokens = shlex.split(stripped, posix=posix)
                if not posix:
                    # posix=False keeps outer quotes on tokens — strip them
                    tokens = [t.strip("'\"") for t in tokens]
                return tokens
            except ValueError:
                continue
    return None


def _link_cache_key(library_archive: Path) -> str:
    """Hash library archive mtime+size to detect when the engine changed."""
    st = library_archive.stat()
    content = f"{st.st_mtime}:{st.st_size}".encode()
    return hashlib.sha256(content).hexdigest()[:16]


def _sketch_glue_key(sketch_object: Path) -> str | None:
    """Hash external imports and definitions, not code bytes or timestamps.

    Local code edits can reuse glue. New imports and public definitions may
    change JS-library dependencies or KEEPALIVE exports and require emcc.
    """
    from ci.meson.build_config import resolve_wasm_native_entries

    nm = resolve_wasm_native_entries(PROJECT_ROOT).nm
    try:
        result: CompletedProcess[str] = RunningProcess.run(
            [nm, "--extern-only", "--format=posix", str(sketch_object)],
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
    except (OSError, RuntimeError):
        return None
    if result.returncode != 0:
        # Some native launchers invoke the Unix shell entry point as Python.
        # Use the very same installed emnm implementation directly in that
        # case; never substitute an unrelated host nm for WASM symbols.
        emscripten_root = os.environ.get("EMSCRIPTEN_ROOT")
        script = (
            Path(emscripten_root) / "tools" / "emnm.py" if emscripten_root else None
        )
        if script is None or not script.exists():
            return None
        result = RunningProcess.run(
            [
                sys.executable,
                str(script),
                "--extern-only",
                "--format=posix",
                str(sketch_object),
            ],
            capture_output=True,
            encoding="utf-8",
            errors="replace",
            check=False,
        )
        if result.returncode != 0:
            return None
    symbols: set[str] = set()
    for line in result.stdout.splitlines():
        fields = line.split()
        if len(fields) >= 2:
            category = "undefined" if fields[1] in ("U", "w", "v") else "defined"
            symbols.add(f"{category} {fields[0]}")
    return hashlib.sha256("\n".join(sorted(symbols)).encode()).hexdigest()


def _glue_link_key(library_archive: Path, sketch_object: Path) -> str | None:
    sketch_key = _sketch_glue_key(sketch_object)
    return (
        None
        if sketch_key is None
        else _link_cache_key(library_archive) + ":" + sketch_key
    )


def _intercept_emcc_link(
    emcc_args: list[str],
    sketch_object: Path,
    cached_wasm: Path,
    build_dir: Path,
    cwd: str,
    mode: str,
    library_archive: Path | None = None,
) -> int:
    """Run emcc link as a child process with verbose output to capture wasm-ld command.

    Uses EMCC_VERBOSE=1 to make emcc print the wasm-ld command to stderr,
    then saves it (with placeholders) for future fast re-linking via _fast_link().

    Cache this per sketch and glue symbol surface. Later code-only edits use
    _fast_link(), which runs wasm-ld directly.
    """
    from ci.wasm_tools import get_emcc

    emcc = get_emcc()

    # Set up env to capture wasm-ld command and preserve temp files
    emcc_tmp = build_dir / "emcc_tmp"
    emcc_tmp.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    env["EMCC_VERBOSE"] = "1"
    env["EMCC_DEBUG"] = "1"  # preserves temp files (js_symbols stub)
    env["EMCC_TEMP_DIR"] = str(emcc_tmp)
    env["EM_FORCE_RESPONSE_FILES"] = "0"  # ensure full command, no @file

    result = RunningProcess.run(
        [emcc] + emcc_args,
        cwd=cwd,
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        env=env,
        encoding="utf-8",
        errors="replace",
    )
    if result.stdout:
        print(result.stdout)

    if result.returncode != 0:
        # Print captured stderr so user sees the error
        if result.stderr:
            print(result.stderr, file=sys.stderr, end="")
        return result.returncode

    # Parse wasm-ld command from verbose output
    wasm_ld_cmd = _parse_wasm_ld_from_verbose(result.stderr)
    if wasm_ld_cmd is None:
        print("[WASM] Warning: could not capture wasm-ld command from verbose output")
        return 0  # link succeeded, just can't cache the fast path

    # Copy js_symbols stub from temp dir to build_dir for persistence
    emcc_temp_dir = emcc_tmp / "emscripten_temp"
    cached_stub = build_dir / "libemscripten_js_symbols.so"
    for i, arg in enumerate(wasm_ld_cmd):
        if "js_symbols" in arg:
            stub_src = Path(arg)
            if stub_src.exists():
                shutil.copy2(str(stub_src), str(cached_stub))
                wasm_ld_cmd[i] = str(cached_stub)
            break

    # Save wasm-ld command template with placeholders
    sketch_o_str = str(sketch_object)
    wasm_str = str(cached_wasm)
    template: list[str] = []
    for arg in wasm_ld_cmd:
        arg = arg.replace(sketch_o_str, "{sketch_o}")
        arg = arg.replace(wasm_str, "{output_wasm}")
        template.append(arg)
    cache_file = build_dir / "wasm_ld_args.json"
    cache_file.write_text(json.dumps(template), encoding="utf-8")

    # Save cache key so _fast_link() can detect stale caches
    if library_archive is not None and library_archive.exists():
        cache_key_file = build_dir / "wasm_ld_args.key"
        key = _glue_link_key(library_archive, sketch_object)
        if key is not None:
            cache_key_file.write_text(key, encoding="utf-8")
    (build_dir / "js_glue_fingerprint").write_text(
        _compute_js_glue_fingerprint(), encoding="utf-8"
    )
    (build_dir / "link_environment_fingerprint").write_text(
        _compute_link_environment_fingerprint(mode), encoding="utf-8"
    )

    # Clean up emcc temp dir (we've saved what we need)
    try:
        shutil.rmtree(str(emcc_temp_dir), ignore_errors=True)
    except OSError:
        pass

    return 0


def _fast_link(
    sketch_object: Path,
    cached_wasm: Path,
    build_dir: Path,
    mode: str,
    library_archive: Path | None = None,
    verbose: bool = False,
) -> bool:
    """Fast link using cached wasm-ld args + cached JS glue.

    Bypasses emcc entirely (~0.2s vs ~1.1s).
    Returns True on success, False to fall back to full emcc link.
    """
    cached_js_glue = build_dir / "fastled_glue.js"
    if not cached_js_glue.exists():
        return False

    cache_file = build_dir / "wasm_ld_args.json"
    if not cache_file.exists():
        return False

    # Check that the js_symbols stub exists
    cached_stub = build_dir / "libemscripten_js_symbols.so"
    if not cached_stub.exists():
        return False

    if not _js_glue_fingerprint_matches(build_dir):
        print("[WASM] JS glue inputs changed - invalidating linker cache")
        _clear_link_cache(build_dir)
        return False

    if not _link_environment_fingerprint_matches(build_dir, mode):
        print("[WASM] Link environment changed - invalidating linker cache")
        _clear_link_cache(build_dir)
        return False

    # Code-only sketch edits retain glue; changed symbol surfaces do not.
    cache_key_file = build_dir / "wasm_ld_args.key"
    if library_archive is not None and library_archive.exists():
        current_key = _glue_link_key(library_archive, sketch_object)
        if cache_key_file.exists():
            stored_key = cache_key_file.read_text(encoding="utf-8").strip()
            if current_key is None or stored_key != current_key:
                print("[WASM] Link inputs changed — invalidating linker cache")
                _clear_link_cache(build_dir)
                return False
        else:
            # No key file — can't verify, invalidate to be safe
            _clear_link_cache(build_dir)
            return False

    try:
        template_args: list[str] = json.loads(cache_file.read_text(encoding="utf-8"))
    except (json.JSONDecodeError, OSError):
        return False

    # Substitute placeholders and upgrade --strip-debug → --strip-all
    # (safe because all needed symbols use explicit --export flags)
    cmd: list[str] = []
    for arg in template_args:
        arg = arg.replace("{sketch_o}", str(sketch_object))
        arg = arg.replace("{output_wasm}", str(cached_wasm))
        if arg == "--strip-debug":
            arg = "--strip-all"
        cmd.append(arg)

    if verbose:
        print(f"[WASM] Fast link cmd: {cmd}")

    print("[WASM] Fast linking (wasm-ld only)...")
    try:
        result = RunningProcess.run(cmd, cwd=str(PROJECT_ROOT))
    except (OSError, RuntimeError):
        # Executable not found (e.g. stale cache with bad path) — fall back
        _clear_link_cache(build_dir)
        return False
    if result.returncode != 0:
        print("[WASM] Fast link failed, falling back to full emcc link")
        # Delete stale cache so next run recaptures
        _clear_link_cache(build_dir)
        return False

    # Copy cached JS glue to sketch cache dir (use copy, not copy2,
    # so mtime is current — prevents stale mtime from triggering re-links)
    js_dest = cached_wasm.parent / "fastled.js"
    shutil.copy(str(cached_js_glue), str(js_dest))
    return True


def link_wasm(
    sketch_object: Path,
    build_dir: Path,
    sketch_cache_dir: Path,
    output_js: Path,
    mode: str,
    verbose: bool = False,
) -> bool:
    """
    Link sketch.o + libfastled.a → fastled.js + fastled.wasm.

    Two-tier linking strategy:
    1. Fast path: reuse cached JS glue + run wasm-ld directly (~0.2s)
    2. Full path: run emcc to generate JS glue + wasm (~1.1s), then cache

    The JS glue and exported roots depend on both library and sketch inputs.
    Reuse it for the same sketch when the library key and sketch import/global
    symbol surface are unchanged. Code-only edits still need a wasm-ld link.

    Returns True on success.
    """
    library_archive = build_dir / "ci" / "meson" / "wasm" / "libfastled.a"

    if not library_archive.exists():
        print(f"[WASM] Library not found: {library_archive}")
        return False

    # Intermediate linked output in per-sketch cache
    cached_js = sketch_cache_dir / "fastled.js"
    cached_wasm = sketch_cache_dir / "fastled.wasm"
    # Imports, KEEPALIVE exports and JS-library dependencies depend on the
    # linked sketch. Never reuse a fetching sketch's glue for no-fetch Blink.
    link_cache_dir = sketch_cache_dir / "link"
    link_cache_dir.mkdir(parents=True, exist_ok=True)

    # Check if linking needed (compare inputs vs cached output)
    if cached_js.exists() and cached_wasm.exists():
        output_mtime = min(cached_js.stat().st_mtime, cached_wasm.stat().st_mtime)
        inputs_newer = (
            sketch_object.stat().st_mtime > output_mtime
            or library_archive.stat().st_mtime > output_mtime
        )
        if (
            not inputs_newer
            and _js_glue_fingerprint_matches(link_cache_dir)
            and _link_environment_fingerprint_matches(link_cache_dir, mode)
        ):
            _copy_linked_output(sketch_cache_dir, output_js)
            print("[WASM] Link output up-to-date (cached)")
            return True

    # Fast path: reuse cached JS glue + run wasm-ld directly.
    # Disabled when asyncify is active — asyncify is a Binaryen pass that
    # only runs through emcc, not wasm-ld.
    # Also disabled when SEPARATE_DWARF_URL is used — emcc handles DWARF
    # extraction as a post-link step that wasm-ld alone cannot perform.
    link_flags = get_link_flags(mode)
    uses_asyncify = any("ASYNCIFY" in f for f in link_flags)
    needs_separate_dwarf = any("SEPARATE_DWARF" in f for f in link_flags)
    if not uses_asyncify and not needs_separate_dwarf:
        if _fast_link(
            sketch_object, cached_wasm, link_cache_dir, mode, library_archive, verbose
        ):
            _copy_linked_output(sketch_cache_dir, output_js)
            print(f"[WASM] Output: {output_js}")
            return True

    js_library = (
        PROJECT_ROOT / "src" / "platforms" / "wasm" / "compiler" / "js_library.js"
    )

    includes = [
        f"-I{PROJECT_ROOT / 'src'}",
        f"-I{PROJECT_ROOT / 'src' / 'platforms' / 'wasm'}",
        f"-I{PROJECT_ROOT / 'src' / 'platforms' / 'wasm' / 'compiler'}",
    ]

    emcc_args = (
        [str(sketch_object), str(library_archive)]
        + includes
        + [f"--js-library={js_library}"]
        + ["-o", str(cached_js)]
        + link_flags
    )

    if verbose:
        print(f"[WASM] Link args: {emcc_args}")

    print("[WASM] Linking final WASM module...")
    rc = _intercept_emcc_link(
        emcc_args,
        sketch_object,
        cached_wasm,
        link_cache_dir,
        str(PROJECT_ROOT),
        mode,
        library_archive,
    )
    if rc != 0:
        print(f"[WASM] Linking failed with return code {rc}")
        _clear_linked_output(sketch_cache_dir, output_js)
        return False

    # Cache JS glue for code-only edits of this sketch's symbol surface.
    cached_js_glue = link_cache_dir / "fastled_glue.js"
    shutil.copy2(str(cached_js), str(cached_js_glue))

    _copy_linked_output(sketch_cache_dir, output_js)
    print(f"[WASM] Output: {output_js}")
    return True


def _copy_linked_output(sketch_cache_dir: Path, output_js: Path) -> None:
    """Copy linked .js and .wasm from sketch cache to final output directory."""
    output_dir = output_js.parent
    output_dir.mkdir(parents=True, exist_ok=True)

    cached_js = sketch_cache_dir / "fastled.js"
    cached_wasm = sketch_cache_dir / "fastled.wasm"

    if cached_js.exists():
        shutil.copy2(str(cached_js), str(output_js))
    if cached_wasm.exists():
        shutil.copy2(str(cached_wasm), str(output_js.with_suffix(".wasm")))

    # Copy DWARF debug info if present (produced by SEPARATE_DWARF_URL)
    cached_dwarf = sketch_cache_dir / "fastled.wasm.dwarf"
    if cached_dwarf.exists():
        shutil.copy2(str(cached_dwarf), str(output_dir / cached_dwarf.name))

    # Copy any other generated files (worker JS, etc.)
    for f in sketch_cache_dir.iterdir():
        if f.suffix in (".js", ".wasm") and f.name not in (
            "fastled.js",
            "fastled.wasm",
        ):
            shutil.copy2(str(f), str(output_dir / f.name))


def _clear_linked_output(sketch_cache_dir: Path, output_js: Path) -> None:
    """Remove stale linked artifacts after a hard link failure."""
    output_dir = output_js.parent
    stale_paths = [
        sketch_cache_dir / "fastled.js",
        sketch_cache_dir / "fastled.wasm",
        sketch_cache_dir / "fastled.wasm.dwarf",
        output_js,
        output_js.with_suffix(".wasm"),
        output_dir / "fastled.wasm.dwarf",
    ]
    for path in stale_paths:
        path.unlink(missing_ok=True)


def _copy_from_dist(dist_dir: Path, output_dir: Path) -> None:
    """Copy Vite build output from dist/ to the output directory."""
    for item in dist_dir.iterdir():
        dst = output_dir / item.name
        if item.is_dir():
            if dst.exists():
                shutil.rmtree(dst)
            shutil.copytree(item, dst)
        else:
            shutil.copy2(item, dst)


def _run_npm(args: list[str], cwd: Path) -> int:
    """Run npm via nodejs-wheel."""
    from nodejs_wheel import npm as npm_func  # type: ignore[import-untyped]

    return npm_func(args, cwd=str(cwd))


def _run_npx(args: list[str], cwd: Path) -> int:
    """Run npx via nodejs-wheel."""
    from nodejs_wheel import npx as npx_func  # type: ignore[import-untyped]

    return npx_func(args, cwd=str(cwd))


def copy_templates(output_dir: Path) -> None:
    """Copy template files using the bundled esbuild frontend pipeline."""
    from ci.esbuild_frontend import copy_dist_to_output

    copy_dist_to_output(output_dir)


def generate_manifest(example_name: str, output_dir: Path) -> None:
    """Write files.json and put every data file it lists beside it.

    The frontend fetches each entry relative to index.html and refuses to run
    setup() if one is missing, so the files have to be inside ``output_dir``.
    """
    example_dir = resolve_example_dir(example_name)
    data_extensions = frozenset(
        (".json", ".csv", ".txt", ".cfg", ".bin", ".dat", ".mp3", ".wav")
    )
    data_files: list[dict[str, str | int]] = []
    _SKIP = frozenset(("fastled_js", ".build"))
    # clangd/editor integration artifacts (`fastled --write-clangd`, IDE
    # setups) that match data extensions but must never ship as sketch data.
    _SKIP_FILES = frozenset(("compile_commands.json",))

    # The output directory can have any name; its copies are not sketch data.
    served_dir = output_dir.resolve()

    # Use os.scandir with directory pruning — avoids walking fastled_js/ and .build/
    # On Windows, DirEntry.stat() reuses FindFirstFile data (no extra syscall)
    example_str = str(example_dir)
    example_len = len(example_str)
    if not example_str.endswith(os.sep):
        example_len += 1
    stack = [example_str]
    while stack:
        current = stack.pop()
        try:
            with os.scandir(current) as it:
                for entry in it:
                    try:
                        if entry.is_dir(follow_symlinks=False):
                            # Prune hidden dirs (.vscode, .build variants) in
                            # addition to the explicit skip list.
                            if (
                                entry.name not in _SKIP
                                and not entry.name.startswith(".")
                                and Path(entry.path).resolve() != served_dir
                            ):
                                stack.append(entry.path)
                        elif entry.is_file(follow_symlinks=False):
                            # IDE/tooling artifacts live next to the .ino but
                            # are not sketch data: listing them makes the
                            # frontend fetch (and 404) them at runtime.
                            if entry.name.startswith(".") or entry.name in _SKIP_FILES:
                                continue
                            _, ext = os.path.splitext(entry.name)
                            if ext.lower() in data_extensions:
                                rel_path = Path(entry.path[example_len:]).as_posix()
                                size = entry.stat(follow_symlinks=False).st_size
                                data_files.append({"path": rel_path, "size": size})
                    except OSError:
                        pass
        except OSError:
            pass

    for data_file in data_files:
        rel_path = str(data_file["path"])
        served = output_dir / rel_path
        served.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(example_dir / rel_path, served)

    files_json = output_dir / "files.json"
    with open(files_json, "w", encoding="utf-8") as f:
        json.dump(data_files, f, indent=2)


def generate_asset_manifest(example_name: str, output_dir: Path) -> None:
    """Generate the v1 asset manifest for `<sketch>/data/*.lnk` files.

    Part of FastLED issue #2284. Scans the sketch's ``data/`` directory for
    ``*.lnk`` asset-link files, parses each into ``{url, sha256, fallback}``,
    and writes the resulting manifest to ``<output_dir>/asset_manifest.json``.
    The browser loader verifies ``sha256`` and retries ``fallback`` (#4025).

    The HTML bootstrap (``src/platforms/wasm/compiler/index.ts``) fetches
    this file and injects it as ``window.fastledAssetManifest``. The C++
    runtime side consumes the same data via ``fl::register_asset`` calls
    emitted into generated C++ (see ``ci/compiler/asset_scanner.py``).
    """
    from ci.compiler.asset_scanner import scan_sketch_assets, write_manifest_json

    sketch_dir = resolve_example_dir(example_name)
    scan = scan_sketch_assets(sketch_dir)
    for warning in scan.warnings:
        print(f"[WASM] {warning}", file=sys.stderr)

    manifest_path = output_dir / "asset_manifest.json"
    write_manifest_json(scan, manifest_path)
    if scan.manifest:
        print(
            f"[WASM] Wrote asset manifest ({len(scan.manifest)} entries) -> {manifest_path}"
        )


def build(
    example: str,
    output: str,
    mode: str = "quick",
    verbose: bool = False,
    force: bool = False,
    defines: list[str] | None = None,
) -> int:
    """Core build function — callable directly without argparse overhead."""
    previous_defines = os.environ.get("FASTLED_WASM_EXTRA_DEFINES")
    if defines:
        os.environ["FASTLED_WASM_EXTRA_DEFINES"] = json.dumps(defines)
    else:
        os.environ.pop("FASTLED_WASM_EXTRA_DEFINES", None)
    try:
        start_time = time.time()
        build_dir = get_build_dir(mode, defines)
        sketch_cache_dir = get_sketch_cache_dir(example, mode, defines)
        output_js = Path(output)
        # Auto-fix: if output looks like a directory (no .js suffix), append fastled.js
        if output_js.suffix != ".js":
            output_js = output_js / "fastled.js"
        output_dir = output_js.parent

        print(f"[WASM] Building {example} (mode: {mode})")

        # Step 1: Configure meson
        if not ensure_meson_configured(build_dir, mode, force):
            return 1

        # Step 2: Build library via ninja (skipped if source fingerprint matches)
        lib_start = time.time()
        lib_ok, lib_was_rebuilt = build_library(build_dir, mode, verbose)
        if not lib_ok:
            return 1

        # Step 2b: Build sketch-specific PCH (invalidated when library sources change)
        sketch_pch = build_sketch_pch(
            build_dir, mode, lib_was_rebuilt=lib_was_rebuilt, verbose=verbose
        )
        if sketch_pch is None:
            print("[WASM] WARNING: Sketch PCH build failed, continuing without PCH")
        lib_time = time.time() - lib_start

        # Step 3: Create wrapper and compile sketch (per-sketch cache)
        sketch_start = time.time()
        wrapper = create_wrapper(example, sketch_cache_dir)
        sketch_obj = compile_sketch(wrapper, build_dir, sketch_cache_dir, mode, verbose)
        if sketch_obj is None:
            return 1
        sketch_time = time.time() - sketch_start

        # Step 4: Link (per-sketch cache, copy to output)
        link_start = time.time()
        output_dir.mkdir(parents=True, exist_ok=True)
        if not link_wasm(
            sketch_obj, build_dir, sketch_cache_dir, output_js, mode, verbose
        ):
            # Self-healing: link failures from signature mismatches or
            # undefined symbols usually mean stale object files.  Nuke
            # caches and retry the full build pipeline once.
            print("[WASM] Link failed, attempting self-healing rebuild...")
            if _recover_stale_wasm_build(build_dir, mode):
                # Also invalidate sketch cache so it gets recompiled
                sketch_o = sketch_cache_dir / "sketch.o"
                if sketch_o.exists():
                    sketch_o.unlink(missing_ok=True)
                # Retry: library → PCH → sketch → link
                lib_ok2, _ = build_library(build_dir, mode, verbose)
                if lib_ok2:
                    sketch_pch2 = build_sketch_pch(
                        build_dir, mode, lib_was_rebuilt=True, verbose=verbose
                    )
                    if sketch_pch2 is None:
                        print("[WASM] WARNING: PCH rebuild failed during recovery")
                    sketch_obj2 = compile_sketch(
                        wrapper, build_dir, sketch_cache_dir, mode, verbose
                    )
                    if sketch_obj2 is not None and link_wasm(
                        sketch_obj2,
                        build_dir,
                        sketch_cache_dir,
                        output_js,
                        mode,
                        verbose,
                    ):
                        link_time = time.time() - link_start
                        print("[WASM] Self-healing link succeeded")
                    else:
                        print("[WASM] Self-healing link failed")
                        return 1
                else:
                    print("[WASM] Self-healing library rebuild failed")
                    return 1
            else:
                return 1
        link_time = time.time() - link_start

        # Step 5: Copy templates and generate manifest
        copy_templates(output_dir)
        generate_manifest(example, output_dir)
        # v1 asset pipeline (issue #2284): scan <sketch>/data/ for *.lnk
        # files and emit asset_manifest.json beside fastled.js. The HTML
        # loader injects this as window.fastledAssetManifest so both JS
        # consumers and C++ (via fl::resolve_asset) see the same data.
        generate_asset_manifest(example, output_dir)

        total_time = time.time() - start_time
        print(f"\n[WASM] Build successful!")
        print(f"  Library:  {lib_time:.2f}s")
        print(f"  Sketch:   {sketch_time:.2f}s")
        print(f"  Linking:  {link_time:.2f}s")
        print(f"  Total:    {total_time:.2f}s")
        return 0

    except KeyboardInterrupt:
        print("\n[WASM] Build interrupted by user")
        raise
    except Exception as e:
        print(f"[WASM] Build failed: {e}", file=sys.stderr)
        import traceback

        traceback.print_exc()
        return 1
    finally:
        if previous_defines is None:
            os.environ.pop("FASTLED_WASM_EXTRA_DEFINES", None)
        else:
            os.environ["FASTLED_WASM_EXTRA_DEFINES"] = previous_defines


def main() -> int:
    """CLI entry point — parses args and delegates to build()."""
    parser = argparse.ArgumentParser(description="Build WASM example")
    parser.add_argument("--example", required=True, help="Example name (e.g., Blink)")
    parser.add_argument("-o", "--output", required=True, help="Output JS file path")
    parser.add_argument(
        "--mode",
        default="quick",
        choices=["quick", "debug", "release"],
        help="Build mode",
    )
    parser.add_argument("-v", "--verbose", action="store_true", help="Verbose output")
    parser.add_argument(
        "--force", action="store_true", help="Force meson reconfiguration"
    )
    parser.add_argument("--defines", help="Comma-separated compiler definitions")
    args = parser.parse_args()
    defines = args.defines.split(",") if args.defines else None
    return build(
        args.example, args.output, args.mode, args.verbose, args.force, defines
    )


if __name__ == "__main__":
    sys.exit(main())
