"""Implementation of individual lint stages."""

import os
import sys
import time
from pathlib import Path

from running_process import (
    CompletedProcess,
    RunningProcess,
    TimeoutExpired,
    kill_process_tree,
)

from ci.cpp_lint_cache import (
    check_cpp_files_changed,
    invalidate_cpp_cache,
    mark_cpp_lint_success,
)
from ci.js_lint_cache import check_js_files_changed
from ci.lint.basedpyright_any import run as run_basedpyright_any
from ci.python_lint_cache import (
    check_python_files_changed,
    invalidate_python_cache,
    mark_python_lint_success,
)
from ci.util.js_tools_cache import repository_tools_dir


# IWYU (Include-What-You-Use) is currently disabled because it doesn't work well
# with platform code and complains about missing headers that are provided by the framework
ENABLE_IWYU = True


class Colors:
    """ANSI color codes."""

    RED = "\033[0;31m"
    GREEN = "\033[0;32m"
    BLUE = "\033[0;34m"
    NC = "\033[0m"  # No Color


def run_clang_tidy(no_fingerprint: bool, run_tidy: bool) -> bool:
    """
    Run clang-tidy static analysis on C++ files.

    Args:
        no_fingerprint: Skip fingerprint cache
        run_tidy: Run clang-tidy analysis

    Returns:
        True if analysis passed, False otherwise
    """
    print("")
    print("🔍 CLANG-TIDY STATIC ANALYSIS")
    print("------------------------------")

    if not run_tidy:
        print("⏭️  clang-tidy skipped (use --tidy to enable)")
        return True

    # Find all C++ source and header files in src/fl
    src_fl_dir = Path("src/fl")
    if not src_fl_dir.exists():
        print("⚠️  src/fl directory not found")
        return True

    # Collect all C++ files
    cpp_files = []
    for ext in ["*.cpp", "*.h", "*.hpp"]:
        cpp_files.extend(src_fl_dir.rglob(ext))

    if not cpp_files:
        print("⚠️  No C++ files found in src/fl")
        return True

    print(f"Running clang-tidy on {len(cpp_files)} files in src/fl/...")

    # Run clang-tidy on each file
    failed_files = []
    issues_count = 0
    checked_count = 0

    for file_path in cpp_files:
        checked_count += 1
        # Print progress every 50 files
        if checked_count % 50 == 0 or checked_count == len(cpp_files):
            print(f"  [{checked_count}/{len(cpp_files)}] Checking files...")
        # Build compiler arguments
        # Use C++17 to avoid issues with modern standard library headers
        compiler_args = [
            "-std=c++17",
            "-Isrc",
            "-Isrc/platforms/stub",
            "-DSTUB_PLATFORM",
            "-DARDUINO=10808",
            "-DFASTLED_USE_STUB_ARDUINO",
            "-DFASTLED_STUB_IMPL",
            "-DFASTLED_TESTING",
        ]

        # For header files, explicitly specify the language as C++
        if str(file_path).endswith((".h", ".hpp")):
            compiler_args.extend(["-x", "c++-header"])

        # Run clang-tidy using clang-tool-chain wrapper via uv
        result: CompletedProcess[str] = RunningProcess.run(
            [
                "uv",
                "run",
                "clang-tool-chain-tidy",
                str(file_path),
                "--",
            ]
            + compiler_args,
            cwd=None,
            check=False,
            timeout=30,
        )

        if result.returncode != 0:
            failed_files.append(str(file_path))
            issues_count += 1
            # Print output for failed files
            print(f"\n❌ {file_path.relative_to('src/fl')}:")
            if result.stdout:
                print(result.stdout)
            if result.stderr:
                print(result.stderr, file=sys.stderr)

    if failed_files:
        print(f"\n❌ clang-tidy found issues in {issues_count} file(s)")
        return False
    else:
        print("✅ clang-tidy analysis passed")
        return True


def run_noexcept_check(run_tidy: bool) -> bool:
    """
    Report where AST-backed C++ enforcement lives.

    Args:
        run_tidy: Preserved for CLI compatibility

    Returns:
        Always True; the default unified C++ linter owns this check.
    """
    print("")
    print("C++ AST CHECKS")
    print("--------------")
    print(
        "Handled by the default unified C++ linter: "
        "ci/tools/check_noexcept.py and ci/tools/check_array_params.py"
    )
    return True


