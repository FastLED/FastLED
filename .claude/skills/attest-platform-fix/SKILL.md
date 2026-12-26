---
name: attest-platform-fix
description: Prove a platform fix on real hardware from Linux through fbuild, record that proof on the pull request, and merge it past the merge queue without the remaining CI. Use when a driver, board or chip-specific fix builds, deploys and passes on an attached board, when someone asks to attest, fast-track or force-merge a platform fix, or when a hardware-tested PR is stuck waiting for CI runners. Not for sketches other than AutoResearch, workflow or build-system changes, or anything not run on a board.
argument-hint: [PR number]
---

# Attest and merge a platform fix

$ARGUMENTS

A platform fix that **builds and deploys from Linux through fbuild and passes on
a real board** is proven better by that run than by hosted CI, which has no
boards. Record the proof on the pull request, then merge it with `--admin`. This
skill is the maintainer's standing permission to do that, and only when every
rule below holds.

## What qualifies

All of these:

- The change fixes chip, board or driver behaviour, and the attached board runs
  the changed code. A successful build alone is not enough.
- The board test would fail without the fix. Show the "before" result, or say why
  it cannot be shown.
- The full, clean head commit of the PR was tested. Any later push cancels the
  attestation.
- Local lint passes on that commit, recorded with a `prooft` stamp before the push
  (see `agents/docs/local-ci.md`). `bash test --cpp` also passes if the change
  touches code that other platforms compile, meaning anything in `src/` outside that
  platform's own directory.
- If the change touches anything in `ci/`, all of `ci/tests` passes on that commit
  too (`uv run pytest ci/tests -n 8 --dist loadgroup`), and `Host checks` gives the
  result as `ci/tests: <passed>/<total>`, without the skipped tests. PR and merge
  queue CI run only a small part of those tests, so nothing else would notice a
  failure before the nightly run. Read the reasons for skipped tests (`-rs`) and
  run each skipped test that covers your change before you attest; some need a tool
  or a setting that the reason names. Run the tests marked `slow` separately:
  `uv run pytest ci/tests -m slow --runslow`, about 3 minutes. Give that result as
  `ci/tests slow: <passed>/<total>`.
- No reviewer has requested changes, and no review thread is open.
- No CI check has failed on that commit, not even one that passed when it was
  repeated. The skill skips checks that are waiting, never ones that failed. If the
  log shows a runner or network fault, say so in the attestation and pass
  `--infra-failure "<check name>"` to the checker. It refuses a name that failed
  more than once, because one of them may be real.
- The branch is in this repository, not a fork. Its test scripts run on the bench
  computer, so read them before you run them.
- The PR may change only `src/`, `tests/`, `examples/AutoResearch/`,
  `ci/autoresearch/`, `ci/tests/`, `docs/` and `agents/docs/`. Everything else
  uses the merge queue: other sketches, `.github/`, other CI code, build files in
  any directory (everything that is not C, C++, assembly, Python or Markdown, plus
  Python outside `ci/`, `_build.*`, `src/fl/build/`, `ci/tests/conftest.py` and the
  AutoResearch scripts that write `platformio.ini`), dependency or version bumps,
  and releases.

The checker in step 7 enforces what GitHub can tell: the changed files, reviews,
threads, failed checks, newer changes on `master`, and the form of the attestation.
**You must check the rest yourself**, because it cannot:

- that the board ran the changed code, and that the test fails without the fix;
- that `Deploy`, `After` and the lint and C++ results in `Host checks` are real passes;
- that `prooft verify` finds a valid lint stamp;
- that skipped tests which cover the change were run;
- that a check excused with `--infra-failure` failed because of a runner or network fault;
- that no allowed file holds a version bump, such as `FASTLED_VERSION` in `src/FastLED.h`;
- that `Not covered` is complete.

## Steps

1. Run the checker from step 7 first. It may still list a missing or outdated
   attestation and a newer `master`, because the next steps fix those. If it lists
   anything else, fix that first or use the merge queue.
   Find the board with `fbuild port scan`. Claim it if other sessions share the
   machine, and select it by serial number, because port names move.
2. Merge current `master` into the branch, because nothing else tests the merged
   result. Stamp that commit with `prooft`, then push it. Check out that commit; `git status --porcelain` must print
   nothing.
3. Build, deploy and test with `bash autoresearch <board> --<driver>`. It uses
   `fbuild build` and `fbuild deploy`. Never call a flash tool directly.
4. Test the case the PR fixes, and one ordinary case that worked before. Compare
   the received data byte by byte where a loopback exists.
5. Run the C++ and Python tests if they are needed.
6. Post the attestation as a PR comment, in the format below. Its author needs the
   maintain or admin role.
7. Check it: `uv run python .agents/skills/attest-platform-fix/scripts/check_attestation.py <PR>`.
   It prints the merge command only if the rules it can check hold.
8. Read the evidence once more and run that command at once. It pins only the
   commit. A new review, a failed check or a change on `master` after the check
   would go unnoticed, so repeat step 7 if any time has passed.
9. Confirm that the PR merged and its issue closed. Watch the next `master` run:
   if it fails because of this change, fix or revert it right away.

An admin merge restarts whatever the merge queue is testing. If an entry is about
to finish, let it. Merge several attested PRs together rather than one at a time,
and take all of them out of the queue before the first merge.

## Attestation format

```
## Hardware attestation
Commit: <full 40-character SHA>
Tree: clean
Board: <chip, revision and fbuild environment>
Commands: <the exact commands>
Deploy: <result>
Before: <failing result without the fix>
After: <passed/total, with units>
Host checks: <lint, and tests passed/total or why they were not needed; for changes in ci/ also ci/tests: 3214/3214; ci/tests slow: 111/111>
Not covered: <chips, drivers and cases that were not run>
```

Keep each field on one line and use it once, because the checker reads only that
line. To withdraw an attestation, change its title to
`## Hardware attestation (withdrawn)`. Do not delete the comment or its title: then an
older attestation of the same commit counts again. If somebody other than its author
edits a newer comment of a maintainer, the checker refuses until there is a new
attestation.

Leave out serial numbers, user names and local paths. Report failed and repeated
runs too. A result that only passes on a retry is a failure to investigate, not an
attestation. `Not covered` must name every other chip that shares the code.
