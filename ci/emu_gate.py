#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# ///
"""Select or run declared emulator gates (stdlib only; prefers Python 3.11+).

Usage: uv run --no-project ci/emu_gate.py --base origin/master --head HEAD
Add --run to execute, or --json for the v1 attestation payload. Exit codes:
0 = selected/all executed gates passed; 3 = no gates; 1 = execution/config error.
Unmapped paths are always reported, including declared no-emulator gaps.

The worktree's ci/emu_map.toml declares a [[platforms]] array of records with
paths (glob strings), gates ("emulator:environment" strings), and optional gap
text. Overlapping records union their gates; an empty gates list is a coverage
gap.

--run expects projects already staged at .build/fbuild/<environment>, as in
ci/stage_fbuild_project.py. It never stages, installs, or downloads tools itself;
fbuild owns building/emulation and must already be on PATH. All child output and
per-test duration lines go to stderr, leaving --json stdout as one object.
"""

import _thread
import argparse
import ast
import asyncio
import json
import math
import os
import re
import shutil
import signal
import sys
import time
from dataclasses import asdict, dataclass
from fnmatch import fnmatchcase
from functools import lru_cache
from pathlib import Path
from typing import Any


if sys.version_info >= (3, 11):
    import tomllib
else:
    tomllib = None


# Note: This module is intentionally stdlib-only (verified by test_stdlib_only)
# so it runs under `uv run --no-project` with zero third-party packages; third-party
# runtime decorators such as typeguard.@typechecked are therefore omitted.
@dataclass
class Mapping:
    paths: list[str]
    gates: list[str]
    gap: str


@dataclass
class Unmapped:
    path: str
    platform: str
    reason: str


@dataclass
class Selection:
    required: list[str]
    unmapped: list[Unmapped]


@dataclass
class ExecResult:
    returncode: int
    stdout: bytes


@dataclass
class Result:
    gate: str
    status: str
    returncode: int | None
    duration_s: float


def _parse_emu_map_py310(text: str) -> dict[str, Any]:
    """Minimal stdlib-only fallback parser for ci/emu_map.toml on Python 3.10."""
    doc: dict[str, Any] = {}
    current: dict[str, Any] | None = None
    for raw_line in text.splitlines():
        line = raw_line.split("#", 1)[0].strip()
        if not line:
            continue
        if line == "[[platforms]]":
            platforms = doc.setdefault("platforms", [])
            if not isinstance(platforms, list):
                raise ValueError("ci/emu_map.toml platforms must be a list")
            current = {}
            platforms.append(current)
            continue
        if "=" not in line:
            raise ValueError(f"Unsupported TOML line in ci/emu_map.toml: {line}")
        key, val_str = (part.strip() for part in line.split("=", 1))
        try:
            value = ast.literal_eval(val_str)
        except (SyntaxError, ValueError) as exc:
            raise ValueError(f"Invalid TOML value for {key}: {val_str}") from exc
        if current is None:
            doc[key] = value
        else:
            current[key] = value
    return doc


def _load_toml(source_path: Path) -> dict[str, Any]:
    if tomllib is not None:
        with source_path.open("rb") as source:
            data = tomllib.load(source)
            return data if isinstance(data, dict) else {}
    return _parse_emu_map_py310(source_path.read_text(encoding="utf-8"))


def read_mapping(repo: Path) -> list[Mapping]:
    """Read the platform -> emulator-test map.

    It lives in `ci/emu_map.toml`, not in `[allow].platform-code`: ci-lint's
    schema types that field as a flat list of path globs (a classification of
    what counts as platform code), so a record shape there would fail precheck.
    """
    source_path = repo / "ci" / "emu_map.toml"
    if not source_path.is_file():
        raise ValueError("ci/emu_map.toml is missing")
    entries = _load_toml(source_path).get("platforms")
    if not isinstance(entries, list):
        raise ValueError("ci/emu_map.toml must declare a [[platforms]] array")
    mappings: list[Mapping] = []
    for entry in entries:
        if not isinstance(entry, dict):
            raise ValueError(
                "platform-code entries must be {paths, gates, gap?} records"
            )
        paths, gates, gap = (
            entry.get("paths"),
            entry.get("gates"),
            entry.get("gap", "no emulator"),
        )
        if (
            not isinstance(paths, list)
            or not paths
            or not all(isinstance(p, str) and p for p in paths)
        ):
            raise ValueError("platform-code.paths must be a nonempty list of globs")
        if not isinstance(gates, list) or not all(
            isinstance(g, str)
            and re.fullmatch(r"[\w-]+:[\w.-]+", g, flags=re.ASCII)
            and g.split(":")[1] not in (".", "..")
            for g in gates
        ):
            raise ValueError(
                "platform-code.gates must contain emulator:environment identifiers"
            )
        if not isinstance(gap, str):
            raise ValueError("platform-code.gap must be text")
        mappings.append(Mapping(paths, gates, gap))
    return mappings