# A cold build took 11 minutes on a busy CI runner.
LINTER_BUILD_TIMEOUT = 1800.0
LINTER_BUILD_COMMAND = ["uv", "run", "python", "-m", "ci.lint_cpp.rust_binary_cache"]


def build_cpp_linter(no_fingerprint: bool, use_rust_cpp_lint: bool) -> None:
    """Build the Rust C++ linter if run_cpp_lint() will need it.

    Separate from run_cpp_lint() so that a cold build does not use up the time
    limit of the checks. It is its own process so that a stuck build is stopped
    with everything it started; a survivor would keep the build lock.
    """
    if not use_rust_cpp_lint:
        return
    if not no_fingerprint and not check_cpp_files_changed():
        return
    try:
        result = RunningProcess.run(
            LINTER_BUILD_COMMAND,
            capture_output=False,
            timeout=LINTER_BUILD_TIMEOUT,
            on_timeout=lambda process: kill_process_tree(process.pid),
        )
    except TimeoutExpired:
        raise RuntimeError(
            f"building the Rust C++ linter took more than {LINTER_BUILD_TIMEOUT:.0f}s"
        )
    if result.returncode != 0:
        raise RuntimeError("the Rust C++ linter could not be built")


def run_cpp_lint(
    no_fingerprint: bool,
    run_full: bool,
    run_iwyu: bool,
    use_rust_cpp_lint: bool,
) -> bool:
    """
    Run C++ linting stage.

    Args:
        no_fingerprint: Skip fingerprint cache
        run_full: Run full linting including IWYU
        run_iwyu: Run IWYU only

    Returns:
        True if linting passed, False otherwise
    """
    print("")
    print("🔧 C++ LINTING")
    print("---------------")

    # Set clang-format style
    os.environ["CLANG_FORMAT_STYLE"] = "{SortIncludes: false}"

    # Check if linting is needed
    needs_cpp_lint = False
    skipped = False

    if no_fingerprint:
        print("Running C++ linting (--no-fingerprint flag set)")
        needs_cpp_lint = True
    else:
        if check_cpp_files_changed():
            needs_cpp_lint = True
        else:
            needs_cpp_lint = False

    if needs_cpp_lint:
        # Run clang-format on folders (currently empty list in bash script)
        folders: list[str] = [
            # "src/lib8tion",
            # "src/platforms/stub",
            # "src/platforms/apollo3",  # clang-format breaks apollo3
            # "src/platforms/esp/8266",  # clang-format breaks esp8266
            # "src/platforms/arm",  # clang-format breaks arm
            # "src/fx",
            # "src/fl",
            # "src/platforms/wasm",
        ]

        for folder in folders:
            print(f"Running clang-format on {folder}")
            result = RunningProcess.run(
                ["uv", "run", "ci/run-clang-format.py", "-i", "-r", folder],
                capture_output=False,
            )
            if result.returncode != 0:
                # Retry once (as bash script does)
                result = RunningProcess.run(
                    ["uv", "run", "ci/run-clang-format.py", "-i", "-r", folder],
                    capture_output=False,
                )

        # Run unified C++ checker
        print("")
        print("🔍 C++ CUSTOM LINTERS (UNIFIED)")
        print("-------------------------------")
        print(
            "Running unified C++ checker (all linters + unity build + cpp_lint in one pass)"
        )

        cmd = ["uv", "run", "python", "ci/lint_cpp/run_all_checkers.py"]
        if use_rust_cpp_lint:
            cmd.append("--rust")
        else:
            cmd.append("--no-rust")

        # 900s (15 min) covers cold CI runners that must `cargo install`
        # the zccache binary from source — happens on macOS when soldr's
        # GitHub release fetch hits the per-IP API rate limit and falls
        # back to cargo. Well under the workflow's 30-min cap.
        result: CompletedProcess[str] = RunningProcess.run(
            cmd,
            cwd=None,
            check=False,
            timeout=900,
        )
        if result.stdout:
            print(result.stdout, end="" if result.stdout.endswith("\n") else "\n")
        if result.stderr:
            print(
                result.stderr,
                file=sys.stderr,
                end="" if result.stderr.endswith("\n") else "\n",
            )

        if result.returncode == 0:
            if not no_fingerprint:
                mark_cpp_lint_success()
            print("✅ C++ linting passed")
        else:
            if not no_fingerprint:
                invalidate_cpp_cache()
            print("❌ Unified C++ linter failed")
            return False
    else:
        skipped = True
        print("⏭️  C++ linting skipped (no changes)")

    return True


