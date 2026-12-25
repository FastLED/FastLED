"""Check, compile and link FastLED's native tests for Windows and macOS on Linux.

CI has no Windows or macOS machines. This builds the same Meson graph as
``bash test`` for those systems with soldr's cross toolchains, so a source or
link break there still fails the PR. The binaries are never executed: only the
Linux build runs its tests.

    uv run ci/cross_build.py                      # smoke inventory, all targets
    uv run ci/cross_build.py --full               # every unit test and example
    uv run ci/cross_build.py --target macos-arm64
"""

import argparse
import functools
import os
import shutil
import sys
import time
from dataclasses import dataclass
from pathlib import Path
from typing import cast

from running_process import PIPE, RunningProcess

from ci.meson.build_config import (
    find_strict_path_violations,
    normalize_meson_private_include_paths,
)
from ci.meson.io_utils import write_if_different
from ci.meson.meson_markers import inject_zccache_wrapping
from ci.meson.native_launchers import _find_zccache_binary
from ci.native_ci import CPP_SMOKE
from ci.util.cpu_count import effective_cpu_count
from ci.util.paths import PROJECT_ROOT


@dataclass(frozen=True, slots=True)
class CrossTarget:
    """One system FastLED's host tests are compiled for but not run on."""

    triple: str
    system: str
    cpu_family: str
    library_suffix: str
    # Fixed CPU level; `-march=native` would describe the build machine.
    arch_args: tuple[str, ...]


# The first release for Apple Silicon, so both architectures can share it.
MACOS_MINIMUM = "11.0"

TARGETS = {
    "windows-x64": CrossTarget(
        "x86_64-pc-windows-gnu", "windows", "x86_64", ".dll", ("-march=x86-64-v3",)
    ),
    "macos-x64": CrossTarget(
        "x86_64-apple-darwin", "darwin", "x86_64", ".dylib", ("-march=x86-64-v3",)
    ),
    "macos-arm64": CrossTarget(
        "aarch64-apple-darwin", "darwin", "aarch64", ".dylib", ()
    ),
}


@dataclass(frozen=True, slots=True)
class Toolchain:
    """Command prefixes for one target's compilers and archiver."""

    cc: list[str]
    cxx: list[str]
    ar: list[str]
    # Meson's compile probes reject link-only flags, so they stay separate.
    link_args: tuple[str, ...] = ()


def _soldr_path(*args: str) -> Path:
    """Ask soldr for one tool path, provisioning the toolchain on first use."""
    soldr = shutil.which("soldr")
    if soldr is None:
        raise RuntimeError("`soldr` is not on PATH; run through `uv run`")
    result = RunningProcess.run(
        [soldr, "c++", *args],
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        check=False,
        timeout=900,
        encoding="utf-8",
        errors="replace",
    )
    lines = cast(str, result.stdout or "").strip().splitlines()
    path = Path(lines[-1]) if lines else Path()
    if result.returncode != 0 or not lines or not path.exists():
        raise RuntimeError(
            f"`soldr c++ {' '.join(args)}` failed "
            f"(rc={result.returncode}): {cast(str, result.stderr)}"
        )
    return path


@dataclass(frozen=True, slots=True)
class MingwParts:
    """Where soldr keeps the headers and libraries of its mingw GCC."""

    root: Path
    usr: Path
    gcc_dir: Path


@functools.lru_cache(maxsize=1)
def _mingw_parts() -> MingwParts:
    gxx = _soldr_path("--target", TARGETS["windows-x64"].triple, "--print-cxx")
    root = gxx.parent.parent
    gcc_dirs = sorted((root / "lib" / "gcc" / "x86_64-w64-mingw32").glob("*/include"))
    usr = root / "x86_64-w64-mingw32" / "sysroot" / "usr"
    if len(gcc_dirs) != 1 or not (usr / "include" / "stdlib.h").is_file():
        raise RuntimeError(f"unexpected soldr mingw layout under {root}")
    return MingwParts(root, usr, gcc_dirs[0].parent)


def mingw_clang_flags() -> list[str]:
    """What makes soldr's Linux clang compile for Windows x64.

    soldr's Windows clang driver targets MSVC, whose standard library rejects
    the C++11 mode FastLED builds in, and its GNU target is GCC only. FastLED's
    Windows host build has always been clang with the mingw ABI, so keep that.
    """
    parts = _mingw_parts()
    return [
        "--target=x86_64-w64-mingw32",
        f"--sysroot={parts.root}",
        "-idirafter",
        str(parts.usr / "include"),
    ]


def _mingw_toolchain() -> Toolchain:
    llvm_bin = _soldr_path("--clang", "--print-cxx").parent
    parts = _mingw_parts()
    # Meson asks the compiler which linker it drives, so -fuse-ld belongs here.
    flags = [*mingw_clang_flags(), f"-B{parts.usr / 'lib'}", "-fuse-ld=lld"]
    return Toolchain(
        cc=[str(llvm_bin / "clang"), *flags],
        cxx=[str(llvm_bin / "clang++"), *flags],
        ar=[str(llvm_bin / "llvm-ar")],
        link_args=("-lwinpthread", f"-L{parts.usr / 'lib'}", f"-L{parts.gcc_dir}"),
    )


def resolve_toolchain(target: CrossTarget) -> Toolchain:
    if target.system == "windows":
        return _mingw_toolchain()
    select = ("--clang", "--target", target.triple)
    # soldr's Intel default predates aligned_alloc, which arrived in 10.15.
    minimum = f"-mmacosx-version-min={MACOS_MINIMUM}"
    return Toolchain(
        cc=[str(_soldr_path(*select, "--print-cc")), minimum],
        cxx=[str(_soldr_path(*select, "--print-cxx")), minimum],
        ar=[str(_soldr_path(*select, "--print-ar"))],
    )


