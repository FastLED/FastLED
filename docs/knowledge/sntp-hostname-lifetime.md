---
type: concept
title: SNTP keeps your hostname pointer
description: esp_sntp_setservername() stores the pointer and does not copy the string, so a hostname in a temporary or a destroyed object is read after it is gone. Keep it in static storage.
sources: ["#5725", "#5727"]
status: active
---

# SNTP keeps your hostname pointer

## The trap

`esp_sntp_setservername()` takes a `const char*` and keeps that pointer. lwIP
reads it again on every periodic poll, from the TCP/IP task. If the string lives
in an options struct, an `fl::string` or a worker context, it can be freed while
SNTP still uses it.

## How it showed up

`fl::net::WorldClock` (#5725) lets a sketch choose its time servers. The names
must outlive both the clock object and its worker, so the backend copies them
into a static buffer. The lesson was recorded with #5727. We have no record of a
crash on a board from this.

## What to do instead

Pass a string literal, or copy the name into static storage and pass that.

## Checks

- `src/platforms/esp/32/world_clock/world_clock_impl.cpp.hpp`:
  `SntpHostnameStore` and `startSntpServers()`.
- `src/platforms/esp/32/link/link_impl.cpp.hpp` passes string literals, which is
  also safe.
- The claim about lwIP comes from the comment in the first file. It was not
  rechecked against the lwIP source when this entry was written.
