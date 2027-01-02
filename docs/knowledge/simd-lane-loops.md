---
type: concept
title: A four-lane loop keeps a SIMD vector in memory
description: At -Os a `for` over four lanes in a scalar SIMD backend stays rolled and costs a load and a store per lane. Use FL_SIMD_LANE4, and check which backend the board really compiles before you tune one.
sources: ["#4299"]
status: active
---

# A four-lane loop keeps a SIMD vector in memory

## The trap

The scalar SIMD backends hold a vector as `u32 data[4]`. With
`for (int i = 0; i < 4; ++i)` the compiler keeps the loop at `-Os`, and a runtime
index forces the array to stay in memory. With a constant index the lanes stay
in registers.

There is a second trap. The file you edit may not be the one your board
compiles. The RP2350 is a Cortex-M33 with the DSP extension, so it uses
`src/platforms/arm/teensy/simd_arm_dsp.hpp`, not the fallback `simd_noop.hpp`.

## How it showed up

While working on #4216, two experiments were edits to `simd_noop.hpp`, measured
on an RP2350 that never compiled it, so both looked like they did nothing. #4299
found the right file and fixed all three backends. One packed multiply-add, for
the whole function:

| Target | Before | After |
|---|---|---|
| Cortex-M33 | 67 instructions, 60 B frame | 41 instructions, no frame |
| Cortex-M0+ | 107 instructions, 84 B frame | 82 instructions, 28 B frame |
| RV32IMAC | 21 instructions, 64 B frame | 14 instructions, no frame |

## What to do instead

1. Write lane operations with `FL_SIMD_LANE4(...)`. Do not fold them back into a
   loop.
2. Before tuning a backend, follow the `#if` chain in `src/platforms/simd.h` with
   the board's real compiler flags. A change that has no effect at all may be in
   a file the build excludes.

## Checks

- `src/platforms/shared/simd_lane4.h`: the macro, the reason and the numbers.
- `ci/tests/test_simd_dispatch.py`: which backend each target selects.