def render_cross_file(target: CrossTarget, tools: Toolchain) -> str:
    def array(items: "list[str] | tuple[str, ...]") -> str:
        if any("'" in item or "\\" in item for item in items):
            raise RuntimeError(f"cannot quote for Meson: {items}")
        return "[" + ", ".join(f"'{item}'" for item in items) + "]"

    return f"""# Generated by ci/cross_build.py
[binaries]
c = {array(tools.cc)}
cpp = {array(tools.cxx)}
ar = {array(tools.ar)}

[built-in options]
cpp_link_args = {array(tools.link_args)}

[host_machine]
system = '{target.system}'
cpu_family = '{target.cpu_family}'
cpu = '{target.cpu_family}'
endian = 'little'

[properties]
needs_exe_wrapper = true
fastled_arch_args = {array(target.arch_args)}
"""


def ninja_goals(target: CrossTarget, full: bool) -> list[str]:
    exe = ".exe" if target.system == "windows" else ""
    examples = f"ci/meson/compile_tests/compile-tests{exe}"
    if full:
        return [
            *("all", "all_tests", "integration_tests", "examples-host", examples),
            # These three belong to no alias.
            f"tests/color_profile_tiny_layout{exe}",
            f"tests/color_profile_tiny_runtime{exe}",
            f"tests/engine_worker_defaults_runtime{target.library_suffix}",
        ]
    tests = [f"tests/{name}{target.library_suffix}" for name in CPP_SMOKE]
    return [f"tests/runner{exe}", *tests, examples]


def _run(cmd: list[str], env: dict[str, str]) -> None:
    result = RunningProcess.run(
        cmd, cwd=PROJECT_ROOT, env=env, check=False, timeout=2400
    )
    if result.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd[:4])} ... exited {result.returncode}")


def build(name: str, *, full: bool, jobs: int, keep_going: bool) -> None:
    target = TARGETS[name]
    build_dir = PROJECT_ROOT / ".build" / f"cross-{name}"
    cross_file = build_dir.with_suffix(".ini")
    cross_file.parent.mkdir(parents=True, exist_ok=True)
    text = render_cross_file(target, resolve_toolchain(target))
    write_if_different(cross_file, text)
    # The cross file of the last setup that succeeded.
    applied = build_dir / "cross-file.applied"
    same_tools = applied.exists() and applied.read_text(encoding="utf-8") == text
    env = os.environ.copy()
    env.setdefault("ZCCACHE_STRICT_PATHS", "absolute")
    env.setdefault("ZCCACHE_PATH_REMAP", "auto")

    setup = [
        "meson",
        "setup",
        str(build_dir),
        "--cross-file",
        str(cross_file),
        "-Dbuild_mode=quick",
        f"-Denable_full_examples={str(full).lower()}",
    ]
    if (build_dir / "build.ninja").exists():
        # Reconfiguring keeps the compiler Meson found first.
        setup.insert(2, "--reconfigure" if same_tools else "--wipe")
    _run(setup, env)
    applied.write_text(text, encoding="utf-8")
    normalize_meson_private_include_paths(build_dir)
    violations = find_strict_path_violations(build_dir)
    if violations:
        raise RuntimeError(f"relative include flags in {build_dir}: {violations[:5]}")
    if not inject_zccache_wrapping(build_dir, _find_zccache_binary()):
        raise RuntimeError(f"could not route {build_dir} through zccache")
    ninja = ["ninja", "-C", str(build_dir), f"-j{jobs}"]
    if keep_going:
        ninja.append("-k0")
    _run([*ninja, *ninja_goals(target, full)], env)


def check_sources() -> None:
    """Apply the parsed C++ lint rules to the Windows branches of the sources.

    Lint on Linux never sees them; it parses the sources as Linux code.
    """
    from ci.lint_cpp.run_all_checkers import run_combined_ast_check
    from ci.tools.check_noexcept import AST_TARGET_ENV

    os.environ[AST_TARGET_ENV] = "windows"
    try:
        results = run_combined_ast_check()
    finally:
        del os.environ[AST_TARGET_ENV]
    found = [
        f"{path}:{violation.line_number}: {violation.content}"
        for result in results
        for path, file in result.violations.items()
        for violation in file.violations
    ]
    if found:
        raise RuntimeError("Windows source checks:\n" + "\n".join(found))


class Args(argparse.Namespace):
    target: list[str] | None = None
    full: bool = False
    jobs: int = 2
    keep_going: bool = False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", action="append", choices=tuple(TARGETS))
    parser.add_argument("--full", action="store_true")
    parser.add_argument("--jobs", type=int, default=effective_cpu_count())
    parser.add_argument("--keep-going", action="store_true")
    args = parser.parse_args(namespace=Args())
    if not sys.platform.startswith("linux"):
        parser.error("cross builds run on Linux")

    failed: list[str] = []
    for name in args.target or TARGETS:
        started = time.monotonic()
        try:
            if name == "windows-x64":
                check_sources()
            build(name, full=args.full, jobs=args.jobs, keep_going=args.keep_going)
        except RuntimeError as error:
            print(f"[cross] {name}: FAILED: {error}", file=sys.stderr, flush=True)
            failed.append(name)
        else:
            elapsed = time.monotonic() - started
            print(
                f"[cross] {name}: compiled and linked in {elapsed:.0f}s",
                flush=True,
            )
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
