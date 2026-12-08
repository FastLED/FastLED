"""Dependency-free integration tests for the hook/CI emulator selector."""

import _thread
import ast
import asyncio
import json
import os
import shutil
import signal
import sys
import tempfile
import unittest
from pathlib import Path
from typing import NamedTuple


SCRIPT = Path(__file__).resolve().parents[1] / "emu_gate.py"
MAPPING = """version = 1

[[platforms]]
paths = ["src/platforms/widget/**", "src/platforms/shared/**"]
gates = ["sim:board"]
gap = ""

[[platforms]]
paths = ["src/platforms/shared/**"]
gates = ["sim:other", "sim:board"]
gap = ""

[[platforms]]
paths = ["src/platforms/gap/**"]
gates = []
gap = "no emulator"
"""


class CommandResult(NamedTuple):
    code: int
    stdout: str
    stderr: str


def import_sites(path: Path) -> list[tuple[str, int, bool]]:
    """`(top-level module, lineno, behind a sys.version_info guard)` per import."""

    class _Visit(ast.NodeVisitor):
        def __init__(self) -> None:
            self.guard_depth = 0
            self.sites: list[tuple[str, int, bool]] = []

        def visit_If(self, node: ast.If) -> None:
            # Only the version-gated body is guarded; the `else` branch is the
            # fallback path and must stand on its own.
            guarded = "sys.version_info" in ast.unparse(node.test)
            self.guard_depth += 1 if guarded else 0
            for statement in node.body:
                self.visit(statement)
            self.guard_depth -= 1 if guarded else 0
            for statement in node.orelse:
                self.visit(statement)

        def visit_Import(self, node: ast.Import) -> None:
            for alias in node.names:
                self.sites.append(
                    (alias.name.split(".")[0], node.lineno, self.guard_depth > 0)
                )

        def visit_ImportFrom(self, node: ast.ImportFrom) -> None:
            self.sites.append(
                ((node.module or "").split(".")[0], node.lineno, self.guard_depth > 0)
            )

    visitor = _Visit()
    visitor.visit(ast.parse(path.read_text(encoding="utf-8"), filename=str(path)))
    return visitor.sites


async def _terminate_tree(child: asyncio.subprocess.Process) -> None:
    killpg = getattr(os, "killpg", None)
    sigkill = getattr(signal, "SIGKILL", None)
    if sys.platform != "win32" and killpg is not None and sigkill is not None:
        # Terminate the runner cleanly first so its SIGTERM handler can
        # clean up any separately sessioned child process groups (e.g., fbuild).
        try:
            killpg(child.pid, signal.SIGTERM)
        except ProcessLookupError:
            pass
        try:
            await asyncio.wait_for(child.wait(), 2)
        except TimeoutError:
            try:
                killpg(child.pid, sigkill)
            except ProcessLookupError:
                pass
            await child.wait()
    elif child.returncode is None:
        child.kill()
        await child.wait()


def command(args: list[str], cwd: Path, env: dict[str, str] | None) -> CommandResult:
    async def execute() -> CommandResult:
        child = await asyncio.create_subprocess_exec(
            *args,
            cwd=cwd,
            env=env,
            start_new_session=os.name == "posix",
            stdout=asyncio.subprocess.PIPE,
            stderr=asyncio.subprocess.PIPE,
        )
        try:
            stdout, stderr = await asyncio.wait_for(child.communicate(), 15)
        except KeyboardInterrupt:
            await _terminate_tree(child)
            _thread.interrupt_main()
            raise
        except (TimeoutError, asyncio.CancelledError):
            await _terminate_tree(child)
            raise
        return CommandResult(child.returncode or 0, stdout.decode(), stderr.decode())

    return asyncio.run(execute())