def matches_path(path: str, pattern: str) -> bool:
    """Repository globs: * stays in one component; ** spans components."""
    parts, globs = path.split("/"), pattern.split("/")

    @lru_cache(maxsize=None)
    def match(i: int, j: int) -> bool:
        if j == len(globs):
            return i == len(parts)
        if globs[j] == "**":
            return match(i, j + 1) or (i < len(parts) and match(i + 1, j))
        return (
            i < len(parts) and fnmatchcase(parts[i], globs[j]) and match(i + 1, j + 1)
        )

    return match(0, 0)


PLATFORM_ROOT = "src/platforms/"


def select(changed: list[str], mappings: list[Mapping]) -> Selection:
    required: set[str] = set()
    unmapped: list[Unmapped] = []
    for path in changed:
        matches = [m for m in mappings if any(matches_path(path, p) for p in m.paths)]
        if not matches and not path.startswith(PLATFORM_ROOT):
            # Not platform code, so this gate has no opinion. Reporting it would
            # bury the real gaps (a platform path nobody mapped) in noise, and
            # noise is what teaches people to ignore the output.
            continue
        required.update(g for m in matches for g in m.gates)
        gaps = [m.gap for m in matches if not m.gates]
        if not matches or gaps:
            parts = path.split("/")
            platform = (
                parts[2] if len(parts) > 2 and parts[:2] == ["src", "platforms"] else ""
            )
            unmapped.append(
                Unmapped(path, platform, "; ".join(dict.fromkeys(gaps)) or "no mapping")
            )
    return Selection(required=sorted(required), unmapped=unmapped)


async def _kill_and_reap(child: asyncio.subprocess.Process) -> None:
    killpg = getattr(os, "killpg", None)
    sigkill = getattr(signal, "SIGKILL", None)
    if sys.platform != "win32" and killpg is not None and sigkill is not None:
        try:
            killpg(child.pid, sigkill)
        except ProcessLookupError:
            pass
    elif child.returncode is None:
        child.kill()
    await child.wait()


_GIT_REPO_ENV_VARS = frozenset(
    {
        "GIT_DIR",
        "GIT_WORK_TREE",
        "GIT_INDEX_FILE",
        "GIT_COMMON_DIR",
        "GIT_OBJECT_DIRECTORY",
        "GIT_ALTERNATE_OBJECT_DIRECTORIES",
        "GIT_PREFIX",
    }
)


async def execute(
    args: list[str], repo: Path, timeout: float, capture: bool
) -> ExecResult:
    """Drain git output; stream tests to stderr. Kill the process group on timeout/cancel/SIGTERM."""
    env: dict[str, str] | None = None
    if args and args[0] == "git":
        env = {k: v for k, v in os.environ.items() if k not in _GIT_REPO_ENV_VARS}
    child = await asyncio.create_subprocess_exec(
        *args,
        cwd=repo,
        env=env,
        start_new_session=os.name == "posix",
        stdout=asyncio.subprocess.PIPE if capture else sys.stderr,
        stderr=asyncio.subprocess.PIPE if capture else sys.stderr,
    )
    try:
        stdout, stderr = await asyncio.wait_for(child.communicate(), timeout)
    except KeyboardInterrupt:
        await _kill_and_reap(child)
        _thread.interrupt_main()
        raise
    # On Python 3.10 `asyncio.wait_for` raises `asyncio.TimeoutError`, which is a
    # distinct class from the builtin `TimeoutError` (they were unified in 3.11).
    # Catching only the builtin let the timeout escape as a traceback, which killed
    # the gate before `_kill_and_reap` ran and produced empty stdout for the caller.
    except (asyncio.TimeoutError, TimeoutError, asyncio.CancelledError):
        await _kill_and_reap(child)
        raise
    if capture and child.returncode:
        raise ValueError(
            (stderr or b"command failed").decode("utf-8", errors="replace").strip()
        )
    return ExecResult(returncode=child.returncode or 0, stdout=stdout or b"")


