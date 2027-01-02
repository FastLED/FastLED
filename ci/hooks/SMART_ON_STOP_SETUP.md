# Smart on_stop Hook

The Claude Code Stop hook is `ci/hooks/check-on-stop.py` (wired by the `HOOKS`
table in `ci/agent_config.py`). It needs no setup. It skips lint and tests
when nothing changed during the session.

## Problem

The Stop hook runs every time an agent session ends, even if:
- the agent made no code changes
- the agent made no changes during this session, and the tree was already dirty when it started

Lint and C++ tests are expensive, so the hook avoids them in those cases.

## How It Works

Session fingerprint, not a "last run" fingerprint:

1. `ci/hooks/check-on-start.py` records a fingerprint of `git status --porcelain`
   at session start in `.cache/session_fingerprint.json`
   (`SESSION_FINGERPRINT_FILE` in `ci/hooks/check-on-stop.py:40`).
2. When the session ends, `get_current_fingerprint()` computes the MD5 of the
   current `git status --porcelain` output.
3. `should_skip_hook()` (`ci/hooks/check-on-stop.py:250`) skips lint and tests
   when the current fingerprint equals the session-start fingerprint. If no
   session fingerprint exists, the hook does not skip (the repo was clean at
   session start, so any change is from this session).
4. Otherwise the hook runs lint and tests.

Example (the fingerprint changes only when the porcelain output changes):

```
Session start  -> fingerprint A (tree clean or already dirty)
Session end    -> same porcelain as at start -> fingerprint A -> skip
Session end    -> new modification           -> fingerprint B -> run
```

## Path Filtering

Inside a real run, the hook narrows the work (`classify_changes()`,
`ci/hooks/check-on-stop.py:152`). It looks at every dirty path in
`git status --porcelain`, including ones that were already dirty at start:
- `bash test --cpp` runs only when the changes touch `src/`, `tests/`,
  `examples/`, or top-level build files (`CMakeLists.txt`, `meson.build`,
  `meson_options.txt`).
- `bash lint` gets `--skip-meson` unless a `meson.build` or
  `meson_options.txt` is dirty.
- Lint and tests run in parallel; if lint fails, the tests are cancelled.
- Per-stage timings are written to stderr on each real run.

## Release After Repeated Blocks

A failing run exits 2, which blocks the stop. If the agent stops again
(`stop_hook_active`) and the working tree is still identical after
`MAX_IDENTICAL_BLOCKS` (2) blocks in that session, the hook releases the stop
with an "UNRESOLVED stop-hook failures" message. State is kept per session in
`.cache/stop_hook_blocks/`. Any edit ends the release, but the session-start
comparison above still applies.

**Limitation:** the fingerprint covers the `git status --porcelain` text, not file
contents. If a file was already dirty at session start, editing it again can leave
that text unchanged, and the hook then skips lint and tests. Run `bash lint` and
`bash test --cpp` yourself in that case.

## Messages

- `Skipping lint+tests (no changes during this session)` - fingerprint matches
  session start, hook skipped (`ci/hooks/check-on-stop.py:464`)
- `Running lint + C++ tests (...)` or `Running lint (...)` - hook running
  (`ci/hooks/check-on-stop.py:483`)
- `[stop-hook] FATAL: ...` - `git status --porcelain` could not run; the hook
  exits 2 rather than guess (`ci/hooks/check-on-stop.py:456-462`)

## Benefits

| Scenario | Before | After |
|----------|--------|-------|
| Agent makes no changes | Hook runs (wasted) | Hook skipped |
| Session only touches docs or config | Hook runs all tests | C++ tests skipped by path filter |
| Tree was dirty at start and the session changed nothing | Hook runs | Hook skipped |

## Troubleshooting

- Check that `.cache/session_fingerprint.json` exists. It is written by the
  session-start hook.
- Run `git status --porcelain` to see what the hook sees.
- Delete `.cache/session_fingerprint.json` to force the next stop to re-evaluate
  against a clean session baseline.
- Exit code 2 means lint or tests failed (stderr goes back to the agent).
