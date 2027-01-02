"""Skip a CI check whose inputs have not changed since it last passed on master.

    uv run --no-sync python -m ci.ci_skip plan rust_lint_tests js_lint
    uv run --no-sync python -m ci.ci_skip passed js_lint
    uv run --no-sync python -m ci.ci_skip complete rust_lint_tests js_lint

`plan` writes `<check>=run` or `<check>=skip` to $GITHUB_OUTPUT and lists the
reasons in the log and the job summary. `passed` records a real pass. A pass is
a zccache fingerprint of every input file, stored under a name that covers
everything that is not a file: see `context`. `complete` tells whether a run
that starts now would skip all of these checks.

Rules:
- When in doubt, run. A missing or damaged record, an input pattern that matches
  nothing and any error all mean `run`. Workflow steps therefore test for
  `!= 'skip'`, so a plan step that dies runs everything too.
- Only a push to master may save records (`template_unit_test.yml`). A pull
  request can read them and cannot write any that master or the queue would read.
- `workflow_dispatch`, schedules and the full suite never skip.
"""

import argparse
import hashlib
import json
import os
import platform
import sys
import time
from dataclasses import dataclass
from datetime import datetime, timezone
from importlib import metadata
from pathlib import Path
from typing import cast

from running_process import TimeoutExpired

from ci import native_inputs
from ci.fingerprint.core import _find_zccache_fp, _run_fp_command
from ci.util.json_types import (
    JsonValue,
    as_object,
    get_object,
    get_str,
    get_str_list,
)


PROJECT_ROOT = Path(__file__).resolve().parent.parent
RECORDS = Path(".cache/ci-passes")
# Holds the UTC day on which the merge queue had a pass of every check. Not one
# of the records, so that no later run finds an old one among them.
COMPLETE = Path(".cache/ci-passes-complete")

# Events that may reuse an earlier pass. Everything else runs in full.
SKIPPING_EVENTS = frozenset({"pull_request", "merge_group", "push"})

# These decide what every check does, so each check depends on them.
SHARED_INPUTS = (
    ".github/workflows/template_unit_test.yml",
    "ci/ci_skip.py",
    "ci/native_inputs.py",
    "ci/fingerprint/**/*.py",
    "pyproject.toml",
)


@dataclass(frozen=True, slots=True)
class Check:
    """Files a check reads. Every pattern must match at least one file."""

    include: tuple[str, ...]
    exclude: tuple[str, ...] = ()
    # Also compare the files that the build read (ci/native_inputs.py).
    native: bool = False
    # Uses tools whose version nothing here knows, so a pass expires daily.
    floating_tools: bool = True


CHECKS = {
    # The linter's own tests. Most use inline snippets; the files under src/ and
    # tests/ are the ones they read.
    #
    # Exception: its three `real_tree` tests also scan all of src/, and a change
    # in src/ alone does not make them run. That is safe only while the step
    # "C++ lint (Rust path)" runs `bash lint --cpp` in the same job every time:
    # it applies the same three rules to src/. test_ci_skip.py checks that. To
    # remove that step or make it skippable, first add "src/**" here.
    "rust_lint_tests": Check(
        (
            "ci/lint_cpp_rs/**",
            "rust-toolchain.toml",
            "src/fl/fs/sd/fs_sdcard_arduino.cpp.hpp",
            "src/fl/stl/cstring.h",
            "src/fl/stl/malloc.cpp.hpp",
            "src/platforms/esp/32/interrupts/riscv.cpp.hpp",
            "tests/unit/fl/stl/adl_barrier.cpp",
        ),
        ("ci/lint_cpp_rs/target/**",),
        floating_tools=False,  # rust-toolchain.toml names the exact version.
    ),
    "js_lint": Check(
        (
            "src/platforms/wasm/compiler/**",
            "src/platforms/wasm/compiler/.eslintrc.cjs",
            "ci/docker_utils/avr8js/**",
            "ci/lint-js-fast",
            # Everything `bash lint` imports; a test compares it with the list.
            "ci/*.py",
            "ci/lint/**/*.py",
            "ci/lint_meson/**/*.py",
            "ci/util/**/*.py",
            "lint",
        ),
        ("**/node_modules/**", "**/dist/**"),
    ),
    # C++ smoke tests, the example gate and their Windows build.
    "native_tests": Check(native_inputs.RULES, ("**/__pycache__/**",), native=True),
    # The Windows step also parses sources that no target compiles.
    "windows_sources": Check(
        (
            "src/**/*.h",
            "src/**/*.hpp",
            "src/**/*.cpp",
            "ci/cross_build.py",
            "ci/lint_cpp/**",
            "ci/tools/*.py",
            "ci/tools/_*_tu.cpp",
            "ci/tools/*_baseline.txt",
            "ci/meson/**",
            "ci/util/**/*.py",
        ),
        ("**/__pycache__/**",),
    ),
}


