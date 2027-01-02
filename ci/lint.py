#!/usr/bin/env python3
"""
FastLED Comprehensive Linting Suite (Python Implementation)

Replaces the bash ./lint script with a Python implementation
following the trampoline pattern.
"""

import _thread  # noqa: F401 - Required for KBI linter
import os
import sys
from pathlib import Path

from ci.agent_config import run as run_agent_config_sync
from ci.lint.args_parser import LintArgs, parse_lint_args
from ci.lint.banned_build_tools import run_banned_build_tools_lint
from ci.lint.banned_linkers import run_banned_linkers_lint
from ci.lint.blink_lockdown import run as run_blink_lockdown
from ci.lint.check_size_thresholds import run as run_size_thresholds_check
from ci.lint.duration_tracker import DurationTracker
from ci.lint.knowledge_base import run as run_knowledge_base_lint
from ci.lint.orchestrator import LintOrchestrator
from ci.lint.pch_strict_flags import run_pch_strict_flags_lint
from ci.lint.root_project_ini_lockdown import (
    _warn_only_from_env as _root_ini_warn_only_from_env,
)
from ci.lint.root_project_ini_lockdown import check as run_root_ini_lockdown_lint
from ci.lint.stage_impls import (
    run_clang_tidy,
    run_cpp_lint,
    run_cpp_lint_single_file,
    run_iwyu_analysis,
    run_iwyu_pragma_check,
    run_js_lint,
    run_js_lint_single_file,
    run_noexcept_check,
    run_python_lint_single_file,
    run_python_pipeline,
)
from ci.lint.stages import LintStage
from ci.lint.workflow_uv_python import run as run_workflow_uv_python
from ci.lint_meson.run_all_checkers import run_meson_lint
from ci.release import run_release_version_lint
from ci.util.global_interrupt_handler import install_signal_handler, wait_for_cleanup


# File extension mappings for single-file mode
CPP_EXTENSIONS = {".cpp", ".h", ".hpp", ".hxx", ".hh", ".ino"}
PYTHON_EXTENSIONS = {".py"}
JS_EXTENSIONS = {".js", ".ts"}


def run_single_file_mode(
    files: list[str], strict: bool, use_rust_cpp_lint: bool
) -> bool:
    """Run linting on specific files, auto-detecting type by extension.

    Args:
        files: List of absolute file paths to lint
        strict: If True, run pyright on Python files and IWYU on C++ files
    """
    success = True
    for file_path in files:
        ext = Path(file_path).suffix.lower()
        if ext in CPP_EXTENSIONS:
            if not run_cpp_lint_single_file(
                file_path, strict=strict, use_rust_cpp_lint=use_rust_cpp_lint
            ):
                success = False
        elif ext in PYTHON_EXTENSIONS:
            if not run_python_lint_single_file(file_path, strict=strict):
                success = False
        elif ext in JS_EXTENSIONS:
            if not run_js_lint_single_file(file_path):
                success = False
        else:
            print(f"⚠️  Unknown file type: {file_path} (skipping)")
    return success


def cleanup_visual_studio_files() -> None:
    """Remove Visual Studio project files if they exist."""
    tests_dir = Path("tests")
    if tests_dir.exists():
        for pattern in ["*.vcxproj", "*.vcxproj.filters", "*.sln"]:
            for file_path in tests_dir.glob(f"**/{pattern}"):
                try:
                    file_path.unlink()
                except KeyboardInterrupt:
                    _thread.interrupt_main()
                    raise
                except Exception:
                    pass  # Ignore errors


def cleanup_crash_dump_files() -> None:
    """Remove crash dump and leftover GDB temp files from .gdb_crash/ and project root."""
    import shutil

    # Clean up .gdb_crash/ directory
    crash_dir = Path(".gdb_crash")
    if crash_dir.exists():
        count = sum(1 for _ in crash_dir.iterdir())
        if count > 0:
            print(f"🧹 Cleaning {count} crash dump file(s) from .gdb_crash/")
        try:
            shutil.rmtree(crash_dir)
        except KeyboardInterrupt:
            _thread.interrupt_main()
            raise
        except Exception:
            pass

    # Clean up legacy gdb_temp_*.gdb files left in project root
    for file_path in Path(".").glob("gdb_temp_*.gdb"):
        try:
            print(f"🧹 Removing legacy crash file: {file_path}")
            file_path.unlink()
        except KeyboardInterrupt:
            _thread.interrupt_main()
            raise
        except Exception:
            pass


def print_header(js_only: bool, cpp_only: bool) -> None:
    """Print the header based on mode."""
    if js_only:
        print("🌐 Running JavaScript Linting Only")
        print("===================================")
    elif cpp_only:
        print("🔧 Running C++ Linting Only")
        print("============================")
    else:
        print("🚀 Running FastLED Comprehensive Linting Suite")
        print("==============================================")


