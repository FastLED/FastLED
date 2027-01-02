---
type: concept
title: A cached link loses its executable bit and its date
description: zccache restores a linked file with an old modification time and without the executable bit. That shows up as `OSError ... return code 13` or as a stale artifact failure, not as a cache problem.
sources: ["#4213", "#4235", "#4424"]
status: active
stale_after: "zccache restores the mode and modification time of linked files"
---

# A cached link loses its executable bit and its date

## The trap

When zccache serves a linked test or example, it writes the bytes but not all
file attributes:

- **Executable bit.** The runner fails with "Unhandled python OSError ... return
  code 13". The 13 is the errno for "Permission denied", not an exit code.
- **Modification time.** The file looks older than its inputs. Ninja links it
  again on each build, or the stale artifact guard says the link failed.

A fresh link does not have the problem, so checking one file proves nothing.

## How it showed up

#4213 restored both after a build. Its first version ran only after a compile, so
a fully cached build still failed. #4235 and #4424 then added the same repair to
the single-test path and the example runner.

## What to do instead

1. For an unclear Meson error, set `MESON_FORCE_BACKTRACE=1` to see the real
   exception and path.
2. Check all files of that kind in the build directory, not one.
3. New code that starts a built executable calls `restore_executable_bits()`
   right before it does so. Do not rely on an earlier step.
4. Match `.dll`, `.so` and `.dylib`. The time repair once matched only `.dll` and
   did nothing on Linux.

## Checks

- `ci/meson/mtime_stabilizer.py`: `restore_executable_bits()` and
  `stabilize_dll_mtimes()`.
- `ci/tests/test_direct_test_exec_bit.py` and
  `ci/tests/test_example_runner_exec_bit.py`.
