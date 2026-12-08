"""The GitHub-project scripts must need nothing but the standard library.

`project_automation.yml` and `project_drift_sync.yml` install no packages.
When the repo banned stdlib `subprocess`, both scripts were moved onto
`running_process`, a package those jobs do not have, and each died on import
with `ModuleNotFoundError` -- `github_project_sync.py` until #4418,
`github_project_drift_sync.py` after it, failing every nightly run. Adding a
package install to these secret-bearing jobs is the wrong trade, so the
scripts talk to the GitHub API with `urllib`.

Since #5519 the workflows invoke them as
`uv run --no-project python -m ci.<script>` from the repo root, so the in-repo
`ci` package (e.g. `ci.util.global_interrupt_handler`) is importable without
installing anything. That is the only extra allowance: this test walks imports
transitively and fails if any import -- in the script or in the in-repo modules
it pulls in -- resolves to neither the standard library nor a file in this
repo.

This pins that, so a regression fails here, on every pull request, instead of
in a scheduled job nobody watches.
"""

from __future__ import annotations

import ast
import sys
import unittest
from pathlib import Path


CI_DIR = Path(__file__).resolve().parent.parent
REPO_ROOT = CI_DIR.parent

# Scripts run by a workflow that installs no packages.
BARE_PYTHON_SCRIPTS = (
    CI_DIR / "github_project_sync.py",
    CI_DIR / "github_project_drift_sync.py",
)


def stdlib_names() -> set[str]:
    return set(sys.stdlib_module_names) | {"__future__"}


def module_imports(path: Path) -> set[str]:
    """Dotted absolute module names imported by `path`."""
    tree = ast.parse(path.read_text(encoding="utf-8"), filename=str(path))
    names: set[str] = set()
    for node in ast.walk(tree):
        if isinstance(node, ast.Import):
            names.update(alias.name for alias in node.names)
        elif isinstance(node, ast.ImportFrom) and node.level == 0 and node.module:
            names.add(node.module)
    return names


def repo_module_file(dotted: str) -> Path | None:
    """Resolve `dotted` to a module/package file checked into this repo."""
    parts = dotted.split(".")
    while parts:
        base = REPO_ROOT.joinpath(*parts)
        for candidate in (base.with_suffix(".py"), base / "__init__.py"):
            if candidate.is_file():
                return candidate
        parts.pop()
    return None


def unresolvable_imports(script: Path) -> list[str]:
    """Imports that would need a package install, transitively."""
    stdlib = stdlib_names()
    seen = {script.resolve()}
    queue = [script]
    missing: set[str] = set()
    while queue:
        for name in module_imports(queue.pop()):
            if name.split(".")[0] in stdlib:
                continue
            module_file = repo_module_file(name)
            if module_file is None:
                missing.add(name)
            elif module_file.resolve() not in seen:
                seen.add(module_file.resolve())
                queue.append(module_file)
    return sorted(missing)


class ProjectScriptsStdlibOnlyTest(unittest.TestCase):
    def test_imports_are_stdlib_only(self: ProjectScriptsStdlibOnlyTest) -> None:
        for script in BARE_PYTHON_SCRIPTS:
            with self.subTest(script=script.name):
                unresolved = unresolvable_imports(script)
                self.assertEqual(
                    unresolved,
                    [],
                    f"{script.name} runs under a bare `uv run --no-project` "
                    f"with no packages installed, but needs {unresolved}",
                )


if __name__ == "__main__":
    unittest.main()