class EmuGateTest(unittest.TestCase):
    def setUp(self) -> None:
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.repo = Path(self.temp.name)
        self.git("init", "-q")
        self.git("config", "user.email", "test@example.invalid")
        self.git("config", "user.name", "Emu Gate Test")
        (self.repo / "ci").mkdir(exist_ok=True)
        (self.repo / "ci" / "emu_map.toml").write_text(MAPPING)
        self.git("add", ".")
        self.git("commit", "-qm", "base")
        self.base = self.git("rev-parse", "HEAD").strip()

    def git(self, *args: str) -> str:
        res = command(["git", *args], self.repo, None)
        self.assertEqual(res.code, 0, res.stderr)
        return res.stdout

    def change(self, *paths: str) -> None:
        for path in paths:
            target = self.repo / path
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text("changed\n")
        self.git("add", ".")
        self.git("commit", "-qm", "change")

    def gate(self, *args: str, env: dict[str, str] | None) -> CommandResult:
        return command(
            [
                sys.executable,
                str(SCRIPT),
                "--repo",
                str(self.repo),
                "--base",
                self.base,
                "--head",
                "HEAD",
                *args,
            ],
            self.repo.parent,
            env,
        )

    def fake_fbuild(self, body: str) -> dict[str, str]:
        bin_dir = self.repo / "bin"
        bin_dir.mkdir()
        if os.name == "nt":
            script = bin_dir / "fbuild_fake.py"
            script.write_text(f"{body}\n")
            wrapper = bin_dir / "fbuild.cmd"
            wrapper.write_text(f'@"{sys.executable}" "{script}" %*\r\n')
        else:
            binary = bin_dir / "fbuild"
            binary.write_text(f"#!{sys.executable}\n{body}\n")
            binary.chmod(0o755)
        env = {
            **os.environ,
            "PATH": str(bin_dir) + os.pathsep + os.environ.get("PATH", ""),
        }
        if os.name == "nt":
            pathext = os.environ.get("PATHEXT", ".COM;.EXE;.BAT;.CMD")
            if ".CMD" not in pathext.upper().split(";"):
                pathext = ".CMD;" + pathext
            env["PATHEXT"] = pathext
        return env

    def test_mapped_path_check_never_runs_fbuild(self) -> None:
        self.change("src/platforms/widget/driver.h")
        env = self.fake_fbuild("raise SystemExit('must not execute')")
        res = self.gate(env=env)
        self.assertEqual((res.code, res.stdout, res.stderr), (0, "sim:board\n", ""))

    def test_shared_mapping_unions_and_deduplicates(self) -> None:
        self.change("src/platforms/shared/driver.h")
        res = self.gate("--check", env=None)
        self.assertEqual(res.code, 0)
        self.assertEqual(res.stdout.splitlines(), ["sim:board", "sim:other"])

    def test_gap_and_unknown_paths_are_visible(self) -> None:
        self.change(
            "src/platforms/gap/driver.h", "src/platforms/unknown/driver.h", "README.md"
        )
        res = self.gate(env=None)
        self.assertEqual(res.code, 3)
        self.assertIn(
            "unmapped src/platforms/gap/driver.h (gap: no emulator)", res.stderr
        )
        self.assertIn("unmapped src/platforms/unknown/driver.h", res.stderr)
        # Non-platform files are not this gate's business: listing them buried
        # the real gaps (a platform path nobody mapped) in noise.
        self.assertNotIn("README.md", res.stderr)

    def test_no_changes_exits_three(self) -> None:
        self.assertEqual(self.gate("--check", env=None).code, 3)

    def test_json_shape_and_mixed_gap(self) -> None:
        self.change("src/platforms/widget/driver.h", "src/platforms/gap/driver.h")
        res = self.gate("--json", env=None)
        self.assertEqual(res.code, 0)
        self.assertEqual(
            json.loads(res.stdout),
            {
                "v": 1,
                "changed": [
                    "src/platforms/gap/driver.h",
                    "src/platforms/widget/driver.h",
                ],
                "required": ["sim:board"],
                "unmapped": [
                    {
                        "path": "src/platforms/gap/driver.h",
                        "platform": "gap",
                        "reason": "no emulator",
                    }
                ],
                "results": [],
            },
        )
        self.assertIn("unmapped", res.stderr)

    def test_run_failure_and_command_contract(self) -> None:
        self.change("src/platforms/shared/driver.h")
        env = self.fake_fbuild(
            "import sys\n"
            "assert sys.argv[1:6] == ['test-emu', '--emulator', 'sim', '-e', sys.argv[5]]\n"
            "assert sys.argv[6:8] == ['--timeout', '240']\n"
            "assert sys.argv[8].endswith('.build/fbuild/' + sys.argv[5]) or sys.argv[8].endswith('.build\\\\fbuild\\\\' + sys.argv[5])\n"
            "print('fake emulator output')\n"
            "raise SystemExit(7 if sys.argv[5] == 'board' else 0)"
        )
        res = self.gate("--run", "--json", "--timeout", "240", env=env)
        self.assertEqual(res.code, 1, res.stderr)
        results = json.loads(res.stdout)["results"]
        self.assertEqual([r["returncode"] for r in results], [7, 0])
        self.assertTrue(all(r["duration_s"] >= 0 for r in results))
        self.assertEqual(res.stderr.count("duration="), 2)
        self.assertIn("fake emulator output", res.stderr)

    def test_timeout_is_failure(self) -> None:
        self.change("src/platforms/widget/driver.h")
        env = self.fake_fbuild("import time\ntime.sleep(10)")
        res = self.gate("--run", "--json", "--timeout", "0.05", env=env)
        self.assertEqual(res.code, 1)
        self.assertEqual(json.loads(res.stdout)["results"][0]["status"], "timeout")

    @unittest.skipUnless(os.name == "posix", "process-group cleanup is POSIX-specific")
    def test_timeout_kills_descendants(self) -> None:
        self.change("src/platforms/widget/driver.h")
        marker = self.repo / "leaked-child"
        env = self.fake_fbuild(
            "import os, time\nfrom pathlib import Path\n"
            "if os.fork() == 0:\n"
            "    time.sleep(0.4)\n"
            f"    Path({str(marker)!r}).write_text('leaked')\n"
            "time.sleep(10)"
        )
        self.assertEqual(self.gate("--run", "--timeout", "0.15", env=env).code, 1)
        asyncio.run(asyncio.sleep(0.5))
        self.assertFalse(marker.exists())

    @unittest.skipUnless(os.name == "posix", "SIGTERM cleanup is POSIX-specific")
    def test_sigterm_kills_active_child(self) -> None:
        self.change("src/platforms/widget/driver.h")
        ready = self.repo / "child-ready"
        marker = self.repo / "sigterm-leaked"
        env = self.fake_fbuild(
            "import time\nfrom pathlib import Path\n"
            f"Path({str(ready)!r}).write_text('ready')\n"
            "time.sleep(0.5)\n"
            f"Path({str(marker)!r}).write_text('leaked')\n"
        )

        async def run_and_terminate() -> int:
            child = await asyncio.create_subprocess_exec(
                sys.executable,
                str(SCRIPT),
                "--repo",
                str(self.repo),
                "--base",
                self.base,
                "--head",
                "HEAD",
                "--run",
                cwd=self.repo.parent,
                env=env,
                start_new_session=os.name == "posix",
                stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.PIPE,
            )
            try:
                deadline = asyncio.get_running_loop().time() + 5.0
                while (
                    not ready.exists() and asyncio.get_running_loop().time() < deadline
                ):
                    await asyncio.sleep(0.02)
                self.assertTrue(ready.exists())
                child.terminate()
                await asyncio.wait_for(child.wait(), 5.0)
                return child.returncode or 0
            finally:
                if child.returncode is None:
                    await _terminate_tree(child)

        code = asyncio.run(run_and_terminate())
        self.assertEqual(code, 143)
        asyncio.run(asyncio.sleep(0.6))
        self.assertFalse(marker.exists())

    def test_run_success(self) -> None:
        self.change("src/platforms/widget/driver.h")
        env = self.fake_fbuild("print('success')")
        res = self.gate("--run", "--json", env=env)
        self.assertEqual(res.code, 0, res.stderr)
        self.assertEqual(json.loads(res.stdout)["results"][0]["status"], "passed")

    def test_total_budget_skips_remaining_tests(self) -> None:
        self.change("src/platforms/shared/driver.h")
        env = self.fake_fbuild("import time\ntime.sleep(10)")
        res = self.gate("--run", "--json", "--budget", "0.05", env=env)
        self.assertEqual(res.code, 1, res.stderr)
        self.assertEqual(
            [r["status"] for r in json.loads(res.stdout)["results"]],
            ["timeout", "budget_exhausted"],
        )

    @unittest.skipUnless(
        os.name == "posix", "symlinked git PATH isolation is POSIX-specific"
    )
    def test_missing_fbuild_is_failure(self) -> None:
        self.change("src/platforms/widget/driver.h")
        binary_dir = self.repo / "only-git"
        binary_dir.mkdir()
        (binary_dir / "git").symlink_to(shutil.which("git") or "/usr/bin/git")
        env = {**os.environ, "PATH": str(binary_dir)}
        res = self.gate("--run", "--json", env=env)
        self.assertEqual(res.code, 1)
        self.assertEqual(json.loads(res.stdout)["results"][0]["status"], "error")

    def test_rename_selects_both_old_and_new_platforms(self) -> None:
        self.change("src/platforms/widget/driver.h")
        self.base = self.git("rev-parse", "HEAD").strip()
        self.git("mv", "src/platforms/widget", "src/platforms/gap")
        self.git("commit", "-qm", "rename")
        res = self.gate("--json", env=None)
        self.assertEqual(res.code, 0, res.stderr)
        payload = json.loads(res.stdout)
        self.assertEqual(payload["required"], ["sim:board"])
        self.assertEqual(
            payload["changed"],
            ["src/platforms/gap/driver.h", "src/platforms/widget/driver.h"],
        )
        self.assertEqual(payload["unmapped"][0]["platform"], "gap")

    def test_empty_mapping_reports_platform_paths_only(self) -> None:
        (self.repo / "ci").mkdir(exist_ok=True)
        (self.repo / "ci" / "emu_map.toml").write_text("version = 1\nplatforms = []\n")
        self.change("src/platforms/widget/driver.h", "docs/readme.md")
        res = self.gate("--json", env=None)
        self.assertEqual(res.code, 3, res.stderr)
        unmapped = json.loads(res.stdout)["unmapped"]
        self.assertEqual(
            [item["path"] for item in unmapped], ["src/platforms/widget/driver.h"]
        )

    def test_stdlib_only(self) -> None:
        """The gate must run on a bare interpreter, with nothing installed.

        `tomllib` only joined the standard library in 3.11, so the gate imports
        it behind a `sys.version_info` guard and falls back to its own parser on
        3.10 -- the interpreter the `ci/tests` job runs. A module that is stdlib
        only in a newer Python is therefore acceptable when it is imported
        inside such a guard, and nowhere else.
        """
        newer_stdlib = {"tomllib"}  # stdlib since 3.11
        stdlib = set(sys.stdlib_module_names)
        offenders = [
            f"{name} (line {lineno})"
            for name, lineno, guarded in import_sites(SCRIPT)
            if name not in stdlib and not (guarded and name in newer_stdlib)
        ]
        self.assertEqual(offenders, [], f"{SCRIPT.name} imports non-stdlib modules")

    def test_top_level_glob_does_not_match_nested_headers(self) -> None:
        (self.repo / "ci" / "emu_map.toml").write_text(
            'version = 1\n[[platforms]]\npaths = ["src/platforms/*.h"]\ngates = ["sim:board"]\n'
        )
        self.change("src/platforms/widget/driver.h")
        self.assertEqual(self.gate(env=None).code, 3)

    def test_deleted_platform_still_requires_test(self) -> None:
        self.change("src/platforms/widget/deep/driver.h")
        self.base = self.git("rev-parse", "HEAD").strip()
        self.git("rm", "src/platforms/widget/deep/driver.h")
        self.git("commit", "-qm", "delete")
        res = self.gate(env=None)
        self.assertEqual((res.code, res.stdout), (0, "sim:board\n"))

    def test_invalid_ref_is_error(self) -> None:
        self.assertEqual(self.gate("--head", "not-a-ref", env=None).code, 1)

    def test_invalid_mapping_is_error(self) -> None:
        (self.repo / "ci" / "emu_map.toml").write_text(
            'version = 1\nplatforms = ["legacy"]\n'
        )
        self.assertEqual(self.gate(env=None).code, 1)


if __name__ == "__main__":
    unittest.main()