def context(name: str) -> str:
    """Digest of the inputs that are not repository files.

    The operating system, the interpreter and the version of every installed
    package. That covers clang, soldr and zccache, and it matters because
    uv.lock is not committed: the same tree can get newer tools tomorrow.

    The npm tools and soldr's C++ toolchains can change too, and asking for
    their versions means installing them. The date stands in for them: a pass is
    good for the UTC day it was recorded on, so a new release goes unseen for a
    day at most.
    """
    packages = sorted(
        f"{dist.name}=={dist.version}" for dist in metadata.distributions()
    )
    release = Path("/etc/os-release")
    facts = [
        name,
        platform.system(),
        platform.machine(),
        platform.python_version(),
        release.read_text(encoding="utf-8") if release.exists() else "",
        *packages,
    ]
    if CHECKS[name].floating_tools:
        facts.append(_today())
    if CHECKS[name].native:
        facts += native_inputs.machine()
    return hashlib.sha256("\0".join(facts).encode("utf-8")).hexdigest()[:20]


# How often to ask zccache-fp, and how much longer to wait each time. On a busy
# host its directory walk can end early, which it reports as an error
# (forge-ci/zccache#2620). Nothing is recorded after such a check.
CHECK_ATTEMPTS = 5
RETRY_PAUSE_SECONDS = 1.0


class Record:
    """One check's last pass, as a file that CI can carry between machines.

    This calls the standalone `zccache-fp`. `HashFingerprintCache` asks the
    zccache daemon first, which answers from its own memory: a record it never
    wrote, or one damaged on disk, would still count as a pass.
    """

    def __init__(self, name: str, records: Path) -> None:
        self.file: Path = records / f"{name}-{context(name)}.json"
        self.inputs: Path = self.file.with_suffix(".inputs")

    def _run(self, *args: str) -> int:
        self.file.parent.mkdir(parents=True, exist_ok=True)
        command = [_find_zccache_fp(), "--cache-file", str(self.file), *args]
        return _run_fp_command(command, check=False, timeout=60.0).returncode

    def _forget_times(self) -> None:
        """Make zccache-fp hash the files.

        It trusts a record without reading any file when the file count is the
        same and no file is newer. A rename changes neither, and file times say
        nothing about a record from another machine.
        """
        if not self.file.exists():
            return
        try:
            data = as_object(cast(JsonValue, json.loads(self.file.read_text("utf-8"))))
        except ValueError:
            return  # Damaged: zccache-fp reports it as changed.
        data["max_source_mtime_ns"] = 0
        self.file.write_text(json.dumps(data), encoding="utf-8")

    def unchanged(self, root: Path, include: list[str], exclude: list[str]) -> bool:
        """Compare with the last pass, and remember today's inputs for `passed`."""
        self._forget_times()
        args = ["--cache-type", "hash", "check", "--root", str(root)]
        for pattern in include:
            args += ["--include", pattern]
        for pattern in exclude:
            args += ["--exclude", pattern]
        # 0 is "changed", 1 is "unchanged", anything else is an error.
        code = self._run(*args)
        for attempt in range(1, CHECK_ATTEMPTS):
            if code in (0, 1):
                break
            print(f"zccache-fp check failed (exit {code}), asking again")
            time.sleep(attempt * RETRY_PAUSE_SECONDS)
            code = self._run(*args)
        return code == 1

    def passed(self) -> bool:
        """Store the inputs `unchanged` saw. False when it never looked."""
        return self._run("mark-success") == 0

    def native_files(self, root: Path) -> tuple[list[str], str]:
        """Files the last native build read, or why they cannot be compared."""
        if not self.inputs.exists():
            return [], "no pass is recorded for these tools and this machine"
        text = self.inputs.read_text(encoding="utf-8")
        data = as_object(cast(JsonValue, json.loads(text)))
        if get_str(data, "names") != native_inputs.names_digest(root):
            return [], "a source file was added, deleted or renamed"
        system = {k: str(v) for k, v in get_object(data, "system").items()}
        files = get_str_list(data, "files")
        if not system or not files:  # Every build reads some of both.
            return [], "the record is incomplete"
        changed = native_inputs.changed_system_file(system)
        if changed is not None:
            return [], f"{changed} changed"
        # A new package can take the place of a module that is still there.
        if not native_inputs.python_files(root) <= set(files):
            return [], "the build scripts import another file"
        return files, ""

    def native_passed(self, root: Path, check: Check) -> bool:
        """Record what the finished native build read."""
        self.file.unlink(missing_ok=True)
        self.inputs.unlink(missing_ok=True)
        found = native_inputs.collect(root)
        include = [*check.include, *SHARED_INPUTS, *found.files]
        self.unchanged(root, include, [*check.exclude])
        if not self.passed():
            return False
        data = {
            "files": found.files,
            "names": native_inputs.names_digest(root),
            "system": found.system,
        }
        self.inputs.write_text(json.dumps(data), encoding="utf-8")
        return True


