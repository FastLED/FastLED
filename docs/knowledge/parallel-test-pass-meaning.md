---
type: concept
title: A runParallelTest pass does not always mean correct bytes
description: The AutoResearch parallel test checks received bytes for the first driver only, and skips that check for the PIO0 and PIO1 pair. Read rx_validation_attempted before you quote a pass as loopback evidence.
sources: ["#3675", "bad071837"]
status: active
---

# A runParallelTest pass does not always mean correct bytes

## The trap

`runParallelTest` answers `passed: true` when `show()` finished and the receive
check did not fail. `rx_validation_passed` starts as `true`, so a check that
never ran also counts as not failed.

The receive check is skipped when:

- the two drivers are `PIO0` and `PIO1`, where the test is about sharing
  resources;
- there is no receive channel;
- the first driver's pin is not the configured transmit pin.

When it does run, it checks the first driver only.

## How it showed up

A pass of the `PIO0` and `PIO1` pair was quoted as loopback evidence on #3899 and
had to be withdrawn. The lesson was recorded in commit bad071837.

## What to do instead

1. Quote `rx_validation_attempted` next to `passed`. If it is `false`, the run
   proves that the channels were created and that the shared `show()` finished,
   and nothing about the bytes.
2. Use a single-driver run for byte evidence, one per driver.
3. Name the evidence level from
   [driver-bringup-postmortems.md](../../agents/docs/driver-bringup-postmortems.md)
   when you report a result.

## Checks

- `examples/AutoResearch/AutoResearchRemoteRunParallelTest.cpp`:
  `is_rp_pio_pair`, `rx_validation_attempted` and the response fields.