async def changed_paths(repo: Path, base: str, head: str) -> list[str]:
    refs: list[str] = []
    for ref in (base, head):
        res = await execute(
            ["git", "rev-parse", "--verify", "--end-of-options", ref + "^{commit}"],
            repo,
            10,
            True,
        )
        refs.append(res.stdout.decode().strip())
    res = await execute(
        [
            "git",
            "diff",
            "--no-ext-diff",
            "--no-renames",
            "--name-only",
            "-z",
            *refs,
            "--",
        ],
        repo,
        10,
        True,
    )
    return sorted({os.fsdecode(path) for path in res.stdout.split(b"\0") if path})


async def run_gates(
    repo: Path, gates: list[str], timeout: float, budget: float
) -> list[Result]:
    deadline = time.monotonic() + budget
    results: list[Result] = []
    fbuild_bin = shutil.which("fbuild") or "fbuild"
    for gate in gates:
        start = time.monotonic()
        remaining = deadline - start
        status, returncode = "budget_exhausted", None
        if remaining > 0:
            emulator, env = gate.split(":")
            effective_timeout = min(timeout, remaining)
            try:
                exec_res = await execute(
                    [
                        fbuild_bin,
                        "test-emu",
                        "--emulator",
                        emulator,
                        "-e",
                        env,
                        "--timeout",
                        str(math.ceil(timeout)),
                        str(repo / ".build" / "fbuild" / env),
                    ],
                    repo,
                    effective_timeout,
                    False,
                )
                returncode = exec_res.returncode
                status = "passed" if returncode == 0 else "failed"
            except KeyboardInterrupt:
                _thread.interrupt_main()
                raise
            # Same 3.10 split as above: the gate must report `timeout`, not crash.
            except (asyncio.TimeoutError, TimeoutError):
                status = "timeout"
            except OSError as error:
                status = "error"
                print(f"{gate}: {error}", file=sys.stderr)
        result = Result(gate, status, returncode, round(time.monotonic() - start, 3))
        results.append(result)
        print(f"{gate} {status} duration={result.duration_s:.3f}s", file=sys.stderr)
    return results


def bounded_seconds(value: str) -> float:
    seconds = float(value)
    if not math.isfinite(seconds) or not 0 < seconds <= 600:
        raise argparse.ArgumentTypeError(
            "must be greater than 0 and at most 600 seconds"
        )
    return seconds


async def main(argv: list[str] | None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument(
        "--repo", type=Path, default=Path(__file__).resolve().parents[1]
    )
    parser.add_argument("--base", default="origin/master")
    parser.add_argument("--head", default="HEAD")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="select only (default)")
    mode.add_argument("--run", action="store_true", help="execute selected gates")
    parser.add_argument(
        "--json", action="store_true", help="emit one v1 object on stdout"
    )
    parser.add_argument(
        "--timeout",
        type=bounded_seconds,
        default=300,
        help="per-test wall timeout (default: 300s)",
    )
    parser.add_argument(
        "--budget",
        type=bounded_seconds,
        default=600,
        help="total run budget, at most 600s",
    )
    args = parser.parse_args(argv)
    repo = args.repo.resolve()

    terminated = False
    loop = asyncio.get_running_loop()
    current_task = asyncio.current_task()
    if os.name == "posix" and current_task is not None:

        def _on_sigterm() -> None:
            nonlocal terminated
            terminated = True
            current_task.cancel()

        loop.add_signal_handler(signal.SIGTERM, _on_sigterm)

    try:
        mappings = read_mapping(repo)
        changed = await changed_paths(repo, args.base, args.head)
        selection = select(changed, mappings)
        for item in selection.unmapped:
            detail = f" ({item.platform}: {item.reason})" if item.platform else ""
            print(f"unmapped {item.path}{detail}", file=sys.stderr)
        results = (
            await run_gates(repo, selection.required, args.timeout, args.budget)
            if args.run
            else []
        )
    except KeyboardInterrupt:
        _thread.interrupt_main()
        return 130
    except asyncio.CancelledError:
        if terminated:
            return 143
        raise
    except (OSError, ValueError, TimeoutError) as error:
        print(f"emu_gate: {error}", file=sys.stderr)
        return 1
    finally:
        if os.name == "posix":
            loop.remove_signal_handler(signal.SIGTERM)

    if args.json:
        print(
            json.dumps(
                {
                    "v": 1,
                    "changed": changed,
                    "required": selection.required,
                    "unmapped": [asdict(item) for item in selection.unmapped],
                    "results": [asdict(result) for result in results],
                }
            )
        )
    else:
        for gate in selection.required:
            print(gate)
    if any(result.status != "passed" for result in results):
        return 1
    return 0 if selection.required else 3


if __name__ == "__main__":
    raise SystemExit(asyncio.run(main(None)))
