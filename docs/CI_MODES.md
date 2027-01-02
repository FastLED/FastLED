# CI modes (fractional CI pilot)

This is the first slice of [FastLED #4543](https://github.com/FastLED/FastLED/issues/4543).

## Which boards a change builds

FastLED normalizes its build environment, so CI assumes that code which
compiles on one platform compiles on all of them. A pull request therefore
builds the board it changed, not every board. The same rules apply to pull
requests, the merge queue and pushes to `master`:

| Changed files | Boards built |
|---|---|
| One platform's directory, e.g. `src/platforms/esp/32` | That platform's board only (files directly in `src/platforms/esp/` build `esp32s3` and `esp8266`) |
| Several platforms' directories | One board for each |
| Shared code: `src/fl`, any other `src/`, `examples/`, `src/platforms/shared`, `src/platforms/arm/common`, build files such as `library.json` and `CMakeLists.txt` | `uno` only |
| A path under `src/` that the table does not know | `uno` only |
| Docs, tests, CI and agent files; host-only code (`stub`, `wasm`, `posix`, `win`, `apple`) | None |

`uno` stands for shared code because it has the smallest toolchain and is the
platform least like the Linux host that runs the tests. Each board compiles
`Blink`, which builds the whole library.

The table is `ci/changed_targets.py`. The `boards` job in `ci-labels.yml` reads
it for every trigger, and so do the memory report and the ESP32-S3 bloat gate.
To change what a directory builds, edit that table; do not add path filters to
a workflow. To see the answer for a list of files:

```bash
uv run ci/changed_targets.py --changed-file changed.txt --boards
```

CI tests the merge result, not the branch alone: GitHub reads a pull request's
workflows from its merge commit, and every checkout uses that same commit. Do
not add `ref: ${{ github.event.pull_request.head.sha }}` to a checkout; on a
branch behind `master` it would run new workflows against old scripts.

**Nightly.** Every board, size, QEMU, AVR8JS, bloat and WASM workflow, plus the
Zephyr, bare ESP-IDF, extra-libs and clone-and-compile builds, runs on `master`
once a day. `ci/nightly_boards.py` starts them between 08:20 and 13:50 Pacific,
at most 12 at a time so pull requests and the merge queue keep their runners. It
skips any workflow that already passed on the same commit, so an unchanged green
`master` starts nothing. At 15:20 it reads the results. Failures go into one open issue
labeled `nightly-boards`, with the boards and the commits since each last
passed; the issue closes itself after a green night.

**What this gives up.** A compile error or a size increase on a platform the
pull request did not touch is found within a day, not on the pull request.
Add a `ci-platform:<board>` label when a change is likely to do that.

## Routine and full runs

Ordinary PR and `master` events skip the per-board and size workflows,
plus QEMU, WASM, AVR8JS, and ESP32-S3 bloat checks.
They run a named native unit smoke inventory from `ci/native_ci.py`, the small
Python color/CI guard smoke inventory, and the `CompileTests` examples, all on
Linux. Full native unit/Python breadth moves to `ci-full`. Run
`bash ci-native cpp` or `bash ci-native py` to inspect the exact smoke list.
The C++ targets are built together and run one at a time with
`./test --unit --exact-tests <target>...`; a failing one does not stop the others.
The list includes `fl_net_http_native_tls`, the only test that checks that HTTPS
rejects a bad certificate. It adds about 7 seconds, and it is compiled but empty
on Windows.
One Linux job runs all of it. The C++ smoke targets and the example gate share
one Meson build and its `fastled.so`. The job summary lists the unit tests, the
examples and the Windows build separately, and the examples run even when the
unit tests fail. The lint steps and the Python tests run beside the native
build as background steps. Each has its own log, and the step "Wait for the
background checks" fails the job if any of them failed. Routine runs on our own
servers also compile for Windows that way; full-suite runs do it after the
examples. GitHub-hosted runners are too small for all of this, so there the native
build starts after the checks and the Windows compile follows the examples.

**Skipped checks.** A check is skipped when none of its inputs has changed since
it passed on `master` (`ci/ci_skip.py`). For the C++ tests, the examples and the
Windows build, the inputs are the files that the compiler recorded, the scripts
that build and run them, the compiler and system headers, and the processor
(`ci/native_inputs.py`). A new, deleted or renamed source file always counts as a
change. The nightly run, manual runs and `ci-full` never skip.

**Windows.** CI has no Windows machines. `ci/cross_build.py` compiles and links
the FastLED library, the test runner, the unit tests and the example test for
Windows x64 on the Linux runner, with soldr's clang and mingw-w64. Routine and
merge queue runs build the smoke inventory; full runs (`--full`) build every
unit test and example. It also applies the parsed C++ lint rules (such as
`FL_NO_EXCEPT`) to the Windows branches of the sources. A source or link break
on Windows still fails the PR.
The binaries are never run, so CI does not catch a test that compiles for
Windows but fails there: wrong paths, file locking, threads, sockets, timing,
or a crash. Run `bash test` on a Windows machine to find those.

An internal PR labeled `ci-full` runs every job in the selector catalog. The
label buys one run: `ci-labels.yml` removes it as soon as it is applied, so
re-add it to request another.
It also re-runs complete native Linux and hosted Intel+Apple Silicon macOS unit
suites, the full Linux Python suite, and Linux/macOS example suites, and
compiles all of it for Windows, on the same merge result. `labeled`/`unlabeled` retrigger these
native wrappers without requiring another commit.
Two host-only labels sit between the routine smoke run and `ci-full`:
`ci-platforms-unit-test` runs the complete native unit suites on Linux and
hosted Intel + Apple Silicon macOS, the full Linux Python suite, the macOS
example suite and the full Windows compile, but no board, size, QEMU, AVR8JS, bloat
or WASM job. `ci-platforms-wasm` runs only the WASM tests (an alias of
`ci-test:wasm`). Both combine with any other label.
`workflow_dispatch` still runs an individual board workflow when explicitly
requested. Selected board/test and native unit/example workflows check out the
PR's merge commit, and labeled and unlabeled events recompute the selection without a new commit.

Run `bash ci-labels list --json` to see every exact `ci-platform:<board>`,
approved prefix label, and `ci-test:` family. `bash ci-labels expand 'ci-platform:esp*'` shows its
concrete build, size, QEMU, and bloat jobs; `bash ci-labels expand 'ci-platform:teensy41'` includes the
Teensy 4.1 size gate. `ci-test:qemu*`, `ci-test:wasm`, `ci-test:avr8js`, and
`ci-test:bloat` request independent longer-running suites. Multiple labels are additive. Unknown `ci-platform:` or
`ci-test:` names fail the CI board selection check. To update generated gates
after changing a board wrapper, run `bash ci-labels sync` and commit the
result. `bash ci-labels check` detects drift. Maintainers can run
`bash ci-labels labels-check` and `bash ci-labels labels-sync` to reconcile
the emitted catalog with GitHub labels. Existing `platform:` labels are
metadata and never select jobs. Fork PRs cannot execute board or selection
jobs.

`master` merges through a GitHub merge queue. `CI summary` in `ci-labels.yml`
is the one required check: on PRs it covers label and catalog validation and the
boards the change builds, and on `merge_group` it also covers the Linux native
smoke run, its Windows compile, Linux `CompileTests` against the exact merge
result, and a check for unresolved CodeRabbit threads. Fork PRs skip `validate`, so a green `CI summary`
on a fork PR does not confirm label or catalog validation. Add labels before
enqueueing to get broader PR coverage; labels do not expand the queue run.

One historical ordinary source-change PR used 128.89 runner-minutes across
20 PR workflows
([head `cd48ec4`](https://github.com/FastLED/FastLED/pull/4418)); the merged
`master` push used 903.95 runner-minutes across 99 workflows
([SHA `df106df`](https://github.com/FastLED/FastLED/commit/df106dfe6a2124c03143ef611c7d1174ea70f06c)).
Both figures sum positive Actions job `completed_at - started_at` for all
executed jobs with the event and SHA. They are historical routine-event costs,
not the denominator for the <10%-of-full acceptance metric. On one exact SHA,
an unlabeled Phase 1 PR event used 30.57 runner-minutes while its labeled
full sweep used 1011.14 runner-minutes (3.02%); that full sweep had one
ESP32-S3 timeout after its compilation succeeded, so it was not a full pass.
The selected native smoke subset further reduces routine cost, but remains a
measured candidate, not acceptance. The final exact-SHA ordinary PR and
`master` events must each use <10% of their matched *full* event's raw
runner-minutes for the pilot to be accepted. The full event
must prove every selected cell and every hosted Mac variant on that same SHA.
`tests/meson.build` currently names three serial tests, but only
`channel_driver_uart` is live; the custom streaming runner does not consume
Meson's `is_parallel` metadata. Keep smoke execution serial until selective
parallelism has RED→GREEN exclusion tests and peak-RSS/OOM evidence.

## Release attempts

`release.yml` is manual only. A version push, a green routine run, or an
individual board dispatch cannot tag. `RELEASE.md` has the commands; this
section says what they guarantee.

**The candidate is frozen, not `master`.** `ci/release_gate.py start` pins
the release commit on a `release-candidate/<version>-<sha>` branch. The full
sweep is dispatched on that branch, and the evidence check and the tag use
the same SHA, so ordinary merges no longer invalidate a finished sweep.

**One issue records the attempt.** `start` opens an issue labeled
`release-attempt` that states the version, candidate SHA, branch, required
workflows and expected artifacts. Each dispatch, release run (with its
evidence run IDs) and the final release is added as a comment. Only one
attempt can be open at a time. Running `start` again for the same commit
resumes it, and closing the issue abandons it.

The sweep covers every workflow in the board/test selector catalog plus the
complete Linux and hosted Intel and Apple Silicon macOS unit and example
suites; the Linux unit job also compiles all of it for Windows. `release.yml` refuses to tag unless:

- the issue is open, labeled, and names the candidate SHA it was given;
- every required job succeeded in a dispatch run on exactly that SHA;
- the branch still points at the candidate, which is still part of `master`;
- `master` still shows the candidate's version;
- the version's tag does not exist, or already points at the candidate.

It repeats all but the job evidence check immediately before the tag step.
That narrows, but cannot remove, the race with a push landing at that moment.

**Workflow changes during an attempt.** GitHub does not let `release.yml`'s
token tag a commit whose workflow files differ from `master`. If such a
change merges mid-attempt, `release_gate.py tag` creates the tag with the
maintainer's token after the same checks, and `release.yml` then publishes it.

**Registry crawler.** The package registry can publish a version as soon as
`library.json` on `master` shows it, before the tag exists. The tagged commit
has to be on `master`, because `bash release check` compares against tags
reachable from there, so the interval between the merge and the tag cannot be
removed. Keep it short: start the attempt as soon as the release PR merges.

## Gap: in-place upgrades keep deleted sources (FastLED #4704)

Every CI build, `uno_r4_wifi` included, compiles a clean checkout, so it
never sees a source file that an earlier release shipped and a later one
removed. Arduino compiles every `.c`/`.cpp`/`.S` under `src/`, and a user
who unpacks a new release over an old copy keeps those files. 3.10.6
renamed `src/fl/build/fl.system.sd+.cpp` to `fl.fs.sd+.cpp`. Overlaid on
3.10.5, both unity units defined `fl::FileSystem::beginSd(int)` and the
link failed. A deleted or renamed compiled source must now stay behind as
an empty tombstone, so the overlay overwrites the stale copy.
`release.yml` enforces this before tagging by running
`ci/check_released_sources.py`, which compares the candidate with the
previous release tag.
