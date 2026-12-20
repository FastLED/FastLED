"""Bounded completion-identity experiment for #5593. See docs/target-verification.md.

A has taken the slot's semaphore. Another installed channel keeps the ISR alive.
The ISR can pause before object lookup, not between lookup and give. One A event
(or a prefix of its delivery), one optional real B completion, one final poll.
"""

from collections.abc import Iterator
from itertools import combinations


_TASK = ("timeout", "stop", "mask", "delete", "install", "takeB", "startB")
_OLD = ("rawA", "snapshotA", "giveA")


def schedules(done: bool) -> Iterator[list[str]]:
    task = _TASK + (("endB",) if done else ())
    for length in range(len(_OLD) + 1):
        for positions in combinations(range(len(task) + length), length):
            events = iter(task)
            old = iter(_OLD)
            yield [
                next(old) if i in positions else next(events)
                for i in range(len(task) + length)
            ] + ["pollB"]


def poll(trace: list[str], stop_final: bool, drain: bool) -> bool | None:
    """Return poll result, or None for schedules excluded by the model."""
    enabled = True
    stopped = raw = snapshot = False
    token: bool | None = False  # None means no channel object.
    for event in trace:
        if event == "timeout":
            if token:
                return None
        elif event == "stop":
            stopped = True
        elif event == "mask":
            enabled = False
        elif event == "delete":
            if drain and snapshot:
                return None
            token = None
        elif event == "install":
            token = True
        elif event == "takeB":
            token = False
        elif event == "startB":
            raw, enabled = False, True  # Clear status, not an ISR's local copy.
        elif event == "rawA":
            if stopped and stop_final:
                return None
            raw = True
        elif event == "snapshotA":
            if not (raw and enabled):
                return None
            snapshot = True
        elif event == "giveA":
            snapshot = raw = False
            if token is not None:
                token = True
        elif event == "endB":
            if snapshot:
                return None  # The same ISR cannot reenter.
            token = True
        elif event == "pollB":
            return token
        else:
            raise ValueError(event)
    raise ValueError("missing poll")


def check(stop_final: bool, drain: bool) -> None:
    false_done = genuine = total = 0
    witness: list[str] | None = None
    for done in (False, True):
        for trace in schedules(done):
            result = poll(trace, stop_final, drain)
            if result is None:
                continue
            total += 1
            if result and done:
                genuine += 1
            elif result:
                false_done += 1
                if trace.index("giveA") > trace.index("startB"):
                    witness = trace
    print(f"{stop_final=} {drain=} {total=} {false_done=} {genuine=}")
    if witness:
        print(" -> ".join(witness))
    if not genuine or bool(false_done) != (not (stop_final and drain)):
        raise SystemExit("unexpected completion result or missing positive control")
    if false_done and not witness:
        raise SystemExit("missing post-start witness")


if __name__ == "__main__":
    for final in (False, True):
        for joined in (False, True):
            check(final, joined)
