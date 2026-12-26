# Fast Local CI

What to run on a developer machine, and how to run it quickly. Which boards CI
builds is in [CI modes](../../docs/CI_MODES.md).

## What to run

While you work, run only what the change can break. Run the last column once,
before the push.

| Change | While working | Before the push |
|---|---|---|
| Docs, skills, agent files | nothing | lint stamp |
| Python in `ci/` | `uv run pytest ci/tests/test_<name>.py`, and the tests that `git grep -l <module> ci/tests` finds | `uv run pytest ci/tests -n 8 --dist loadgroup`, lint stamp |
| Shared C++: `src/fl`, other `src/`, `tests/` | `bash test <TestName>` | `bash test --cpp`, `bash compile uno --examples Blink` unless only `tests/` changed, lint stamp |
| One platform's directory | `bash test <TestName>` for its host tests | `bash compile <board> --examples Blink` for each board that `ci/changed_targets.py` names (it can be two, as for I2S), `bash test --cpp`, lint stamp; the real board if one is attached |
| `examples/AutoResearch` | `bash compile <board> --examples AutoResearch` for a board that compiles the changed code | the same on the final commit, for one board of each platform that compiles the changed code: `esp32s3` for common code, `lpc845` for the low-memory version; lint stamp |
| WASM frontend | its `ci/tests/test_wasm_*.py`, with `--runslow` | the same tests, `bash lint --js`, `bash compile wasm --examples Blink`, lint stamp |

- **One platform is enough for shared code.** FastLED normalizes compiler
  differences, so code in `src/fl` that compiles on one platform is taken to compile
  on all. The nightly run covers the exceptions.
- **AutoResearch needs its own build.** CI compiles only `Blink` for a board, so a
  green board check says nothing about AutoResearch.
- **Slow Python tests are skipped by default,** and no hosted run includes them. Run
  the ones that cover your change: `uv run pytest ci/tests/test_<name>.py --runslow`,
  without `-n`.

## Where the time goes

Each number is one run on 2026-12-25 or 26, on a shared 128-thread Linux machine
under load. Treat them as proportions, not promises.

| Step | Time |
|---|---|
| `bash lint` | 27 s |
| `bash test --cpp` after a change to shared headers | 248 s, of which 237 s compiling and linking |
| `bash test --unit --debug-thin`, the queue's sanitizer mode, first build on 12 CPUs | 251 s, of which 231 s compiling and linking |
| `uv run pytest ci/tests`, one process | 756 s |
| The same with `-n 8 --dist loadgroup` | 149 s |
| The 111 slow Python tests: `uv run pytest ci/tests -m slow --runslow` | 195 s |
| `bash compile uno --examples Blink` | 28 s |
| Build and deploy of one ESP32 AutoResearch image | 96 s |

- **The C++ suite is a compile job.** Run it once, on the final state, and leave
  fingerprint caching on. Use `--clean` only for a proven stale build.
- **Run lint, `ci/tests` and one build side by side, in different worktrees.** Two
  builds in one worktree wait for the same lock and can fail unrelated tests.
- **Run one large build at a time per machine,** with `nice` and at most 12 jobs.
- **A Python test that fails only with `-n 8` shares something with another test.**
  Give each its own file or port, or mark every test that shares it `serial`. Do not
  repeat the run until it passes.

## Stamp before you push

`prooft` records a lint pass in the commit message, bound to that exact commit.
Adding it later makes a new commit: the PR leaves the merge queue and its hosted
checks start again.

- **New branch:** `./push` lints, stamps, pushes and opens the PR.
- **Open PR:** commit, run `prooft` without arguments, then `git push`. Never use
  `./push` there, because it force-pushes.
- **Check:** `prooft verify` must print `valid general/linux-x64/lint`. Read the
  text: it exits 0 even when the stamp is missing (forge-ci/prooft#37).
- **Only on Linux x86-64 with glibc.** Elsewhere `prooft` would record a Linux pass
  that never happened.

## Before you queue

`.coderabbit.yaml` asks for a maintainer's directive, on the PR or its issue, for
each change to a build file: build scripts and configuration, CI workflows,
compiler and linker flags, `src/fl/build/*` and `_build.cpp.hpp`. List the PR's files
with `git diff --name-only --no-renames origin/master...<head>`, and link the
directive first if one of these is among them. Neither the author account nor an
approving review replaces it.

Local results do not replace the merge queue. The exception is a platform fix that
passed on a real board, with the `attest-platform-fix` skill. Merging several PRs
past the queue as one batch is a maintainer's manual decision that this page does not
cover.