def print_footer(js_only: bool, cpp_only: bool) -> None:
    """Print the completion message."""
    print("")
    if js_only:
        print("🎉 JavaScript linting completed!")
    elif cpp_only:
        print("🎉 C++ linting completed!")
    else:
        print("🎉 All linting completed!")


def print_ai_hints() -> None:
    """Print AI agent hints."""
    print("")
    print("💡 FOR AI AGENTS:")
    print("  - Use 'bash lint' for comprehensive linting (Python, C++, and JavaScript)")
    print(
        "  - Use 'bash lint --strict' to also run pyright + IWYU (strict type & include checking)"
    )
    print("  - Use 'bash lint --js' for JavaScript linting only")
    print("  - Use 'bash lint --cpp' for C++ linting only")
    print(
        "  - C++ linting uses the Rust-backed `fastled-lint` binary by default; "
        "pass --no-rust to fall back to the legacy Python-only path"
    )
    print("  - Use 'bash lint --full' to include IWYU (Include-What-You-Use) analysis")
    print("  - Use 'bash lint --iwyu' to run IWYU analysis only")
    print("  - Use 'bash lint --iwyu --fix' to auto-fix IWYU violations")
    print("  - Use 'bash lint --tidy' to run clang-tidy static analysis on src/fl")
    print("  - Python linting includes: ruff (lint + format) + KBI checker + ty")
    print("  - Use --strict to also run pyright (strict type checking)")
    print(
        "  - C++ linting includes: clang-format, custom checkers, strict FL_NO_EXCEPT"
        " AST enforcement, and a decayed-array-parameter AST ratchet"
    )
    print("  - IWYU runs with --full, --iwyu, or --strict flags")
    print("  - clang-tidy runs with --tidy flag")
    print("  - JavaScript linting: FAST ONLY (no slow fallback)")
    print("  - To enable fast JavaScript linting: uv run ci/setup-js-linting-fast.py")
    print("  - Use 'bash lint --help' for usage information")