def run_iwyu_pragma_check() -> bool:
    """No-op: the IWYU "// IWYU pragma: private" check now ships as the
    `IwyuPragmaPrivateChecker` per-file checker in the Rust crate
    (`ci/lint_cpp_rs/src/checkers/bare_legacy.rs`) and runs as part of
    `run_cpp_lint()` above. Kept as a stub so existing callers
    (`ci/lint.py` orchestrator) don't need to lose the call site during
    the migration window. See FastLED #3297."""
    return True


def run_iwyu_analysis(
    run_full: bool,
    run_iwyu: bool,
    run_strict: bool = False,
    iwyu_fix: bool = False,
) -> bool:
    """
    Run IWYU (Include-What-You-Use) analysis.

    Args:
        run_full: Run full analysis
        run_iwyu: Run IWYU only
        run_strict: Run IWYU with --strict flag
        iwyu_fix: Auto-fix violations

    Returns:
        True if analysis passed, False otherwise
    """
    print("")
    print("🔍 INCLUDE-WHAT-YOU-USE ANALYSIS")
    print("---------------------------------")

    # Allow explicit --iwyu flag to bypass ENABLE_IWYU check
    # This lets users run IWYU manually even when globally disabled
    if not ENABLE_IWYU and not run_iwyu:
        print("⏭️  IWYU disabled (ENABLE_IWYU = False)")
        return True

    if run_full or run_iwyu or run_strict:
        cmd = ["uv", "run", "python", "ci/ci-iwyu.py", "--quiet"]
        if iwyu_fix:
            cmd.append("--fix")
            print("Running IWYU with auto-fix on C++ headers...")
        else:
            print("Running IWYU on C++ test suite...")
        result = RunningProcess.run(
            cmd,
            capture_output=False,
        )

        if result.returncode == 0:
            print("✅ IWYU analysis passed")
            return True
        else:
            print("❌ IWYU analysis failed")
            return False
    else:
        print("⏭️  IWYU skipped (use --full or --iwyu to enable)")
        return True


def run_js_lint(no_fingerprint: bool) -> bool:
    """
    Run JavaScript linting stage.

    Args:
        no_fingerprint: Skip fingerprint cache

    Returns:
        True if linting passed, False otherwise
    """
    print("")
    print("🌐 JAVASCRIPT LINTING & TYPE CHECKING")
    print("--------------------------------------")

    # Set environment variable for fingerprint bypass
    if no_fingerprint:
        os.environ["FASTLED_NO_FINGERPRINT"] = "1"

    # Determine ESLint executable path
    eslint_exe = ""
    js_tools_dir = repository_tools_dir(Path.cwd())
    if sys.platform in ("win32", "cygwin", "msys"):
        eslint_exe = js_tools_dir / "node_modules" / ".bin" / "eslint.cmd"
    else:
        eslint_exe = js_tools_dir / "node_modules" / ".bin" / "eslint"

    # Check if fast linting is available
    lint_script = Path("ci/lint-js-fast")
    eslint_path = Path(eslint_exe)

    if lint_script.exists() and eslint_path.exists():
        print(
            f"{Colors.BLUE}🚀 Using fast JavaScript linting (Node.js + ESLint){Colors.NC}"
        )

        # On Windows, use shell=True to properly invoke bash scripts
        if sys.platform in ("win32", "cygwin", "msys"):
            result = RunningProcess.run(
                "bash ci/lint-js-fast",
                shell=True,
                capture_output=False,
            )
        else:
            result = RunningProcess.run(
                ["bash", "ci/lint-js-fast"],
                capture_output=False,
            )

        if result.returncode != 0:
            print(f"{Colors.RED}❌ Fast JavaScript linting failed{Colors.NC}")
            return False
    else:
        print(
            f"{Colors.BLUE}⚠️  Fast JavaScript linting not available. Setting up now...{Colors.NC}"
        )
        result = RunningProcess.run(
            ["uv", "run", "ci/setup-js-linting-fast.py"],
            capture_output=False,
        )

        if result.returncode == 0:
            print(f"{Colors.GREEN}✅ JavaScript linting setup complete{Colors.NC}")

            if lint_script.exists():
                print(f"{Colors.BLUE}🚀 Running JavaScript linting...{Colors.NC}")

                # On Windows, use shell=True to properly invoke bash scripts
                if sys.platform in ("win32", "cygwin", "msys"):
                    result = RunningProcess.run(
                        "bash ci/lint-js-fast",
                        shell=True,
                        capture_output=False,
                    )
                else:
                    result = RunningProcess.run(
                        ["bash", "ci/lint-js-fast"],
                        capture_output=False,
                    )

                if result.returncode != 0:
                    print(f"{Colors.RED}❌ JavaScript linting failed{Colors.NC}")
                    return False
            else:
                print(f"{Colors.RED}❌ Failed to create lint script{Colors.NC}")
                return False
        else:
            print(f"{Colors.RED}❌ Failed to setup JavaScript linting{Colors.NC}")
            print(
                f"{Colors.BLUE}💡 You can manually run: uv run ci/setup-js-linting-fast.py{Colors.NC}"
            )
            return False

    return True


