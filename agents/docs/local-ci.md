# Fast Local CI

What to run on a developer machine, how to run it quickly, and when a local
result replaces a hosted check. Which boards CI builds is in
[CI modes](../../docs/CI_MODES.md).

## Where the time goes

Each number is one run on 2026-12-25 or 26, on a shared 128-thread Linux machine under
load. Treat them as proportions, not promises.

| Step | Time |
|---|---|
| `bash lint` | 27 s |
| `bash test --cpp` after a change to shared headers | 248 s: 237 s compiling and linking, 8 s running 387 tests and 98 examples |
| `bash test --unit --debug-thin`, the queue's sanitizer mode, first build on 12 CPUs | 251 s: 231 s compiling and linking, 10 s running 388 tests |
| `uv run pytest ci/tests`, one process | 756 s |
| The same with `-n 8 --dist loadgroup` | 149 s |
| The 111 slow tests, which both leave out: `uv run pytest ci/tests -m slow --runslow` | 195 s |
| Build and deploy of one ESP32 AutoResearch image | 96 s |

So the C++ suite is a compile job: run it once, on the final state. In the
Python suite three tests take 60 to 112 seconds each, so more than eight
processes gain little.

## What to run

While you work, run only what the change can break. Run the last column once,
before the push.

| Change | While working | Before the push |
|---|---|---|
| Docs, skills, agent files | nothing | lint stamp |
| Python in `ci/` | `uv run pytest ci/tests/test_<name>.py`, and the tests that `git grep -l <module> ci/tests` finds | `uv run pytest ci/tests -n 8 --dist loadgroup`, lint stamp |
| Shared C++: `src/fl`, other `src/`, `tests/` | `bash test <TestName>` | `bash test --cpp`, lint stamp |
| One platform's directory | `bash test <TestName>` for its host tests | `bash compile <board> --examples Blink` for each board that `ci/changed_targets.py` names (it can be two, as for I2S), `bash test --cpp`, lint stamp; the real board if one is attached |
| `examples/AutoResearch` | `bash compile esp32s3 --examples AutoResearch` | the same on the final commit, `bash compile lpc845 --examples AutoResearch` if small boards compile the changed code, lint stamp |
| WASM frontend | its `ci/tests/test_wasm_*.py`, with `--runslow` | the same tests, `bash lint --js`, `bash compile wasm --examples Blink`, lint stamp |

- **AutoResearch needs its own build.** Its `@filter` leaves out `uno`, and CI
  compiles only `Blink` for a board. A green hosted board check says nothing
  about AutoResearch changes. The ESP32-S3 build in turn leaves out
  `AutoResearchLowMemory.h`, which only boards with little memory compile.
- **Shared code needs one platform.** FastLED normalizes compiler differences, so
  code in `src/fl` that compiles on one platform is taken to compile on all. The
  PR's hosted run builds `uno` for it, and the nightly run covers the exceptions.
- **Reuse earlier work.** Leave fingerprint caching on, and use `--clean` only for
  a proven stale build: it throws away the compile work that takes most of the
  C++ suite's time.
- **Slow tests are skipped by default.** The browser tests and the lock recovery
  tests are marked `slow`, and no hosted run passes `--runslow`. Run the ones that
  cover your change yourself: `uv run pytest ci/tests/test_<name>.py --runslow`,
  without `-n`. For all of them, add `-m slow` to a run of `ci/tests`. Other tests
  skip when a tool or a setting is missing; `-rs` prints the reasons.
- **A test that fails only with `-n 8` shares something with another test.** Give
  each its own file or port, or mark **every** test that shares it `serial`. That
  mark only keeps the marked tests in one process; all others still run beside
  them. With `--runslow` it has no effect at all, so leave out `-n` there. Do not
  repeat the run until it passes.

## Stamp before you push

`prooft` records a lint pass in the commit message, bound to that exact commit.
Adding it later makes a new commit: the PR leaves the merge queue and its hosted
checks start again. On 2026-12-25 a missing stamp kept 14 finished PRs out of a
batch that was allowed to skip the queue.

- **New branch:** `./push` lints, stamps, pushes and opens the PR.
- **Open PR:** commit, run `prooft` without arguments, check the stamp, then
  `git push`. It rewrites only that last commit, so do it before the push. Never
  use `./push` there, because it force-pushes.
- **Only on Linux x86-64 with glibc.** `./push` refuses other systems. Plain
  `prooft` does not, and would record a Linux pass that never happened.
