---
type: concept
title: vTaskDelete does not run C++ destructors
description: A FreeRTOS task that deletes itself inside a lock scope keeps the lock forever, and a local shared_ptr leaks. Leave every scope and reset handles before vTaskDelete(nullptr).
sources: ["#5548", "#5725", "#5727"]
status: active
---

# vTaskDelete does not run C++ destructors

## The trap

`vTaskDelete(nullptr)` never returns to the calling function, so the stack is
not unwound. An `fl::lock_guard` in scope never unlocks, and a local
`fl::shared_ptr` never drops its reference. The next caller that takes the same
mutex waits forever.

## How it showed up

- #5725 (`fl::net::WorldClock`): review found the worker calling
  `vTaskDelete(nullptr)` while it held `ctx->mMutex`. The fix releases the mutex
  first.
- #5548 (`fl::net::Link`): the worker entry function resets its own
  `fl::shared_ptr` before it deletes the task, for the same reason.

## What to do instead

1. Do the locked work in an inner scope, set a local `finished` flag, and delete
   the task after the scope has closed.
2. Call `reset()` on every local smart pointer before `vTaskDelete(nullptr)`.
3. Prefer a small entry function that calls the real loop and then deletes the
   task. The loop's locals are destroyed when it returns.

Deleting another task with `vTaskDelete(handle)` does not unwind that task's
stack either. Ask it to stop and let it exit by itself where you can.

## Checks

- `src/platforms/esp/32/world_clock/world_clock_impl.cpp.hpp`, `workerEntry()`:
  the `finished` flag and `ctx.reset()`.
- `src/platforms/esp/32/link/link_impl.cpp.hpp`, `workerTaskEntry()`: the small
  entry function.
- No lint enforces this. Check it in review.
