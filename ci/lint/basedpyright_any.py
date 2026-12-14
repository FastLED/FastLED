"""Ban untyped (``Any``) values in ci/ Python with basedpyright.

Raw dictionary access on parsed JSON (``payload["a"]["b"]``) and
``dict[str, Any]`` hide every typo from the type checker. basedpyright's
``reportAny`` and ``reportExplicitAny`` rules flag both, so new code must
parse into a dataclass or go through the typed helpers in
``ci/util/json_types.py``.

Amnesty, in order of preference:

1. Fix the code (dataclass, ``ci.util.json_types``, typed
   ``argparse.Namespace`` subclass, ``cast`` at a library boundary).
2. ``# pyright: ignore[reportAny]`` on the line, with a reason.
3. ``ci/basedpyright.baseline.json``: every violation that existed when the
   rule landed. Never add to it by hand; it only shrinks. After fixing
   baselined code, run ``bash lint`` and basedpyright drops the fixed
   entries itself.

The config is ``ci/basedpyright.json`` (basedpyright refuses a pyproject.toml
that also has the ``[tool.pyright]`` table the strict ``bash lint --strict``
check uses). It enables only these two rules. A full run takes about a
minute, so the result is cached by a hash of every checked file.
"""

from __future__ import annotations

import hashlib
from pathlib import Path

from running_process import RunningProcess


PROJECT_ROOT = Path(__file__).resolve().parent.parent.parent
CONFIG = PROJECT_ROOT / "ci" / "basedpyright.json"
BASELINE = PROJECT_ROOT / "ci" / "basedpyright.baseline.json"
CACHE = PROJECT_ROOT / ".build" / "lint_cache" / "basedpyright_any.sha256"
_SKIP_PARTS = {"__pycache__", "tmp", "wasm", "native"}


def _fingerprint() -> str:
    h = hashlib.sha256()
    for extra in (CONFIG, BASELINE):
        if extra.exists():
            h.update(extra.read_bytes())
    ci = PROJECT_ROOT / "ci"
    for path in sorted(ci.rglob("*.py")):
        rel = path.relative_to(ci)
        if _SKIP_PARTS.intersection(rel.parts[:1]) or "__pycache__" in rel.parts:
            continue
        h.update(str(rel).encode())
        h.update(path.read_bytes())
    return h.hexdigest()


def basedpyright_command(*extra: str) -> list[str]:
    return [
        "uv",
        "run",
        "basedpyright",
        "--threads",
        "--project",
        str(CONFIG),
        "--baselinefile",
        str(BASELINE),
        *extra,
    ]


def run(no_fingerprint: bool = False) -> bool:
    """Lint entry point: True when no un-amnestied Any remains in ci/."""
    digest = _fingerprint()
    if not no_fingerprint and CACHE.exists() and CACHE.read_text() == digest:
        print("⏭️  basedpyright (no Any) skipped (no changes)")
        return True
    print("Running basedpyright (no Any / untyped dict access in ci/)")
    result = RunningProcess.run(basedpyright_command(), capture_output=False)
    if result.returncode != 0:
        print(
            "❌ basedpyright found new Any values. Parse JSON into a dataclass or use "
            "ci/util/json_types.py; see ci/lint/basedpyright_any.py for amnesty."
        )
        return False
    # basedpyright rewrites the baseline when entries are fixed, which changes
    # the fingerprint; hash after the run so the next lint is a cache hit.
    CACHE.parent.mkdir(parents=True, exist_ok=True)
    CACHE.write_text(_fingerprint())
    print("✅ basedpyright (no Any) passed")
    return True
