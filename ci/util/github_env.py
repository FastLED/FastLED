#!/usr/bin/env python3
"""GitHub Actions environment detection utilities."""

import os


def is_github_actions() -> bool:
    """Check if currently running on GitHub Actions runner.

    On GitHub Actions runners, we should use --local to avoid pulling
    Docker images, since:
    1. Images may already be built locally in the runner
    2. Pulling wastes time and bandwidth
    3. Native compilation is often acceptable in CI

    Returns:
        True if running on GitHub Actions, False otherwise
    """
    return os.getenv("GITHUB_ACTIONS") == "true"


def _escape_data(value: str) -> str:
    return value.replace("%", "%25").replace("\r", "%0D").replace("\n", "%0A")


def _escape_property(value: str) -> str:
    return _escape_data(value).replace(":", "%3A").replace(",", "%2C")


def format_error_annotation(title: str, message: str) -> str:
    """Build the ``::error`` workflow command that names a failure on GitHub."""
    return f"::error title={_escape_property(title)}::{_escape_data(message)}"


def report_failure(title: str, message: str) -> None:
    """Name a failure on the check run and in the job summary.

    A step that only exits 1 leaves "Process completed with exit code 1" on
    the branch page. This prints an ``::error`` annotation and appends the same
    text to the job summary. Outside GitHub Actions it does nothing, because
    callers already log the failure for a terminal reader.
    """
    if not is_github_actions():
        return
    print(format_error_annotation(title, message), flush=True)
    summary_path = os.getenv("GITHUB_STEP_SUMMARY")
    if summary_path:
        with open(summary_path, "a", encoding="utf-8") as summary:
            summary.write(f"### {title}\n\n{message}\n\n")
