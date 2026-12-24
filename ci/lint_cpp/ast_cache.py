"""Cache for the clang-query AST passes, backed by the zccache daemon.

`check_noexcept` and `check_array_params` re-parse the source tree on every
clang-query run, which costs 10-17 seconds even when nothing changed. Their
result depends only on the sources, the translation units that include them,
the tool's own Python, the baseline, and the clang-query version and arguments,
so `zccache.exec_cached` stores the violations keyed
on the content of those inputs.
"""

from __future__ import annotations

import json
import sys
from pathlib import Path
from typing import Callable, Iterable

from zccache import ZcCacheClient, exec_cached

from ci.util.check_files import CheckerResults
from ci.util.json_types import as_object, get_str, load_json
from ci.util.paths import PROJECT_ROOT


# Source file extensions that affect clang-query AST output.
_TRACKED_EXTENSIONS = (".h", ".hpp", ".cpp", ".cc", ".cxx")

# Bump when the serialized payload changes shape.
_SCHEMA = "v1"


def _iter_source_files() -> Iterable[Path]:
    """Every C/C++ file under src/, whatever scope the check covers.

    clang-query parses each TU's transitive includes, so a header outside the
    checked scope can still change the result.
    """
    for path in (PROJECT_ROOT / "src").rglob("*"):
        if path.name.lower().endswith(_TRACKED_EXTENSIONS) and path.is_file():
            yield path


def _iter_translation_units() -> Iterable[Path]:
    """The checked-in TUs that pull src/ headers into clang-query."""
    return (PROJECT_ROOT / "ci" / "tools").glob("_*_tu.cpp")


def _serialize_results(results: CheckerResults) -> bytes:
    payload = [
        {
            "path": file_path,
            "line": int(violation.line_number),
            "message": str(violation.content),
        }
        for file_path, file_violations in results.violations.items()
        for violation in file_violations.violations
    ]
    return json.dumps(payload, separators=(",", ":")).encode("utf-8")


def _deserialize_results(data: bytes) -> CheckerResults | None:
    """Rebuild the results, or None if the cached bytes are not ours."""
    payload = load_json(data.decode("utf-8", errors="replace"))
    if not isinstance(payload, list):
        return None
    results = CheckerResults()
    for item in payload:
        entry = as_object(item)
        path, line = get_str(entry, "path"), entry.get("line")
        if not path or not isinstance(line, int):
            return None
        results.add_violation(path, line, get_str(entry, "message"))
    return results


def cached_ast_check(
    name: str,
    scope: str,
    tool_identity: str,
    tool_sources: list[Path],
    baseline_path: Path | None,
    runner: Callable[[], CheckerResults],
) -> CheckerResults:
    """Return cached results for unchanged inputs, else run and cache.

    Violations are cached like clean results. An exception from `runner` is
    never cached and always propagates. If the daemon is unavailable the check
    still runs, uncached, with a warning: losing the cache must neither skip
    nor fail a required check.
    """
    inputs = [*_iter_source_files(), *_iter_translation_units(), *tool_sources]
    if baseline_path is not None and baseline_path.is_file():
        inputs.append(baseline_path)

    started = False
    fresh: CheckerResults | None = None

    def run() -> bytes:
        nonlocal started, fresh
        started = True
        fresh = runner()
        return _serialize_results(fresh)

    try:
        ZcCacheClient().start()
        data = exec_cached(
            name=name,
            input_files=sorted(inputs),
            input_env={},
            extra_key="\0".join((_SCHEMA, scope, tool_identity)).encode("utf-8"),
            runner=run,
        )
    except RuntimeError as exc:
        # The binding raises RuntimeError for daemon failures, and so do the
        # checks themselves. Only the former may be downgraded to a warning.
        if started and fresh is None:
            raise
        print(f"warning: {name} ran without the AST cache: {exc}", file=sys.stderr)
        return fresh if fresh is not None else runner()

    if fresh is not None:
        return fresh
    cached = _deserialize_results(data)
    if cached is None:
        print(
            f"warning: cached {name} result is unreadable, re-running", file=sys.stderr
        )
        return runner()
    return cached
