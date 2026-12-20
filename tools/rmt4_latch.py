"""Pilot B: uv run python tools/rmt4_latch.py [--early]

Bounded abstraction of channel_driver_rmt4.cpp.hpp at 321bc5eb7d. One slot,
two pins, nonempty frames. Each step is one accepted acquireChannel, one
poll observation on a single state or one logical tick. No queue semantics.
Poll order is overapproximated. Completion and timeout are nondeterministic
observations, not a model of the SDK clock or timeout threshold. A late
refill seen before or after the completion check leads to the same abort.
Assume stop/uninstall quiesces the old ISR and completion belongs to the
current TX. Stale callbacks after uninstall are outside this model.

Progress is conditional: a TX must eventually complete or abort, time must
advance and the engine must poll after expiry before a full counter period.
With those assumptions each hold can be released. No fairness proof.
To replay on hardware, force a late refill or timeout, submit the other pin
and retry the first immediately. Trace allocation, idle-low and release;
measure the last falling edge to the next rising edge on each pin, with
flash stalls, delayed polls and normal completion as controls. The model
neither establishes an electrical low interval nor resolves #5524.
"""

import argparse
from collections import deque
from dataclasses import dataclass, replace
from typing import Iterator


RESET = 2
DEPTH = 10
MASK = 2**32 - 1


@dataclass(frozen=True)
class State:
    now: int = MASK  # unbounded reference clock; micros() wraps on first tick
    slot: int | None = None  # normal latch keeps slot; abort frees it
    starts: tuple[int | None, int | None] = (None, None)

    def hold(self, pin: int, start: int | None) -> "State":
        a, b = self.starts
        return replace(self, starts=(start, b) if pin == 0 else (a, start))


def events(state: State, early: bool) -> Iterator[tuple[str, State]]:
    yield "tick", replace(state, now=state.now + 1)
    for pin, start in enumerate(state.starts):
        if start is not None:
            # poll: resetWaitStarted bypasses the shared late-refill flag.
            elapsed = ((state.now & MASK) - (start & MASK)) & MASK
            threshold = RESET - 1 if early and state.slot != pin else RESET
            if elapsed >= threshold:
                released = state.hold(pin, None)
                if state.slot == pin:
                    released = replace(released, slot=None)
                yield f"release {pin}", released
        elif state.slot is None:
            # acquireChannel: reject same-pin use even after deconfigureChannel.
            yield f"submit {pin}", replace(state, slot=pin)
        elif state.slot == pin:
            held = state.hold(pin, state.now)
            yield f"done {pin}", held
            for reason in ("timeout", "late refill"):
                yield f"{reason} {pin}", replace(held, slot=None)


def explore(early: bool) -> None:
    initial = State()
    queue: deque[tuple[State, tuple[str, ...]]] = deque([(initial, ())])
    seen = {initial}
    edges = 0
    reused = False
    while queue:
        state, trace = queue.popleft()
        if len(trace) == DEPTH:
            continue
        for event, target in events(state, early):
            edges += 1
            path = (*trace, event)
            for pin, start in enumerate(state.starts):
                if start is None:
                    continue
                if target.starts[pin] is None and state.now - start < RESET:
                    raise SystemExit(
                        "early release enables retry: " + " -> ".join(path)
                    )
                if state.slot != pin and target.slot == pin:
                    raise SystemExit("reserved pin acquired: " + " -> ".join(path))
                if state.slot == 1 - pin and target.starts[pin] is None:
                    if target.slot != state.slot:
                        raise SystemExit("other slot lost: " + " -> ".join(path))
                    reused = True
            if target not in seen:
                seen.add(target)
                queue.append((target, path))
    if not reused:
        raise SystemExit("unknown: did not exercise abort latch with reused slot")
    print(f"bounded pass: depth {DEPTH}, {len(seen)} states, {edges} edges")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--early", action="store_true", help="inject early release")
    explore(parser.parse_args().early)
