#!/usr/bin/env python3
from __future__ import annotations

import os
import sys
from pathlib import Path
from typing import Optional, cast

from ci.util.test_types import TestArgs
from ci.util.timestamp_print import ts_print


def _python_test_exists(test_name: str) -> bool:
    """Check if a Python test file exists for the given test name"""
    # Check for the test file in ci/tests directory
    tests_dir = Path("ci/tests")

    # Try various naming patterns for Python tests
    possible_names = [
        f"test_{test_name}.py",
        f"{test_name}.py",
    ]

    for name in possible_names:
        test_file = tests_dir / name
        if test_file.exists():
            return True

    return False


def parse_args(args: Optional[list[str]] = None) -> TestArgs:
    """Parse command line arguments"""
    import argparse  # noqa: PLC0415 - lazy: ~20ms saved on early-exit paths

    parser = argparse.ArgumentParser(description="Run FastLED tests")
    parser.add_argument(
        "--cpp",
        action="store_true",
        help="Run C++ tests only (equivalent to --unit --examples, suppresses Python tests)",
    )
    parser.add_argument("--unit", action="store_true", help="Run C++ unit tests only")
    parser.add_argument(
        "--integration",
        action="store_true",
        help=(
            "Build and run the C++ integration tier (tests/integration/) instead of "
            "the default unit tier. A named test runs in whichever tier it lives in."
        ),
    )
    parser.add_argument(
        "--exact-tests",
        nargs="+",
        default=[],
        metavar="TARGET",
        help=(
            "Build several C++ unit tests together by exact Meson target name, then "
            "run them one at a time. All of them run, even after a failure."
        ),
    )
    parser.add_argument("--py", action="store_true", help="Run Python tests only")
    parser.add_argument(
        "test",
        type=str,
        nargs="*",
        default=None,
        help="Specific test to run (Python or C++). Multiple words can be provided for fuzzy matching (e.g., 'string interner')",
    )

    # Create mutually exclusive group for compiler selection
    compiler_group = parser.add_mutually_exclusive_group()
    compiler_group.add_argument(
        "--clang", action="store_true", help="Use Clang compiler"
    )
    compiler_group.add_argument(
        "--gcc", action="store_true", help="Use GCC compiler (default on non-Windows)"
    )

    parser.add_argument(
        "--clean", action="store_true", help="Clean build before compiling"
    )
    parser.add_argument(
        "--no-interactive",
        action="store_true",
        help="Force non-interactive mode (no confirmation prompts)",
    )
    parser.add_argument(
        "--interactive",
        action="store_true",
        help="Enable interactive mode (allows confirmation prompts)",
    )
    parser.add_argument(
        "--verbose",
        "-v",
        action="store_true",
        help="Enable verbose output showing all test details",
    )
    parser.add_argument(
        "--show-compile",
        action="store_true",
        help="Show compilation commands and output",
    )
    parser.add_argument(
        "--show-link",
        action="store_true",
        help="Show linking commands and output",
    )
    parser.add_argument("--quick", action="store_true", help="Enable quick mode")
    parser.add_argument(
        "--no-stack-trace",
        action="store_true",
        help="Disable stack trace dumping on timeout",
    )
    parser.add_argument(
        "--stack-trace",
        action="store_true",
        help="Enable stack trace dumping on crashes and timeouts (overrides default behavior)",
    )
    parser.add_argument(
        "--check",
        action="store_true",
        help="Enable static analysis (IWYU, clang-tidy) - auto-enables --cpp and --clang",
    )
    parser.add_argument(
        "--examples",
        nargs="*",
        help="Run example compilation tests only (optionally specify example names). Use with --full for complete compilation + linking + execution",
    )
    parser.add_argument(
        "--example-group",
        choices=[
            "CompileTests",
            "Nightly",
            "Basic",
            "Classic",
            "Advanced",
            "Fx",
            "Experimental",
            "AutoResearch",
        ],
        help="Select the live compile gate, all nightly examples, or one example group",
    )
    parser.add_argument(
        "--no-pch",
        action="store_true",
        help="Disable precompiled headers (PCH) when running example compilation tests",
    )
    parser.add_argument(
        "--full",
        action="store_true",
        help="Run full integration tests including compilation + linking + program execution",
    )

    parser.add_argument(
        "--no-parallel",
        action="store_true",
        help="Force sequential test execution",
    )
    parser.add_argument(
        "--debug",
        action="store_true",
        help="Enable debug mode for C++ unit tests and examples (full debug symbols + sanitizers)",
    )
    parser.add_argument(
        "--debug-thin",
        action="store_true",
        help="Linux-only shorthand for --build-mode debug-thin (sanitize FastLED core and runner only)",
    )
    parser.add_argument(
        "--build-mode",
        type=str,
        choices=["quick", "debug", "debug-thin", "release", "profile"],
        default=None,
        help="Override build mode for unit tests and examples (default: quick, or debug if --debug flag set)",
    )
    parser.add_argument(
        "--run",
        nargs="+",
        help="Run examples in emulation. Usage: --run uno [example_names...]. The integrated runner currently supports avr8js; use ci/stage_fbuild_project.py plus fbuild test-emu for ESP32 QEMU.",
    )
    parser.add_argument(
        "--no-fingerprint",
        action="store_true",
        help="Disable fingerprint caching for tests (force rebuild/rerun)",
    )
    parser.add_argument(
        "--force",
        action="store_true",
        help="Force rerun of all tests, ignore fingerprint cache (same as --no-fingerprint)",
    )
    parser.add_argument(
        "--no-unity",
        action="store_true",
        help="This option will be re-enabled in the near future. How we always assume no unity builds.",
    )
    parser.add_argument(
        "--list-tests",
        action="store_true",
        help="List all available tests without running them",
    )
    parser.add_argument(
        "--log-failures",
        type=str,
        default=None,
        help="Directory to write per-test failure logs (<name>_compile.log, <name>_run.log)",
    )
    parser.add_argument(
        "--debug-test",
        action="store_true",
        help="Enable debug tracing for KeyboardInterrupt handler calls (prints caller location and stack)",
    )
    parser.add_argument(
        "--setup-only",
        action="store_true",
        help="Run Meson setup only (generates compile_commands.json) without building or testing",
    )

    parsed_args = parser.parse_args(args)
    if parsed_args.example_group == "AutoResearch":
        parser.error(
            "AutoResearch runs on ESP32-S3, not the host runner; "
            "use `bash compile esp32s3 --examples AutoResearch`"
        )
    if parsed_args.example_group is not None:
        if parsed_args.examples:
            parser.error(
                "--example-group cannot be combined with specific example names"
            )
        if parsed_args.examples is None:
            parsed_args.examples = []
    if parsed_args.debug_thin:
        if parsed_args.debug or parsed_args.build_mode is not None:
            parser.error("--debug-thin cannot be combined with --debug or --build-mode")
        parsed_args.build_mode = "debug-thin"
    if parsed_args.build_mode == "debug-thin" and parsed_args.debug:
        parser.error("--build-mode debug-thin cannot be combined with --debug")
    if parsed_args.build_mode == "debug-thin" and not sys.platform.startswith("linux"):
        parser.error("debug-thin is supported only on native Linux")
    if parsed_args.build_mode == "debug-thin" and parsed_args.run:
        parser.error("debug-thin is a native test preset, not an emulator preset")

    # Handle test argument - join multiple words into a single query string
    # nargs="*" returns a list, so we need to convert it
    test_query = None
    if parsed_args.test:
        # Join multiple arguments with spaces for fuzzy matching
        # e.g., ["string", "interner"] -> "string interner"
        test_query = " ".join(parsed_args.test)

    # Convert argparse.Namespace to TestArgs dataclass
    test_args = TestArgs(
        cpp=parsed_args.cpp,
        unit=parsed_args.unit,
        py=parsed_args.py,
        test=test_query,
        clang=parsed_args.clang,
        gcc=parsed_args.gcc,
        clean=parsed_args.clean,
        no_interactive=parsed_args.no_interactive,
        interactive=parsed_args.interactive,
        verbose=parsed_args.verbose,
        show_compile=parsed_args.show_compile,
        show_link=parsed_args.show_link,
        quick=parsed_args.quick,
        no_stack_trace=parsed_args.no_stack_trace,
        stack_trace=parsed_args.stack_trace,
        check=parsed_args.check,
        examples=parsed_args.examples,
        example_group=parsed_args.example_group,
        no_pch=parsed_args.no_pch,
        full=parsed_args.full,
        no_parallel=parsed_args.no_parallel,
        debug=parsed_args.debug,
        build_mode=parsed_args.build_mode,
        run=parsed_args.run,
        no_fingerprint=parsed_args.no_fingerprint,
        force=parsed_args.force,
        no_unity=parsed_args.no_unity,
        list_tests=parsed_args.list_tests,
        log_failures=Path(parsed_args.log_failures)
        if parsed_args.log_failures
        else None,
        setup_only=parsed_args.setup_only,
        integration=parsed_args.integration,
        exact_tests=cast("list[str]", parsed_args.exact_tests),
    )

    # --exact-tests is a C++ unit run of these targets and nothing else.
    if test_args.exact_tests:
        if (
            test_args.test
            or test_args.examples is not None
            or test_args.py
            or test_args.full
            or test_args.integration
            or test_args.check
            or test_args.setup_only
            or test_args.list_tests
            or test_args.run is not None
        ):
            parser.error(
                "--exact-tests cannot be combined with a test name, --examples, "
                "--py, --full, --integration, --check, --setup-only, "
                "--list-tests or --run"
            )
        repeated = len(set(test_args.exact_tests)) != len(test_args.exact_tests)
        if repeated or not all(test_args.exact_tests):
            parser.error("--exact-tests needs distinct, non-empty target names")
        test_args.cpp = True
        test_args.unit = True

    # --integration is a C++-only run of the integration tier.
    if test_args.integration:
        if test_args.examples is not None or test_args.py or test_args.full:
            parser.error(
                "--integration cannot be combined with --examples, --py or --full"
            )
        test_args.cpp = True
        test_args.unit = True

    # Save original test query before disambiguation modifies it
    test_args.raw_test_query = test_args.test

    # Auto-enable --py or --cpp mode when a specific test is provided
    if test_args.test:
        # Dedicated no-PCH TINY ABI executable. It is intentionally excluded
        # from normal source discovery, so smart selection must not rewrite it
        # to a host-tier DLL target.
        if test_args.test in (
            "color_profile_tiny_layout",
            "color_profile_tiny_runtime",
            "json_low_memory",
        ):
            test_args.cpp = True
            test_args.unit = True
        # Check if this is a Python test first
        elif _python_test_exists(test_args.test):
            # This is a Python test - enable Python mode
            if not test_args.py and not test_args.cpp:
                test_args.py = True
                ts_print(
                    f"Auto-enabled --py mode for specific Python test: {test_args.test}"
                )
        else:
            # Use smart selector to find matching unit test or example
            # Print banner for test discovery phase (verbose mode only)
            from ci.meson.output import print_banner

            print_banner("Discovery", "🔍", verbose=test_args.verbose)

            # Determine filter type based on flags (silently, no separate message)
            filter_type = None
            filter_desc = ""
            if test_args.cpp and not test_args.examples:
                # --cpp flag without --examples means unit tests only
                filter_type = "unit_test"
                filter_desc = " (--cpp filter)"
            elif test_args.examples is not None and not test_args.unit:
                # --examples flag without --unit means examples only
                filter_type = "example"
                filter_desc = " (--examples filter)"

            from ci.util.smart_selector import (
                get_best_match_or_prompt,  # noqa: PLC0415 - lazy: ~50ms saved when no test name
            )

            match = get_best_match_or_prompt(test_args.test, filter_type=filter_type)

            if match is None:
                # No match or ambiguous - error message already printed by smart selector
                sys.exit(1)

            # Found a match - configure based on match type
            if match.type == "example":
                # Enable example mode
                if not test_args.examples:
                    test_args.examples = [match.name]
                if not test_args.cpp:
                    test_args.cpp = True
                # Print consolidated selection message with type and filter info
                ts_print(f"Found: {match.name} ({match.path}) [example]{filter_desc}")
            else:  # unit_test
                # Convert path to Meson target name using the same logic as tests/test_helpers.py
                # This ensures "fl async" → "tests/unit/fl/async.cpp" → "fl_async" target
                from ci.util.smart_selector import (
                    strip_test_tier,  # noqa: PLC0415 - lazy, see above
                )

                path_without_ext = strip_test_tier(
                    match.path.replace(".cpp", "").replace(".ino", "")
                )

                # Convert to Meson target name format (following extract_test_name logic)
                if path_without_ext.startswith("fl/"):
                    # fl/async.cpp -> fl_async (replace / with _)
                    meson_target_name = path_without_ext.replace("/", "_")
                elif path_without_ext.startswith("fx/"):
                    # fx/engine.cpp -> fx_engine (replace / with _)
                    meson_target_name = path_without_ext.replace("/", "_")
                else:
                    # Other files: use basename (e.g., misc/test_uart.cpp -> test_uart)
                    meson_target_name = path_without_ext.split("/")[-1]

                test_args.test = meson_target_name
                if not test_args.cpp and not test_args.py:
                    test_args.cpp = True
                # Also enable --unit when a specific C++ test is provided without any other flags
                if (
                    not test_args.unit
                    and not test_args.examples
                    and not test_args.py
                    and not test_args.full
                ):
                    test_args.unit = True
                # Print consolidated selection message with type and filter info
                ts_print(f"Found: {match.name} ({match.path}) [unit]{filter_desc}")

    # Auto-enable --verbose when running unit tests (disabled)
    # if test_args.unit and not test_args.verbose:
    #     test_args.verbose = True
    #     ts_print("Auto-enabled --verbose mode for unit tests")

    # Collect config items for consolidated summary
    config_parts: list[str] = []

    # Auto-enable --cpp and --clang when --check is provided
    if test_args.check:
        if not test_args.cpp:
            test_args.cpp = True
        if not test_args.clang and not test_args.gcc:
            test_args.clang = True
        config_parts.append("check")

    # Auto-enable --cpp and --quick when --examples is provided without an
    # explicit build preset. An explicit preset must stay visible in the log.
    if test_args.examples is not None:
        if not test_args.cpp:
            test_args.cpp = True
        if not test_args.quick and test_args.build_mode is None and not test_args.debug:
            test_args.quick = True
        if test_args.build_mode is not None:
            config_parts.append(test_args.build_mode)
        elif test_args.debug:
            config_parts.append("debug")
        elif test_args.quick:
            config_parts.append("quick")
        else:
            config_parts.append("examples")

    # Handle --full flag behavior
    if test_args.full:
        if test_args.examples is not None:
            # --examples --full: Run examples with full compilation+linking+execution
            config_parts.append("full")
        else:
            # --full alone: Run integration tests
            if not test_args.cpp:
                test_args.cpp = True
            config_parts.append("full integration")

    # Default to Clang on Windows unless --gcc is explicitly passed
    if sys.platform == "win32" and not test_args.gcc and not test_args.clang:
        test_args.clang = True

    # Determine compiler for config summary
    if test_args.gcc:
        config_parts.append("gcc")
    elif test_args.clang:
        config_parts.append("clang")

    # Print consolidated config summary if there are config items
    if config_parts:
        ts_print(f"Config: {', '.join(config_parts)}")

    # Validate conflicting arguments
    if test_args.no_interactive and test_args.interactive:
        ts_print(
            "Error: --interactive and --no-interactive cannot be used together",
            file=sys.stderr,
        )
        sys.exit(1)

    # Set NO_PARALLEL environment variable if --no-parallel is used
    if test_args.no_parallel:
        os.environ["NO_PARALLEL"] = "1"
        ts_print("Forcing sequential execution (NO_PARALLEL=1)")

    return test_args
