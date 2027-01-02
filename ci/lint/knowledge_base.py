#!/usr/bin/env python3
"""Keep `docs/knowledge/` readable by its index.

Every markdown file there starts with flat `key: value` frontmatter between
`---` lines, holding a non-empty `type`, `title` and `description`. The concept
list in `index.md`, between the two marker lines, is generated from that
frontmatter, sorted by file name:

    uv run --no-sync python ci/lint/knowledge_base.py --fix

The frontmatter is one line per key, so no YAML parser is needed.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path


PROJECT_ROOT = Path(__file__).resolve().parent.parent.parent
KNOWLEDGE_DIR = PROJECT_ROOT / "docs" / "knowledge"
FIX_COMMAND = "uv run --no-sync python ci/lint/knowledge_base.py --fix"

REQUIRED_KEYS = ("type", "title", "description")
START = (
    "<!-- concepts: generated, `ci/lint/knowledge_base.py --fix` writes this list -->"
)
END = "<!-- /concepts -->"
_LIST_RE = re.compile(re.escape(START) + r"\n.*?" + re.escape(END), re.DOTALL)
_KEY_RE = re.compile(r"^([A-Za-z_][\w-]*):\s*(.*?)\s*$")


def frontmatter(text: str) -> dict[str, str] | None:
    """Return the frontmatter fields, or None when the block is missing."""
    lines = text.splitlines()
    if not lines or lines[0].strip() != "---":
        return None
    fields: dict[str, str] = {}
    for line in lines[1:]:
        if line.strip() == "---":
            return fields
        match = _KEY_RE.match(line)
        if match:
            fields[match.group(1)] = match.group(2)
    return None  # no closing ---


def _unquoted(value: str) -> str:
    if len(value) > 1 and value[0] == value[-1] and value[0] in "\"'":
        return value[1:-1]
    return value


def _is_cut_by_comment(value: str) -> bool:
    """YAML ends a plain value at ` #`, also when the value starts with `#`."""
    return value[:1] not in ("'", '"') and re.search(r"(^|\s)#", value) is not None


def _has_unreadable_quotes(value: str) -> bool:
    """A quoted value must be one plain quoted string: escapes are not decoded."""
    quote = value[:1]
    if quote not in ("'", '"'):
        return False
    inner = value[1:-1]
    closed = len(value) > 1 and value[-1] == quote
    return not closed or quote in inner or (quote == '"' and "\\" in inner)


def concept_list(bundle: Path) -> str:
    """Return the generated part of index.md, markers included."""
    lines = [START]
    for path in sorted(bundle.rglob("*.md")):
        rel = path.relative_to(bundle).as_posix()
        fields = frontmatter(path.read_text(encoding="utf-8"))
        if rel != "index.md" and fields:
            title = _unquoted(fields.get("title", ""))
            description = _unquoted(fields.get("description", ""))
            lines.append(f"- [{title}]({rel}): {description}")
    lines.append(END)
    return "\n".join(lines)


def _file_problems(bundle: Path) -> list[str]:
    found: list[str] = []
    if not (bundle / "index.md").is_file():
        found.append("index.md: missing")
    for path in sorted(bundle.rglob("*.md")):
        rel = path.relative_to(bundle).as_posix()
        fields = frontmatter(path.read_text(encoding="utf-8"))
        if fields is None:
            found.append(f"{rel}: no frontmatter (--- ... ---) at the top")
            continue
        for key in REQUIRED_KEYS:
            if not _unquoted(fields.get(key, "")):
                found.append(f"{rel}: frontmatter has no non-empty `{key}`")
        for key in REQUIRED_KEYS:
            if _is_cut_by_comment(fields.get(key, "")):
                found.append(f"{rel}: quote `{key}`: YAML ends a plain value at ` #`")
            if _has_unreadable_quotes(fields.get(key, "")):
                found.append(
                    f"{rel}: cannot read the quotes in `{key}`: use the other kind"
                    " of quote outside, and no escapes"
                )
    return found


def problems(bundle: Path = KNOWLEDGE_DIR) -> list[str]:
    """Return one line per problem, empty when the directory is sound."""
    found = _file_problems(bundle)
    if found:
        return found
    match = _LIST_RE.search((bundle / "index.md").read_text(encoding="utf-8"))
    if match is None:
        return [f"index.md: no concept list between the lines {START} and {END}"]
    if match.group(0) != concept_list(bundle):
        return [f"index.md: the concept list is out of date. Run `{FIX_COMMAND}`"]
    return []


def fix(bundle: Path = KNOWLEDGE_DIR) -> None:
    """Write the concept list when the files it comes from are sound."""
    if _file_problems(bundle):
        return
    index = bundle / "index.md"
    text = index.read_text(encoding="utf-8")
    updated = _LIST_RE.sub(lambda _: concept_list(bundle), text)
    if updated != text:
        index.write_text(updated, encoding="utf-8", newline="\n")


def run(bundle: Path = KNOWLEDGE_DIR) -> bool:
    """Return True when docs/knowledge/ is sound."""
    found = problems(bundle)
    for problem in found:
        print(f"[knowledge-base] ERROR: docs/knowledge/{problem}")
    if found:
        print("[knowledge-base] See docs/knowledge/index.md for the format.")
        return False
    print("✅ Knowledge base: docs/knowledge/ frontmatter and index are in sync.")
    return True


def main(argv: list[str] | None = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if args not in ([], ["--fix"]):
        print(f"usage: {FIX_COMMAND.removesuffix(' --fix')} [--fix]")
        return 2
    if args:
        fix()
    return 0 if run() else 1


if __name__ == "__main__":
    sys.exit(main())
