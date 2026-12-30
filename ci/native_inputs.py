"""What the native build and tests of ordinary CI really read.

`collect` asks Ninja for the dependencies that the compiler wrote down while the
targets were built. `ci_skip.py` stores the answer with the pass it belongs to
and compares it before the next build.

The compiler does not know everything, so four kinds of input follow a rule:

- `RULES`: files that configure the build or run the tests.
- `python_files`: every module these scripts can import.
- `names_digest`: a new, deleted or renamed file can change a glob or an
  `#include` lookup without any known file changing, so the names count too.
- `machine`: the build uses `-march=native` and libraries of the system.
"""

import ast
import hashlib
import os
import platform
from collections.abc import Iterable
from dataclasses import dataclass
from pathlib import Path
from typing import cast

from running_process import PIPE, RunningProcess


# The build directories of the smoke tests, the example gate and the Windows
# build in template_unit_test.yml.
BUILD_DIRS = (".build/meson-debug-thin", ".build/cross-windows-x64")

RULES = (
    "test",
    "test.py",
    "ci-native",
    "ci/util/keep_editable_fbuild.sh",
    "meson.build",
    "meson.options",
    "examples/meson.build",
    "ci/meson/**",
    "ci/examples/**",
    # Configuring the build reads the sources and runs the scripts; the tests
    # open data files and sanitizer lists, which no compiler can report.
    "tests/**",
    # The same goes for the sketches.
    "examples/**/*.ino",
)

# Scripts that CI, Meson or another script starts. Their imports are followed.
ENTRY_POINTS = (
    "test.py",
    "ci/compile_pch.py",
    "ci/cross_build.py",
    "ci/examples/*.py",
    "ci/meson/**/*.py",
    "ci/native_ci.py",
    "ci/run_tests.py",
    "ci/util/meson_example_runner.py",
    "tests/discover_tests.py",
    "tests/organize_tests.py",
    "tests/test_config.py",
    "tests/test_helpers.py",
    "tests/test_metadata_cache.py",
    "tests/test_wrapper.py",
    "tests/profile/*.py",
)

# A new file of these kinds in these places does not reach the native build.
NAME_ROOTS = ("src", "tests", "examples", "ci/meson")
NOT_NATIVE = frozenset({".md", ".ts", ".js", ".css", ".html", ".pyc"})

# Compilers and system headers. A dependency anywhere else is a surprise.
SYSTEM_ROOTS = ("/usr", "/lib", "/opt", "/nix/store")
# soldr's toolchain. The soldr version, which is part of the record's name,
# decides what is here, and it may not be unpacked yet when CI compares.
TOOL_ROOTS = ("~/.soldr", "~/.cache/fastled", "~/.cache/soldr")


@dataclass(frozen=True, slots=True)
class Inputs:
    """Dependencies of one build."""

    files: list[str]  # Relative to the repository.
    system: dict[str, str]  # Path to content digest.


def digest(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def _below(path: Path, roots: Iterable[str]) -> bool:
    return any(path.is_relative_to(Path(root).expanduser()) for root in roots)


def ninja_dependencies(build_dir: Path) -> set[Path]:
    """Every file that Ninja's dependency log names for this directory."""
    result = RunningProcess.run(
        ["ninja", "-C", str(build_dir), "-t", "deps"],
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        check=False,
        timeout=120,
        encoding="utf-8",
    )
    if result.returncode != 0:
        raise RuntimeError(f"no dependency log in {build_dir}")
    found: set[Path] = set()
    for line in cast(str, result.stdout or "").splitlines():
        # "target: #deps 3, deps mtime 1 (VALID)", then one indented path each.
        if line.startswith("    "):
            found.add(Path(os.path.normpath(build_dir / line.strip())))
        elif line.endswith("(STALE)"):
            raise RuntimeError(f"outdated dependencies in {build_dir}: {line}")
    return found


def collect(root: Path) -> Inputs:
    """Inputs of the finished builds. Raises when the answer is not certain."""
    files: set[str] = set()
    system: dict[str, str] = {}
    for name in BUILD_DIRS:
        found = ninja_dependencies(root / name)
        if not any(path.is_relative_to(root / "src") for path in found):
            raise RuntimeError(f"{name} names no source file")
        for path in found:
            if path.is_relative_to(root):
                relative = path.relative_to(root).as_posix()
                # Both are made from other inputs: the build, and the packages
                # whose versions are part of the record's name.
                if relative.startswith((".build/", ".venv/")):
                    continue
                if not path.is_file():
                    raise RuntimeError(f"{relative} is gone")
                files.add(relative)
            elif path.is_file() and _below(path, (*SYSTEM_ROOTS, *TOOL_ROOTS)):
                system[str(path)] = digest(path)
            else:
                raise RuntimeError(f"unexpected dependency {path}")
    files.update(python_files(root))
    return Inputs(sorted(files), system)


def changed_system_file(system: dict[str, str]) -> str | None:
    """The first compiler or system file that differs, or None."""
    for name, known in system.items():
        path = Path(name)
        if not path.is_file():
            if _below(path, TOOL_ROOTS):
                continue
            return name
        if digest(path) != known:
            return name
    return None


def names_digest(root: Path) -> str:
    names = sorted(
        path.relative_to(root).as_posix()
        for top in NAME_ROOTS
        for path in (root / top).rglob("*")
        if path.suffix not in NOT_NATIVE
        and "node_modules" not in path.parts
        and path.is_file()
    )
    return hashlib.sha256("\n".join(names).encode("utf-8")).hexdigest()


def _imports(path: Path, root: Path) -> set[str]:
    package = path.relative_to(root).parts[:-1]
    names: set[str] = set()
    for node in ast.walk(ast.parse(path.read_text(encoding="utf-8"))):
        if isinstance(node, ast.Import):
            names.update(alias.name for alias in node.names)
        elif isinstance(node, ast.ImportFrom):
            above = package[: len(package) - node.level + 1] if node.level else ()
            base = ".".join([*above, *([node.module] if node.module else [])])
            names.add(base)
            names.update(f"{base}.{alias.name}" for alias in node.names)
    return names


def python_files(root: Path) -> set[str]:
    """The entry points and every repository module they can import."""
    seen: set[Path] = set()
    waiting = [path for entry in ENTRY_POINTS for path in root.glob(entry)]
    while waiting:
        path = waiting.pop()
        if path in seen:
            continue
        seen.add(path)
        for name in _imports(path, root):
            # Importing a.b.c also runs a/__init__.py and a/b/__init__.py.
            parts = name.split(".")
            for length in range(1, len(parts) + 1):
                module = root.joinpath(*parts[:length])
                candidates = (module.with_suffix(".py"), module / "__init__.py")
                waiting.extend(found for found in candidates if found.is_file())
    return {path.relative_to(root).as_posix() for path in seen}


def machine() -> list[str]:
    """The processor and the installed system packages."""
    facts = [platform.processor()]
    cpu = Path("/proc/cpuinfo")
    if cpu.is_file():
        wanted = ("model name", "flags", "Features", "CPU part")
        lines = cpu.read_text(encoding="utf-8", errors="replace").splitlines()
        facts += sorted({line for line in lines if line.startswith(wanted)})
    packages = Path("/var/lib/dpkg/status")
    if packages.is_file():
        facts.append(digest(packages))
    return facts
