"""Lint: every Python invocation in a GitHub workflow must go through ``uv run``.

Bare ``python`` / ``python3`` in a workflow ``run:`` block bypasses the
project's pinned interpreter and dependencies (and tempts ``sys.path`` hacks
to make ``ci`` importable).  Use ``uv run python ...`` or
``uv run --no-project python -m ci.<module>`` instead.
"""

from __future__ import annotations

import re
import sys
from collections.abc import Iterator
from pathlib import Path
from typing import cast

import yaml


REPO_ROOT = Path(__file__).resolve().parents[2]
WORKFLOW_DIR = REPO_ROOT / ".github" / "workflows"

# A ``python``/``python3``/``python3.x`` word used as a command.
_BARE_PYTHON = re.compile(r"(?<![\w./=-])python(?:3(?:\.\d+)?)?(?![\w.-])")


def _iter_run_blocks(node: object) -> Iterator[str]:
    if isinstance(node, dict):
        for key, value in node.items():
            if key == "run" and isinstance(value, str):
                yield value
            else:
                yield from _iter_run_blocks(value)
    elif isinstance(node, list):
        for item in node:
            yield from _iter_run_blocks(item)


def find_violations(text: str) -> list[str]:
    """Return offending ``run:`` lines in one workflow document."""
    doc = cast(object, yaml.safe_load(text))
    bad: list[str] = []
    for block in _iter_run_blocks(doc):
        for line in block.splitlines():
            code = line.split("#", 1)[0]
            matches = list(_BARE_PYTHON.finditer(code))
            if not matches:
                continue
            # Every python occurrence on the line must sit behind `uv run`.
            if all("uv run" in code[: match.start()] for match in matches):
                continue
            bad.append(line.strip())
    return bad


def run() -> bool:
    failures: list[str] = []
    for path in sorted(WORKFLOW_DIR.glob("*.y*ml")):
        for line in find_violations(path.read_text(encoding="utf-8")):
            failures.append(f"{path.relative_to(REPO_ROOT)}: {line}")
    if failures:
        print("[workflow-uv-python] ERROR: bare python in workflow run blocks:")
        for failure in failures:
            print(f"  {failure}")
        print(
            "  Use `uv run python ...` (or `uv run --no-project python -m ci.<mod>`)."
        )
        return False
    print("✅ Workflow Python: every run-block invocation goes through uv run.")
    return True


if __name__ == "__main__":
    sys.exit(0 if run() else 1)