- **Check:** `prooft verify` must print `valid general/linux-x64/lint`. Read the
  text: it exits 0 even when the stamp is missing (forge-ci/prooft#37).

## Check for build files before you queue

`.coderabbit.yaml` asks for a maintainer's directive, on the PR or its issue, for
each change to a build file: build scripts and configuration, CI workflows,
compiler and linker flags, `src/fl/build/*` and `_build.cpp.hpp`. Treat version
floors in `pyproject.toml` the same way. List the PR's files with
`git diff --name-only --no-renames origin/master...<head>` before you queue it. If
one of these is among them, link the directive first.

The author account is no proof, because agents post from it too. An approving
review does not replace the directive either.

## Run checks side by side

- Lint, `ci/tests` and one build may run at the same time **in different
  worktrees**. Two builds in one worktree wait for the same lock and can fail
  tests that have nothing to do with the change.
- Run one large build at a time per machine: `nice`d, at most 12 jobs, and only
  with at least 25% of the CPU idle and 60 GB of memory available. Scale these
  numbers down on a smaller machine.

## One combined tree for several PRs

One full round on the merged result replaces a round for each PR. It also finds
conflicts between the PRs, which single runs cannot.

1. In a spare worktree, start at `origin/master` and add each PR head in the order
   you mean to land them. Use `git merge --squash <head>` and a commit for each,
   because GitHub squashes too, and stacked PRs can end up different otherwise.
   Write down every full SHA.
2. Run lint, `ci/tests`, `bash test --cpp` and the Windows cross build once on the
   result. Add `bash test --unit --debug-thin` on Linux: the queue runs the unit tests
   with these sanitizers, and `--cpp` alone does not. Run the slow Python tests too,
   without `-n`: `uv run pytest ci/tests -m slow --runslow`. Build the boards for the
   combined file list: write
   `git diff --name-only --no-renames origin/master <combined commit>` to a file and
   pass it to `uv run ci/changed_targets.py --changed-file <file> --boards`. That list
   counts AutoResearch as shared code, so add its builds from the table above if a PR
   changes it.
3. A head that changed afterwards is not covered. Compare each PR's head with the SHA
   that you wrote down. If one differs, repeat step 1 with the new heads. Only if
   `git diff <tested commit> <new combined commit>` is empty, as after adding a lint
   stamp, does the result still count. Comparing the two heads is not enough, because
   they may start from different states of `master`.
4. The batch may stop between two merges, so every tree on the way must work too. Run
   the tests that cover the changed code after each PR that shares files, or code it
   calls, with an earlier one. If such a tree fails, change the order or leave the PR
   out. A PR that shares nothing with the others needs no run of its own here.
5. If a PR drops out, the tested tree is no longer the one that lands. Build and
   test the smaller tree.

This proves the merged code. It does not replace the lint stamp on each head.

## When local proof replaces a hosted check

| PR | May it skip the queue? |
|---|---|
| Platform fix that passed on a real board | Yes, with the `attest-platform-fix` skill, which has its own list of checks |
| Any other single PR | No, use the merge queue. `agents/docs/workflow.md` names the emergencies |
| Several stamped PRs that one combined tree covers | Only when a maintainer asks to merge that batch past the queue. A request to test them together is not enough |
| A PR of such a batch with no lint stamp, with checks that run or have failed, or with open review threads | No |
| Build file without a directive, or a sketch outside `examples/AutoResearch` | No, ask the maintainer |

For a batch that a maintainer asked to merge past the queue:

1. Check that `master` is still the tested base. If it moved, compare the new merged
   tree with the tested one. Test again if anything but Markdown differs: build files,
   workflows and check settings change what the tests prove, just as code does.
2. Take the queued PRs of the batch out of the queue, all of them and before the first
   merge. A queued PR has to leave the queue before an admin merge anyway, and doing it
   one at a time starts queue runs that are outdated at once.
3. Merge in the tested order, without pauses, because each merge restarts the queue.
   Pin every head with `--match-head-commit`, and name the skipped checks on each PR.
4. Stop at the first PR that is refused, or if anything else lands in between. What
   has merged by then had no full round of its own, so run one on `master` at once and
   revert what fails. Send the rest through the queue.
5. Afterwards compare the tree of `master` with the tested one, and watch the
   `master` run to its end.

## Where every test still runs

Skipping a check on a PR only moves it:

- **Every day, on `master`:** every board build, the size, QEMU, AVR8JS and WASM
  workflows, the complete C++ suite with full sanitizers, and `ci/tests` without
  its slow tests. Until then only your local run covers most of `ci/tests`: PRs
  and the merge queue run a small selection.
- **Before a release:** the full sweep, with the same two suites, runs on the exact
  release commit. `release.yml` refuses to tag without it.
- **Never in CI:** Python tests marked `slow`, Windows programs (compiled but not
  run), and real boards. Name them in an attestation when they matter.
