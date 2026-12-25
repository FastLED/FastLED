---
name: test
description: Run test suite and report results. Use when running unit tests, integration tests, or verifying code changes pass all tests.
argument-hint: [test-name] [--cpp] [--clean] [--run platform]
context: fork
agent: test-agent
---

Run tests using `uv run test.py` with optional arguments.

Arguments: $ARGUMENTS

Use `bash test` wrapper (NEVER bare `python`). Common invocations:
- `bash test` — run all tests
- `bash test --cpp` — run only C++ tests
- `bash test TestName` — run a specific test
- `bash test --clean` — clean build then test

While working, run only the tests the change can break, and the full suite once at
the end. Run the Python tests with `uv run pytest ci/tests -n 8 --dist loadgroup`.
That leaves out the tests marked `slow`: `uv run pytest ci/tests -m slow --runslow`.
See `agents/docs/local-ci.md`.

Report results in a clear, actionable format showing pass/fail counts and any error details.
