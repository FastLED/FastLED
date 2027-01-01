"""Combined AST pass: run every AST matcher in ONE clang-query session per TU.

The two checks were independently dispatching clang-query child processes
per TU, so a 25-TU "all" scope spawned 50 clang-query processes (25 for
noexcept + 25 for array-param), each one re-parsing the same TU
independently. Parsing is the bulk of clang-query's wall time; running
both matchers against the same parsed AST halves the per-TU CPU work.

This module exposes a single ``find_combined_hits(scope)`` entry point
that returns ``CombinedHits``. The downstream
diff-against-baseline + result-shaping logic continues to live in
``check_noexcept.py`` and ``check_array_params.py`` - this file only
owns the shared dispatch. ``globals`` come from ``check_dynamic_init.py``.
"""

from __future__ import annotations

import os
import re
import sys
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field

from running_process import PIPE, CompletedProcess, RunningProcess

from ci.tools.check_array_params import (
    ArrayParamHit,
    _find_array_params_in_signature,
)
from ci.tools.check_array_params import (
    _read_source_signature as _array_read_source_signature,
)
from ci.tools.check_array_params import (
    _scope_tus as _array_scope_tus,
)
from ci.tools.check_associative import Access, build_matchers, parse_hits
from ci.tools.check_dynamic_init import (
    WARNING_FLAG,
    GlobalHit,
    build_global_matcher,
    merge_global_hits,
    parse_global_hits,
)
from ci.tools.check_noexcept import (
    NoexceptCheckError,
    NoexceptHit,
    _compiler_args,
    _find_clang_query,
    _raise_on_query_errors,
)
from ci.tools.check_noexcept import (
    _read_source_signature as _noexcept_read_source_signature,
)
from ci.tools.check_noexcept import (
    _scope_tus as _noexcept_scope_tus,
)
from ci.tools.check_noexcept import (
    _signature_is_exempt as _noexcept_signature_is_exempt,
)
from ci.util.paths import PROJECT_ROOT


# Distinct binding names so we can route a single output stream back to
# the right matcher. Output line looks like:
#   src/fl/foo.h:42:5: note: "noexcept_hit" binds here
_BIND_NOEXCEPT = "noexcept_hit"
_BIND_ARRAY_PARAM = "array_param_hit"

_COMBINED_OUTPUT_RE = re.compile(
    r"(src[\\/]\S+):(\d+):\d+: note: \"("
    + _BIND_NOEXCEPT
    + r"|"
    + _BIND_ARRAY_PARAM
    + r")\" binds here"
)


@dataclass(slots=True)
class CombinedHits:
    """Everything one shared clang-query pass found."""

    noexcept: list[NoexceptHit]
    array_param: list[ArrayParamHit]
    globals: list[GlobalHit]
    associative: set[Access] = field(default_factory=set)


def _build_combined_query(file_regex: str) -> str:
    """Build a clang-query script with every matcher in one session."""
    noexcept_matcher = (
        "match functionDecl("
        "unless(isNoThrow()), "
        "unless(isDeleted()), "
        "unless(isDefaulted()), "
        "unless(isImplicit()), "
        "unless(cxxDestructorDecl()), "
        "unless(cxxMethodDecl(ofClass(cxxRecordDecl(isLambda())))), "
        "unless(hasParent(linkageSpecDecl())), "
        f'isExpansionInFileMatching("{file_regex}"))'
        f'.bind("{_BIND_NOEXCEPT}")'
    )
    array_param_matcher = (
        "match functionDecl("
        "unless(isImplicit()), "
        "unless(cxxMethodDecl(ofClass(cxxRecordDecl(isLambda())))), "
        "unless(hasParent(linkageSpecDecl())), "
        "hasAnyParameter(parmVarDecl(hasType(pointerType()))), "
        f'isExpansionInFileMatching("{file_regex}"))'
        f'.bind("{_BIND_ARRAY_PARAM}")'
    )
    # `set output diag` so each match emits a "<bind> binds here" note we
    # can split on. All matchers run against the same parsed AST.
    return (
        f"set output diag\n{noexcept_matcher}\n{array_param_matcher}\n"
        f"{build_global_matcher(file_regex)}\n{build_matchers(file_regex)}"
    )


