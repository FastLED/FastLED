---
type: concept
title: vector_fixed drops elements when it is full
description: fl::vector_fixed push_back() and emplace_back() do nothing when the vector is full, with no error. Use insert(end(), value), which returns false.
sources: ["#4571"]
status: active
---

# vector_fixed drops elements when it is full

## The trap

`fl::vector_fixed<T, N>` (an alias of `fl::FixedVector`) never allocates.
`push_back()` and `emplace_back()` check the capacity and return without adding
the element. Both return `void`, so the caller cannot tell.

## How it showed up

#4571 moved the RMT5 allocation ledger to a one-record `fl::vector_fixed`. A
dropped record there would mean hardware memory that nobody frees, so the PR
added explicit capacity checks (`ALLOCATION_LEDGER_FULL`).

## What to do instead

- When overflow matters, call `insert(end(), value)` and handle `false`, or
  compare `size()` with `capacity()` first.
- When the size comes from a constant that always fits, `push_back()` is fine.
- Do not write a new array-plus-count type to get a return value. The container
  already has one.

## Checks

- `src/fl/stl/vector.h`, `FixedVector`.
- `tests/unit/fl/stl/vector.cpp`: "Push back beyond capacity" and "Insert when
  full".
- `.coderabbit.yaml` asks reviewers to look for both mistakes.
