---
type: concept
title: A second client on a serial port connects but is dead
description: When one process already holds a board's port, a second RPC client opens it without an error and every call times out. It looks like bad firmware. Release the first client before starting another.
sources: ["#4252"]
status: active
---

# A second client on a serial port connects but is dead

## The trap

The AutoResearch harness holds the board's port. A script it starts can open the
same port without an error, but gets no replies. `RpcBench.call()` turns a
timeout into `None`, so the caller reads it as an answer from the firmware.

## How it showed up

A run reported "deployed firmware schema does not contain rpSpiLoopback" for a
board that has that method. The transport had failed, not the build. Since #4252
the `RpcBench` constructor sends one `ping` and raises an error when nothing
comes back.

## What to do instead

1. In the harness, release the port before starting a script that opens it:
   `await _release_harness_port(ctx)`.
2. Treat "connected but never answered a liveness probe" as a port that is in
   use. Look for the other client before you look at the firmware.
3. In new RPC code, keep "no reply" and "the reply was an error" apart. An error
   reply proves that the transport works.

Why the second connection is accepted at all was not explained in #4252.

## Checks

- `ci/autoresearch/rpc_bench.py`, `_verify_transport_round_trips()`.
- `ci/autoresearch/phases.py`, `_release_harness_port()`.
- `ci/tests/test_rpc_bench_liveness.py`.