def _unmatched(check: Check, root: Path) -> str | None:
    """The first pattern that names no file, or None."""
    for pattern in check.include:
        if not any(path.is_file() for path in _expand(pattern, root)):
            return pattern
    return None


def _expand(pattern: str, root: Path) -> list[Path]:
    # pathlib's trailing `**` matches directories only.
    glob = f"{pattern}/*" if pattern.endswith("**") else pattern
    return list(root.glob(glob))


def decide(
    name: str, *, root: Path, records: Path, event: str, full: bool
) -> tuple[bool, str]:
    """Return (skip, reason) for one check."""
    if full:
        return False, "the full suite never skips"
    if event not in SKIPPING_EVENTS:
        return False, f"{event or 'a local run'} never skips"
    check = CHECKS[name]
    missing = _unmatched(check, root)
    if missing is not None:
        return False, f"no file matches the input {missing!r}"
    record = Record(name, records)
    known = record.file.exists()
    files: list[str] = []
    if check.native:
        files, problem = record.native_files(root)
        if problem:
            return False, problem
    unchanged = record.unchanged(
        root, [*check.include, *SHARED_INPUTS, *files], [*check.exclude]
    )
    if not known:
        return False, "no pass is recorded for these tools"
    if not unchanged:
        return False, "an input changed since the last pass on master"
    return True, "no input changed since it passed on master"


def plan(names: list[str], *, root: Path, records: Path, full: bool) -> dict[str, str]:
    event = os.environ.get("GITHUB_EVENT_NAME", "")
    verdicts: dict[str, str] = {}
    lines: list[str] = []
    for name in names:
        try:
            skip, reason = decide(
                name, root=root, records=records, event=event, full=full
            )
        except (OSError, RuntimeError, ValueError, TimeoutExpired) as exc:
            skip, reason = False, f"could not tell: {exc}"
        verdicts[name] = "skip" if skip else "run"
        lines.append(f"- `{name}`: {verdicts[name]} ({reason})")
    text = "\n".join(lines)
    print(text)
    _append("GITHUB_OUTPUT", "\n".join(f"{k}={v}" for k, v in verdicts.items()))
    _append("GITHUB_STEP_SUMMARY", f"### Checks with unchanged inputs\n\n{text}")
    return verdicts


def complete(names: list[str], *, root: Path, records: Path, marker: Path) -> bool:
    """Write today's date to `marker` if a run that starts now would skip `names`."""
    marker.unlink(missing_ok=True)
    today = _today()
    event = os.environ.get("GITHUB_EVENT_NAME", "")
    for name in names:
        skip, reason = decide(name, root=root, records=records, event=event, full=False)
        if not skip:
            print(f"{name}: {reason}")
            return False
    marker.write_text(f"{today}\n", encoding="utf-8")
    return True


def _today() -> str:
    """The UTC day."""
    return datetime.now(timezone.utc).date().isoformat()


def _append(variable: str, text: str) -> None:
    target = os.environ.get(variable)
    if target:
        with open(target, "a", encoding="utf-8") as stream:
            stream.write(f"{text}\n")


class Args(argparse.Namespace):
    command: str = ""
    checks: list[str] = []
    full: str = "false"


def main() -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("command", choices=("plan", "passed", "complete"))
    parser.add_argument("checks", nargs="+", choices=tuple(CHECKS))
    parser.add_argument("--full", choices=("true", "false"), default="false")
    args = parser.parse_args(namespace=Args())
    records = PROJECT_ROOT / RECORDS
    if args.command == "plan":
        plan(args.checks, root=PROJECT_ROOT, records=records, full=args.full == "true")
        return 0
    if args.command == "complete":
        marker = PROJECT_ROOT / COMPLETE
        done = complete(args.checks, root=PROJECT_ROOT, records=records, marker=marker)
        print(f"Records are {'complete' if done else 'incomplete'}")
        return 0
    for name in args.checks:
        # The check has passed; a record that cannot be written must not fail it.
        try:
            record, check = Record(name, records), CHECKS[name]
            if check.native:
                saved = record.native_passed(PROJECT_ROOT, check)
            else:
                saved = record.passed()
        except (OSError, RuntimeError, ValueError, TimeoutExpired) as exc:
            print(f"{name}: pass not recorded: {exc}")
            continue
        # A run that never skips has not looked at the inputs.
        print(f"{name}: {'pass recorded' if saved else 'pass not recorded'}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