def create_stages(args: LintArgs) -> list[LintStage]:
    """Create lint stages based on arguments."""
    stages: list[LintStage] = []

    # Determine which stages to run
    run_python = not args.js_only and not args.cpp_only
    run_cpp = not args.js_only
    run_js = not args.cpp_only

    # Python pipeline (ruff -> ty -> pyright)
    # Run as a single stage to match bash behavior
    if run_python:
        stages.append(
            LintStage(
                name="python_pipeline",
                display_name="PYTHON PIPELINE",
                run_fn=lambda: run_python_pipeline(
                    args.no_fingerprint, args.run_pyright
                ),
                timeout=480.0,  # Combined timeout for all Python stages
            )
        )

    # C++ stage (includes IWYU check within the same stage)
    if run_cpp:

        def run_cpp_and_iwyu() -> bool:
            """Run C++ linting and IWYU analysis together."""
            if not run_cpp_lint(
                args.no_fingerprint,
                args.run_full,
                args.run_iwyu,
                args.use_rust_cpp_lint,
            ):
                return False
            if not run_iwyu_pragma_check():
                return False
            if not run_iwyu_analysis(
                args.run_full, args.run_iwyu, args.run_pyright, args.iwyu_fix
            ):
                return False
            if not run_clang_tidy(args.no_fingerprint, args.run_tidy):
                return False
            if not run_noexcept_check(args.run_tidy):
                return False
            return True

        stages.append(
            LintStage(
                name="cpp_linting",
                display_name="C++ LINTING",
                run_fn=run_cpp_and_iwyu,
                timeout=600.0,  # Combined timeout for C++ + IWYU + clang-tidy
            )
        )

    # JavaScript stage
    if run_js:
        stages.append(
            LintStage(
                name="javascript_linting",
                display_name="JAVASCRIPT LINTING",
                run_fn=lambda: run_js_lint(args.no_fingerprint),
                timeout=120.0,
            )
        )

    # Meson build file stage (runs in parallel with other stages)
    # Skipped when --skip-meson is passed (e.g. by the stop hook when no
    # meson.build / meson_options.txt files changed this session).
    if run_cpp and not args.skip_meson:
        stages.append(
            LintStage(
                name="meson_linting",
                display_name="MESON BUILD LINTING",
                run_fn=run_meson_lint,
                timeout=30.0,
            )
        )

    # Banned build tools: the old board build tool was purged (fbuild is the only
    # board backend) and its name may not reappear anywhere in the tree.
    # Always an error; no skip flag and no warn-only mode.
    if not args.js_only:
        stages.append(
            LintStage(
                name="banned_build_tools",
                display_name="BANNED BUILD TOOLS",
                run_fn=lambda: run_banned_build_tools_lint(),
                timeout=60.0,
            )
        )
        # Banned linkers: host builds link only through reld (ci/tools/reld.py);
        # any other linker selection in ci/, .github/ or Meson files fails.
        stages.append(
            LintStage(
                name="banned_linkers",
                display_name="BANNED LINKERS (RELD ONLY)",
                run_fn=lambda: run_banned_linkers_lint(),
                timeout=60.0,
            )
        )
        # Strict PCH validation: every PCH producer keeps -Werror=invalid-pch,
        # -verify-pch and -fpch-validate-input-files-content, every consumer the
        # first and last, and PCH timestamps are never disabled (/pch-debug skill).
        stages.append(
            LintStage(
                name="pch_strict_flags",
                display_name="PCH STRICT FLAGS",
                run_fn=lambda: run_pch_strict_flags_lint(),
                timeout=60.0,
            )
        )
        # Release version: every version string agrees and master never shows
        # a version that is not tagged (the package registry's crawler would
        # publish it). See ci/release.py and #4444.
        stages.append(
            LintStage(
                name="release_version",
                display_name="RELEASE VERSION",
                run_fn=lambda: run_release_version_lint(),
                timeout=60.0,
            )
        )
        # Root ./platformio.ini lockdown: every diff line needs an adjacent
        # `; justification:` + `; added-in:` comment. See #3274 and the
        # matching CodeRabbit rule. No-op on master and when the file is
        # unchanged against origin/master.
        stages.append(
            LintStage(
                name="root_project_ini_lockdown",
                display_name="ROOT PROJECT INI LOCKDOWN",
                run_fn=lambda: run_root_ini_lockdown_lint(
                    warn_only=_root_ini_warn_only_from_env()
                ),
                timeout=10.0,
            )
        )
        # check_*_size.yml threshold lockdown: every max_size{,_apa102} value
        # in .github/workflows/check_*_size.yml must match the frozen list
        # in ci/lint/check_size_thresholds.py. Prevents agents from silently
        # raising the ceiling to make CI green. ALWAYS error mode — no
        # warn-only escape hatch.
        stages.append(
            LintStage(
                name="size_thresholds_locked",
                display_name="SIZE-CHECK YML THRESHOLDS LOCKED",
                run_fn=run_size_thresholds_check,
                timeout=10.0,
            )
        )
        # Blink.ino is frozen by hash; probes go in AutoResearch instead.
        stages.append(
            LintStage(
                name="blink_lockdown",
                display_name="BLINK SKETCH LOCKED",
                run_fn=run_blink_lockdown,
                timeout=10.0,
            )
        )
        # Generated agent config (.claude/skills, hooks for Claude, Codex and
        # Antigravity) must match its sources; see ci/agent_config.py.
        stages.append(
            LintStage(
                name="agent_config_sync",
                display_name="AGENT CONFIG IN SYNC",
                run_fn=run_agent_config_sync,
                timeout=10.0,
            )
        )
        # docs/knowledge/ entries need frontmatter and a matching index list.
        stages.append(
            LintStage(
                name="knowledge_base",
                display_name="KNOWLEDGE BASE INDEX",
                run_fn=run_knowledge_base_lint,
                timeout=10.0,
            )
        )
        # Every Python call in a workflow run block goes through `uv run`.
        stages.append(
            LintStage(
                name="workflow_uv_python",
                display_name="WORKFLOW PYTHON VIA UV RUN",
                run_fn=run_workflow_uv_python,
                timeout=10.0,
            )
        )

    return stages


def main() -> int:
    """Main entry point for lint.py."""
    # Parse arguments
    args = parse_lint_args()

    # Unset VIRTUAL_ENV to avoid warnings
    os.environ.pop("VIRTUAL_ENV", None)

    # Single-file mode
    if args.files:
        print(f"🔍 Single-file lint mode ({len(args.files)} file(s))")
        print("=" * 50)
        install_signal_handler()
        success = run_single_file_mode(
            args.files,
            strict=args.run_pyright,
            use_rust_cpp_lint=args.use_rust_cpp_lint,
        )
        return 0 if success else 1

    # Cleanup Visual Studio files and crash dumps
    cleanup_visual_studio_files()
    cleanup_crash_dump_files()

    # Print header
    print_header(args.js_only, args.cpp_only)

    # Install interrupt handler
    install_signal_handler()

    try:
        # Create stages
        stages = create_stages(args)

        # Create duration tracker
        tracker = DurationTracker()

        # Run every multi-stage invocation concurrently.  `--cpp` includes the
        # C++, Meson, and repository-policy checks, all of which are independent.
        parallel = len(stages) > 1

        # Create orchestrator
        orchestrator = LintOrchestrator(stages, tracker, parallel)

        # Run all stages
        success = orchestrator.run()

        # Print footer
        print_footer(args.js_only, args.cpp_only)

        # Print summary table
        print(tracker.generate_summary())

        # Print AI hints
        print_ai_hints()

        # Return exit code
        return 0 if success else 1

    except KeyboardInterrupt:
        print("\n⚠️  Interrupted by user")
        _thread.interrupt_main()
        wait_for_cleanup()
        return 130


if __name__ == "__main__":
    sys.exit(main())