def run_ruff() -> bool:
    """
    Run ruff linting and formatting.

    Returns:
        True if linting passed, False otherwise
    """
    print("Running ruff check (linting + import sorting)")

    # Run ruff check
    result = RunningProcess.run(
        ["uv", "run", "ruff", "check", "--fix", "test.py"],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    result = RunningProcess.run(
        [
            "uv",
            "run",
            "ruff",
            "check",
            "--fix",
            "ci",
            "--exclude",
            "ci/tmp/",
            "--exclude",
            "ci/wasm/",
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    print("Running ruff format (formatting)")

    # Run ruff format
    result = RunningProcess.run(
        ["uv", "run", "ruff", "format", "test.py"],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    result = RunningProcess.run(
        [
            "uv",
            "run",
            "ruff",
            "format",
            "ci",
            "--exclude",
            "ci/tmp/",
            "--exclude",
            "ci/wasm/",
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    print("Running KeyboardInterrupt handler checks")

    # Run keyboard interrupt checker
    result = RunningProcess.run(
        [
            "uv",
            "run",
            "python",
            "ci/lint_python/keyboard_interrupt_checker.py",
            "test.py",
            "ci",
            "--exclude",
            "ci/tmp",
            "ci/wasm",
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    print("Running sys.path.insert/append checks")

    # Run sys.path checker
    result = RunningProcess.run(
        [
            "uv",
            "run",
            "python",
            "ci/lint_python/sys_path_checker.py",
            "test.py",
            "ci",
            "--exclude",
            "ci/tmp",
            "ci/wasm",
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    print("Running dict type annotation checks")

    # Run dict type checker
    result = RunningProcess.run(
        [
            "uv",
            "run",
            "python",
            "ci/lint_python/dict_type_checker.py",
            "test.py",
            "ci",
            "--exclude",
            "ci/tmp",
            "ci/wasm",
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    print("Running stdlib-subprocess ban checks")

    # The stdlib subprocess module is banned outright in favour of
    # RunningProcess (no baseline, no noqa escape). The checker scans the
    # whole tree and excludes .venv/.build/.cache/node_modules/ci/tmp
    # itself. See ci/lint_python/subprocess_capture_checker.py.
    result = RunningProcess.run(
        [
            "uv",
            "run",
            "python",
            "ci/lint_python/subprocess_capture_checker.py",
            ".",
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    print("Running pyserial ban checks (AutoResearch complex)")

    # Ban raw pyserial in ci/autoresearch/ — device serial must go through
    # fbuild's Rust monitor (RpcClient / create_serial_interface). See
    # ci/lint_python/pyserial_checker.py and
    # agents/docs/hardware-autoresearch.md -> "Device serial".
    result = RunningProcess.run(
        [
            "uv",
            "run",
            "python",
            "ci/lint_python/pyserial_checker.py",
            "ci/autoresearch",
            "--exclude",
            "ci/tmp",
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        return False

    print("✅ ruff passed")
    return True


def run_ty() -> bool:
    """
    Run ty type checking.

    Returns:
        True if type checking passed, False otherwise
    """
    print("Running ty (fast type check)")

    result = RunningProcess.run(
        ["uv", "run", "ty", "check", "--output-format", "concise"],
        capture_output=False,
    )

    if result.returncode == 0:
        print("✅ ty passed")
        return True
    else:
        print("❌ ty failed")
        return False


def run_pyright(no_fingerprint: bool) -> bool:
    """
    Run pyright strict type checking.

    Args:
        no_fingerprint: Skip fingerprint cache

    Returns:
        True if type checking passed, False otherwise
    """
    needs_pyright = False

    if no_fingerprint:
        print("Running pyright (--no-fingerprint flag set)")
        needs_pyright = True
    else:
        if check_python_files_changed():
            needs_pyright = True
        else:
            needs_pyright = False

    if needs_pyright:
        result = RunningProcess.run(
            ["uv", "run", "pyright", "--threads"],
            capture_output=False,
        )

        if result.returncode == 0:
            if not no_fingerprint:
                mark_python_lint_success()
            print("✅ pyright passed")
            return True
        else:
            if not no_fingerprint:
                invalidate_python_cache()
            print("❌ pyright failed")
            return False
    else:
        print("⏭️  pyright skipped (no changes)")
        return True


def run_python_pipeline(no_fingerprint: bool, run_pyright_flag: bool) -> bool:
    """
    Run Python linting pipeline: ruff -> ty -> basedpyright (no Any) -> pyright (optional).

    This runs as a single stage to match bash script behavior.

    Args:
        no_fingerprint: Skip fingerprint cache
        run_pyright_flag: Whether to run pyright

    Returns:
        True if all stages passed, False otherwise
    """
    # Phase A: ruff
    if not run_ruff():
        return False

    # Phase B: ty
    if not run_ty():
        return False

    # Phase C: basedpyright, banning Any / untyped dict access (always on,
    # cached by content hash; see ci/lint/basedpyright_any.py)
    if not run_basedpyright_any(no_fingerprint):
        return False

    # Phase D: pyright (only with --strict flag)
    if run_pyright_flag:
        if not run_pyright(no_fingerprint):
            return False
    else:
        print("⏭️  pyright skipped (use --strict to enable)")

    return True


def run_cpp_lint_single_file(
    file_path: str, strict: bool, use_rust_cpp_lint: bool
) -> bool:
    """Run C++ linting on a single file (checkers + optional IWYU).

    Delegates to run_all_checkers.py which already supports single-file mode.
    When strict=True, also runs IWYU analysis on the file.

    Execution order:
    1. Standard C++ checkers (clang-format, banned headers, etc.)
    2. IWYU checks (pragma check + analysis) - RUNS LAST, only if step 1 passed

    Args:
        file_path: Absolute path to the C++ file
        strict: If True, also run IWYU analysis on the file

    Returns:
        True if linting passed, False otherwise
    """
    print(f"🔧 C++ lint: {os.path.relpath(file_path)}")

    # STEP 1: Run standard C++ checkers FIRST
    cmd = ["uv", "run", "python", "ci/lint_cpp/run_all_checkers.py"]
    if use_rust_cpp_lint:
        cmd.append("--rust")
    cmd.append(file_path)
    # 900s (15 min) — see full-pass call above for rationale (cold cargo
    # install fallback when soldr can't fetch zccache prebuilt binary).
    result: CompletedProcess[str] = RunningProcess.run(
        cmd, cwd=None, check=False, timeout=900
    )
    if result.stdout:
        print(result.stdout, end="" if result.stdout.endswith("\n") else "\n")
    if result.stderr:
        print(
            result.stderr,
            file=sys.stderr,
            end="" if result.stderr.endswith("\n") else "\n",
        )

    if result.returncode != 0:
        print(f"  ❌ failed")
        return False

    # STEP 2: IWYU checks run LAST (only if C++ checkers passed with no errors)

    # Run IWYU pragma check (always)
    if not run_iwyu_pragma_check_single_file(file_path):
        print(f"  ❌ IWYU pragma check failed")
        return False

    # Run IWYU analysis (optional with --strict)
    if strict:
        if not run_iwyu_single_file(file_path):
            print(f"  ❌ IWYU failed")
            return False

    print(f"  ✅ passed")
    return True


def run_iwyu_pragma_check_single_file(file_path: str) -> bool:
    """No-op single-file variant. The `IwyuPragmaPrivateChecker` per-file
    Rust checker already runs on the single-file `bash lint <file>` path
    via the normal cpp-lint dispatch, so the legacy child-process shim is
    redundant. See FastLED #3297."""
    del file_path  # accepted for API compatibility
    return True


def run_iwyu_single_file(file_path: str) -> bool:
    """Run IWYU analysis on a single C++ file.

    Delegates to ci/ci-iwyu.py --file for unified IWYU logic
    (including phantom-violation filtering).

    Note: .ino files are skipped as they require special compilation through
    a wrapper template. For .ino files, use `bash lint --iwyu` to check all
    examples via the full build system.

    Args:
        file_path: Absolute path to the C++ file

    Returns:
        True if IWYU passed (no violations), False otherwise
    """
    if not ENABLE_IWYU:
        return True

    if file_path.endswith(".ino"):
        print(
            "  ⏭️  IWYU skipped for .ino file (use 'bash lint --iwyu' for full example checking)"
        )
        return True

    project_root = Path(__file__).parent.parent.parent
    result: CompletedProcess[str] = RunningProcess.run(
        [
            sys.executable,
            str(project_root / "ci" / "ci-iwyu.py"),
            "--file",
            file_path,
            "--quiet",
        ],
        cwd=None,
        check=False,
        timeout=30,
    )

    if result.returncode != 0:
        if result.stdout:
            print(result.stdout, file=sys.stderr)
        return False

    return True


def run_python_lint_single_file(file_path: str, strict: bool = False) -> bool:
    """Run Python linting on a single file (ruff check + format + KBI + optional pyright).

    Args:
        file_path: Absolute path to the Python file
        strict: If True, also run pyright type checking on the file

    Returns:
        True if linting passed, False otherwise
    """
    print(f"🐍 Python lint: {os.path.relpath(file_path)}")

    # Run ruff check with auto-fix
    result = RunningProcess.run(
        ["uv", "run", "ruff", "check", "--fix", file_path],
        capture_output=False,
    )
    if result.returncode != 0:
        print("  ❌ ruff check failed")
        return False

    # Run ruff format
    result = RunningProcess.run(
        ["uv", "run", "ruff", "format", file_path],
        capture_output=False,
    )
    if result.returncode != 0:
        print("  ❌ ruff format failed")
        return False

    # Run keyboard interrupt checker
    result = RunningProcess.run(
        [
            "uv",
            "run",
            "python",
            "ci/lint_python/keyboard_interrupt_checker.py",
            file_path,
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        print("  ❌ KeyboardInterrupt handler check failed")
        return False

    # Run dict type annotation checker
    result = RunningProcess.run(
        [
            "uv",
            "run",
            "python",
            "ci/lint_python/dict_type_checker.py",
            file_path,
        ],
        capture_output=False,
    )
    if result.returncode != 0:
        print("  ❌ Dict type annotation check failed")
        return False

    # Run pyright strict type checking (optional)
    if strict:
        result = RunningProcess.run(
            ["uv", "run", "pyright", file_path],
            capture_output=False,
        )
        if result.returncode != 0:
            print("  ❌ pyright failed")
            return False

    print("  ✅ passed")
    return True


def run_js_lint_single_file(file_path: str) -> bool:
    """Run JavaScript/TypeScript linting on a single file (ESLint).

    ESLint must be run from .cache/js-tools/ with its local config,
    matching the behavior of ci/lint-js-fast.

    Args:
        file_path: Absolute path to the JS/TS file

    Returns:
        True if linting passed, False otherwise
    """
    print(f"🌐 JS lint: {os.path.relpath(file_path)}")

    # ESLint runs from .cache/js-tools/ with its local config
    js_tools_dir = repository_tools_dir(Path.cwd())
    if sys.platform in ("win32", "cygwin", "msys"):
        eslint_exe = js_tools_dir / "node_modules" / ".bin" / "eslint.cmd"
    else:
        eslint_exe = js_tools_dir / "node_modules" / ".bin" / "eslint"

    if not eslint_exe.exists():
        print(
            "  ⚠️  ESLint not available (run 'uv run ci/setup-js-linting-fast.py' to set up)"
        )
        print("  ⏭️  skipped")
        return True  # Don't fail if eslint isn't set up

    eslint_config = js_tools_dir / ".eslintrc.js"
    if not eslint_config.exists():
        print("  ⚠️  ESLint config not found (.cache/js-tools/.eslintrc.js)")
        print("  ⏭️  skipped")
        return True

    # Compute path relative to .cache/js-tools/ (where eslint runs from)
    abs_file = Path(file_path).resolve()
    rel_file = os.path.relpath(str(abs_file), str(js_tools_dir))

    result = RunningProcess.run(
        [
            str(eslint_exe),
            "--no-eslintrc",
            "--no-inline-config",
            "-c",
            ".eslintrc.js",
            rel_file,
        ],
        capture_output=False,
        cwd=str(js_tools_dir),
    )

    if result.returncode == 0:
        print("  ✅ passed")
        return True
    else:
        print("  ❌ eslint failed")
        return False
