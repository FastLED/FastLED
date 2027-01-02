---
type: concept
title: A sketch define must not change a class layout
description: A sketch can define SKETCH_HAS_LARGE_MEMORY or NO_CORRECTION before including FastLED, but the library is compiled without it. A member that depends on such a flag gives the two sides different object sizes.
sources: ["#5427"]
status: active
---

# A sketch define must not change a class layout

## The trap

The library and the sketch are separate translation units. A `#define` above
`#include <FastLED.h>` in a sketch does not reach the library's own files. If a
public class has a member inside `#if SKETCH_HAS_LARGE_MEMORY`, both sides
compile and link, but they disagree about the size of the object and where its
members are.

## How it showed up

#5427 added a cached colour adjustment to `CLEDController`. The PR's last
commit, "keep controller cache storage independent of sketch overrides", tied
the member to the platform only and added the layout test.

## What to do instead

1. Decide storage from the platform only, with macros a sketch does not set. See
   `src/platforms/color_adjustment_cache.h`.
2. Use the feature flag only for behaviour, inside a library `.cpp.hpp` file.
3. Test it with real headers in two translation units and without a precompiled
   header, one with the override and one without.

## Checks

- `ci/tests/test_cled_controller_layout.py` compares
  `sizeof(fl::CLEDController)` with and without the memory and correction
  overrides. Add a case there when you add a member behind a new flag. It covers
  the host build and only this class.
