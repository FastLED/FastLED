"""Find namespace-scope objects that need code at startup (FastLED #5785).

Such an object adds an `.init_array` entry, which keeps its constructor and
storage in the firmware even when nothing uses it. Constant-initialized data
has no such entry, so `--gc-sections` already drops it.

Clang decides which is which: `-Wglobal-constructors` warns for every
namespace-scope object with a dynamic initializer or a non-trivial destructor.
`check_ast_combined.py` adds that flag to the clang-query pass it already runs,
so no extra parse is needed.

Limit: that pass parses the host (stub) build. Code that only a chip build
compiles is never seen, and is reported neither as dynamic nor as constant.
"""

from __future__ import annotations

import posixpath
import re
from dataclasses import dataclass
from pathlib import Path


BIND_GLOBAL = "global_var"
WARNING_FLAG = "-Wglobal-constructors"

_SEEN_RE = re.compile(r"(src[\\/]\S+):(\d+):\d+: note: \"" + BIND_GLOBAL + r"\" binds")
_DYNAMIC_RE = re.compile(
    r"(src[\\/]\S+):(\d+):\d+: warning: .*\[" + WARNING_FLAG + r"\]"
)
# The opt-outs SingletonElisionChecker honors (singleton_elision.rs).
_MARKERS = (
    "[[gnu::used]]",
    "__attribute__((used))",
    "FL_KEEP",
    "FL_LINT_ALLOW_GLOBAL",
)
# A line that only starts a declaration: attributes and specifiers, no name.
_PREFIX_RE = re.compile(
    r"(?:(?:\[\[[^\]]*\]\]|__attribute__\s*\(\([^()]*\)\)|FL_KEEP\w*\b"
    r"|(?:static|inline|extern|const|constinit|volatile|thread_local)\b)\s*)+"
    r"(?://.*)?"
)
_FILE_MARKER = "FL_LINT_ALLOW_GLOBAL_FILE"
_FILE_MARKER_LINES = 15


@dataclass(frozen=True)
class GlobalHit:
    """One namespace-scope variable definition that the host build compiled."""

    path: str
    line: int
    line_text: str
    dynamic: bool


def build_global_matcher(file_regex: str) -> str:
    """Match every namespace-scope definition, whatever its initializer."""
    return (
        "match varDecl(isDefinition(), "
        "hasDeclContext(anyOf(translationUnitDecl(), namespaceDecl(), "
        "linkageSpecDecl())), "
        f'isExpansionInFileMatching("{file_regex}"))'
        f'.bind("{BIND_GLOBAL}")'
    )


def _locations(pattern: re.Pattern[str], output: str) -> set[tuple[str, int]]:
    return {
        (posixpath.normpath(match.group(1).replace("\\", "/")), int(match.group(2)))
        for match in pattern.finditer(output)
    }


def _is_exempt(lines: list[str], line_num: int) -> bool:
    if any(_FILE_MARKER in line for line in lines[:_FILE_MARKER_LINES]):
        return True
    if any(marker in lines[line_num - 1] for marker in _MARKERS):
        return True
    # Clang reports the line with the name. Attributes and specifiers may come
    # before it, and a marker comment may come before those.
    for line in reversed(lines[: line_num - 1]):
        code = line.strip()
        is_comment = code.startswith(("//", "/*"))
        if not is_comment and not _PREFIX_RE.fullmatch(code):
            return False
        if any(marker in code for marker in _MARKERS):
            return True
        if is_comment:
            return False
    return False


def _is_silenced(lines: list[str], line_num: int) -> bool:
    """True when the source turned the warning off at this line."""
    closed = 0  # PUSH/POP pairs already closed before this line
    for line in reversed(lines[: line_num - 1]):
        code = line.strip()
        if code.startswith("FL_DISABLE_WARNING_POP"):
            closed += 1
        elif code.startswith("FL_DISABLE_WARNING_PUSH"):
            closed = max(0, closed - 1)
        elif closed == 0 and code.startswith("FL_DISABLE_WARNING_GLOBAL_CONSTRUCTORS"):
            return True
    return False


def parse_global_hits(output: str, project_root: Path) -> list[GlobalHit]:
    """Turn clang-query output into hits; opted-out declarations are left out."""
    dynamic = _locations(_DYNAMIC_RE, output)
    hits: list[GlobalHit] = []
    for path, line_num in sorted(dynamic | _locations(_SEEN_RE, output)):
        if path.startswith("src/third_party/"):
            continue
        lines = (
            (project_root / path)
            .read_text(encoding="utf-8", errors="replace")
            .splitlines()
        )
        if _is_exempt(lines, line_num):
            continue
        is_dynamic = (path, line_num) in dynamic
        # Silence proves constant initialization only where Clang could speak:
        # not where the source disabled the warning, and not for a variable
        # template, which is judged only once instantiated.
        if not is_dynamic and (
            _is_silenced(lines, line_num)
            or "template" in "".join(lines[max(0, line_num - 2) : line_num])
        ):
            continue
        hits.append(
            GlobalHit(
                path=path,
                line=line_num,
                line_text=lines[line_num - 1].strip(),
                dynamic=is_dynamic,
            )
        )
    return hits


def merge_global_hits(hits: list[GlobalHit]) -> list[GlobalHit]:
    """Keep one hit per declaration; dynamic in any translation unit wins."""
    merged: dict[tuple[str, int], GlobalHit] = {}
    for hit in hits:
        key = (hit.path, hit.line)
        if key not in merged or hit.dynamic:
            merged[key] = hit
    return list(merged.values())
