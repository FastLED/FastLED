from __future__ import annotations

import unittest

from ci.lint.workflow_uv_python import find_violations, run


def _wf(script: str) -> str:
    body = "\n".join("          " + line for line in script.splitlines())
    return f"jobs:\n  a:\n    steps:\n      - run: |\n{body}\n"


class TestWorkflowUvPython(unittest.TestCase):
    def test_bare_python_is_flagged(self) -> None:
        self.assertEqual(len(find_violations(_wf("python ci/x.py"))), 1)
        self.assertEqual(len(find_violations(_wf("if python3 ci/x.py; then :; fi"))), 1)
        self.assertEqual(len(find_violations(_wf('python -c "print(1)"'))), 1)

    def test_uv_run_is_allowed(self) -> None:
        self.assertEqual(find_violations(_wf("uv run python ci/x.py")), [])
        self.assertEqual(find_violations(_wf("uv run --no-project python -m ci.x")), [])

    def test_non_commands_are_ignored(self) -> None:
        self.assertEqual(find_violations(_wf("echo setup-python ok # python x")), [])
        self.assertEqual(find_violations(_wf("ls .venv/bin/python3")), [])

    def test_repository_workflows_are_clean(self) -> None:
        self.assertTrue(run())


if __name__ == "__main__":
    unittest.main()
