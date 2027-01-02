---
type: index
title: FastLED knowledge base
description: What agents and contributors learned about this codebase the hard way, one concept per file.
status: active
---

# Knowledge base

Lessons that cost someone hours to find and that the next worker would otherwise
find again. One markdown file per concept, in this directory.

**If it can be a check, the check is the rule.** A concept explains why a check
exists and links to it. It never replaces one. History that teaches nothing for
the next change stays in its issue or PR.

## Finding an entry

Read the list at the end of this file: each line says what the concept tells
you. To search by symptom, error text or file name:

```bash
grep -rn "Permission denied" docs/knowledge/
```

These places stay where they are. Link to them, do not copy them here:

| Looking for | Read |
|---|---|
| Rules and how-to guides | [AGENTS.md](../../AGENTS.md) and [agents/docs/](../../agents/docs/) |
| Driver bring-up incidents, evidence levels | [driver-bringup-postmortems.md](../../agents/docs/driver-bringup-postmortems.md) |
| Step-by-step procedures | [.agents/skills/](../../.agents/skills/) |
| Quick notes taken during a task, not reviewed or indexed | [lessons.md](../../agents/tasks/lessons.md) |

`lessons.md` is the inbox and this directory is the reference. When a note there
would help someone on a different task, recheck it against the code and write a
concept.

## Format

Each file starts with flat `key: value` frontmatter between `---` lines:

| Key | Content |
|---|---|
| `type` | `concept`. Required. |
| `title` | One line. Required. |
| `description` | What the reader learns, in one or two sentences. Required. It becomes the line in the list below. |
| `sources` | The PRs, commits or issues behind the finding, as `["#1234"]`. |
| `status` | `active` or `retracted`. |
| `stale_after` | Optional. A date or an event after which the finding must be rechecked. |

Quote a `title` or `description` that holds ` #`: YAML ends a plain value there.

The body has three parts: **The trap** (what goes wrong and why), **How it showed
up** (the real case, with its PR) and **What to do instead**. Add **Checks** with
the code path, test or command that can recheck each claim. If you could not
verify something, say so in the text.

## Adding an entry

1. Search the list and the places above first. Correct an existing concept
   rather than add a second one.
2. Write the file, named after the topic (`usb-serial-not-tty.md`).
3. Run `uv run --no-sync python ci/lint/knowledge_base.py --fix`. It writes the
   list below from the frontmatter. Do not edit the list by hand.
4. Run `bash lint`. It fails when a file has no frontmatter, a required key is
   empty, or the list does not match the files (`ci/lint/knowledge_base.py`).

Write a lesson about a code change in its own PR after the code has merged and
the result is known, so it can quote what really happened. A normal PR review is
enough. When two PRs collide on the list, rebase and run `--fix` again.

Do not put private paths, device serials, network names, email addresses or
credentials in an entry.

## Correcting and retiring an entry

1. Each claim names what can recheck it: the code path, the check, a CI run or a
   command.
2. A correction changes the same file and adds its evidence to `sources`. It
   replaces the wrong text, so a file never contradicts itself.
3. Remove a claim that is wholly wrong. If the whole concept is wrong, set
   `status: retracted`, start `description` with "Retracted:", and say why in one
   line with the evidence.
4. Use `stale_after` for a claim that is right now but can change. When it is
   due, recheck the claim, then update it, or delete the file if it no longer
   teaches anything.
5. After any change to a title or description, and after deleting a file, run the
   `--fix` command and `bash lint` from "Adding an entry". Lint fails until the
   list matches the files.

## Concepts

<!-- concepts: generated, `ci/lint/knowledge_base.py --fix` writes this list -->
- [A cached link loses its executable bit and its date](cached-link-attributes.md): zccache restores a linked file with an old modification time and without the executable bit. That shows up as `OSError ... return code 13` or as a stale artifact failure, not as a cache problem.
- [gpio_set_direction disconnects a peripheral from its pin](gpio-direction-resets-rmt-routing.md): On classic ESP32, enabling a pin's output with gpio_set_direction() routes the pin back to plain GPIO, so RMT transmits into nothing. Change only the input or output enable bit.
- [A runParallelTest pass does not always mean correct bytes](parallel-test-pass-meaning.md): The AutoResearch parallel test checks received bytes for the first driver only, and skips that check for the PIO0 and PIO1 pair. Read rx_validation_attempted before you quote a pass as loopback evidence.
- [A second client on a serial port connects but is dead](second-rpc-client.md): When one process already holds a board's port, a second RPC client opens it without an error and every call times out. It looks like bad firmware. Release the first client before starting another.
- [A four-lane loop keeps a SIMD vector in memory](simd-lane-loops.md): At -Os a `for` over four lanes in a scalar SIMD backend stays rolled and costs a load and a store per lane. Use FL_SIMD_LANE4, and check which backend the board really compiles before you tune one.
- [A sketch define must not change a class layout](sketch-defines-and-class-layout.md): A sketch can define SKETCH_HAS_LARGE_MEMORY or NO_CORRECTION before including FastLED, but the library is compiled without it. A member that depends on such a flag gives the two sides different object sizes.
- [SNTP keeps your hostname pointer](sntp-hostname-lifetime.md): esp_sntp_setservername() stores the pointer and does not copy the string, so a hostname in a temporary or a destroyed object is read after it is gone. Keep it in static storage.
- [vTaskDelete does not run C++ destructors](task-delete-no-unwind.md): A FreeRTOS task that deletes itself inside a lock scope keeps the lock forever, and a local shared_ptr leaks. Leave every scope and reset handles before vTaskDelete(nullptr).
- [A tty path does not identify a board](usb-serial-not-tty.md): A /dev/ttyACM number can move to another board after a reset or a flash, so a stored path can flash the wrong one. Select boards by USB serial with SER=.
- [vector_fixed drops elements when it is full](vector-fixed-full.md): fl::vector_fixed push_back() and emplace_back() do nothing when the vector is full, with no error. Use insert(end(), value), which returns false.
<!-- /concepts -->