def _run_combined_clang_query(
    clang_query: list[str], tu: str, file_regex: str
) -> CombinedHits:
    """Run a single clang-query session and route hits by binding name."""
    result: CompletedProcess[str] = RunningProcess.run(
        [*clang_query, tu, "--", *_compiler_args(), WARNING_FLAG],
        input=_build_combined_query(file_regex),
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        cwd=str(PROJECT_ROOT),
        timeout=300,
        encoding="utf-8",
        errors="replace",
    )
    output = result.stdout + "\n" + result.stderr
    _raise_on_query_errors(result.returncode, output)

    noexcept_hits: list[NoexceptHit] = []
    array_param_hits: list[ArrayParamHit] = []
    noexcept_seen: set[tuple[str, int]] = set()
    array_seen: set[tuple[str, int]] = set()

    for match in _COMBINED_OUTPUT_RE.finditer(output):
        filepath = match.group(1).replace("\\", "/")
        line_num = int(match.group(2))
        bind = match.group(3)
        key = (filepath, line_num)
        if bind == _BIND_NOEXCEPT:
            if key in noexcept_seen:
                continue
            noexcept_seen.add(key)
            line_text, signature = _noexcept_read_source_signature(filepath, line_num)
            if _noexcept_signature_is_exempt(signature):
                continue
            noexcept_hits.append(
                NoexceptHit(
                    path=filepath,
                    line=line_num,
                    line_text=line_text,
                    signature=signature,
                )
            )
        else:  # array_param_hit
            if key in array_seen:
                continue
            array_seen.add(key)
            line_text, signature = _array_read_source_signature(filepath, line_num)
            # Re-uses the authoritative filter from check_array_params.py:
            # parses the parameter list properly, handles extern "C",
            # macro-invocation, suppression comments, IRAM tagging. Empty
            # tuple means "no actionable findings" - drop the hit.
            findings = _find_array_params_in_signature(signature)
            if not findings:
                continue
            array_param_hits.append(
                ArrayParamHit(
                    path=filepath,
                    line=line_num,
                    line_text=line_text,
                    signature=signature,
                    findings=findings,
                )
            )

    return CombinedHits(
        noexcept=noexcept_hits,
        array_param=array_param_hits,
        globals=parse_global_hits(output, PROJECT_ROOT),
        associative=parse_hits(output, PROJECT_ROOT),
    )


def find_combined_hits(
    scope: str = "all",
) -> CombinedHits:
    """Run the AST matchers per TU in a single clang-query session each.

    Callers still do their own
    diff_against_baseline + downstream shaping.
    """
    clang_query = _find_clang_query()
    if not clang_query:
        raise NoexceptCheckError(
            "clang-query not found. Install LLVM or the clang-tool-chain package."
        )

    # Both modules expose _scope_tus; either resolves the same set today.
    # Use noexcept's since it's the authoritative TU enumerator.
    tus = _noexcept_scope_tus(scope)
    # Sanity-check that the array-param resolver agrees - they should be
    # identical lists, but skew here would silently drop array-param
    # coverage on TUs the noexcept enumerator missed (and vice versa).
    if [t for t, _ in tus] != [t for t, _ in _array_scope_tus(scope)]:
        print(
            "warning: noexcept and array-param TU enumerators disagree; "
            "falling back to noexcept's list",
            file=sys.stderr,
        )

    for tu, _ in tus:
        if not (PROJECT_ROOT / tu).exists():
            raise NoexceptCheckError(f"translation unit not found: {tu}")

    if len(tus) == 1:
        tu, file_regex = tus[0]
        return _run_combined_clang_query(clang_query, tu, file_regex)

    max_workers = max(len(tus), os.cpu_count() or len(tus))
    all_noexcept: list[NoexceptHit] = []
    all_array_param: list[ArrayParamHit] = []
    all_globals: list[GlobalHit] = []
    accesses: set[Access] = set()
    with ThreadPoolExecutor(max_workers=max_workers) as pool:
        futures = [
            pool.submit(_run_combined_clang_query, clang_query, tu, file_regex)
            for tu, file_regex in tus
        ]
        for future in futures:
            hits = future.result()
            all_noexcept.extend(hits.noexcept)
            all_array_param.extend(hits.array_param)
            all_globals.extend(hits.globals)
            accesses.update(hits.associative)
    # Public headers can be parsed through several canonical routers. Baseline
    # multiplicity represents physical declarations, not how many TUs see them.
    return CombinedHits(
        noexcept=list({(hit.path, hit.line): hit for hit in all_noexcept}.values()),
        array_param=list(
            {(hit.path, hit.line): hit for hit in all_array_param}.values()
        ),
        globals=merge_global_hits(all_globals),
        associative=accesses,
    )
