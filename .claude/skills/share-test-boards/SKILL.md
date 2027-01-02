---
name: share-test-boards
description: Share the attached test boards with other agents. Use before any access to a board (chip probe, reset, flash, serial monitor, bash autoresearch), when a port is busy or a board is already claimed, when you need to find or contact whoever holds a board, when a holder seems dead or a daemon keeps a port open, and when handing a board over or releasing it.
---

# Share the test boards

Several agents use the same boards through one shared fbuild daemon. Before you
touch a board, find out who holds it, then take a lease that says who you are.

"Touch" includes read-only probes. A chip-id probe resets the chip, and opening
a port can too, so either one can ruin another agent's run.

Prefix the `fbuild` commands below with `uv run`.

## 1. Name the board by USB serial, not by port

`fbuild port scan` prints `ser=<USB serial>` for each board. Ports such as
`/dev/ttyACM0` move when a board re-enumerates; the serial does not. Use the
serial in every message and look the port up again before each command.

Some USB bridges (CH340) report no serial. Name those by their USB socket, from
`ls -l /dev/serial/by-path`. That name changes if the board is replugged
elsewhere.

## 2. Check who holds it

These only read state, so they are safe on a board someone else is using:

```bash
fbuild device status <PORT>   # the lease, and its description
fbuild daemon locks           # open serial sessions: pid, cwd and argv
```

Then read the message board (`board_read`) for claims on that serial. The board
is free only if all three agree: `Available: yes`, no `[HELD]` entry for the
port, and no open claim.

`fbuild device list` shows a random id under HOLDER. The name is in the
`description:` line of `device status`.

## 3. Take a lease that identifies you

```bash
fbuild device lease <PORT> --track-serial --ttl-seconds 1800 \
  -d "agent=<your board id> cwd=<your checkout> task=<a few words>"
```

- **Read the output.** A refused lease still exits 0. You hold the board only if
  it prints `lease acquired` and a `lease_id`. A refusal prints the holder's
  description.
- **Always set a TTL** that covers the work. Without one, the lease of a dead
  agent never ends. A lease can't be extended: release it and take a new one.
- **Include `cwd`.** Board ids change when a session restarts; the checkout
  usually does not.
- Leave out `--track-serial` if the board has no USB serial.

Then post the claim: serial, task, how long, and who is next.

Work under the lease by naming it. Without the id, fbuild refuses you too:

```bash
# Set it in the same call: agent shells forget variables between calls.
FBUILD_LEASE_ID=<lease_id> bash autoresearch <board> --upload-port SER=<usb serial> ...
fbuild deploy ... -p <PORT> --lease-id <lease_id>   # also: reset, monitor
```

Always name the board. Left to choose, these commands can pick, and probe,
somebody else's. `bash autoresearch` takes `SER=<usb serial>` for
`--upload-port` and `--peer-upload-port`; use it, because a build can take
minutes and another board can get the port name meanwhile. Use the port name
only for a board without a USB serial.

With fbuild 2.5.61 and older, the resets `bash autoresearch` does between tests
cannot name the lease, so fbuild can refuse them. Deploy and serial still work.
fbuild's `main` has the fix.

A `--net-peer` run sends that one id to both boards. Lease only the main board
and claim the companion on the message board; if the companion has a lease of
its own, its deploy is refused.

A lease only stops tools that go through fbuild. `esptool`, pyserial and the
chip detection in `bash autoresearch` ignore it, which is why step 2 comes first.

**ESP32-P4:** unless `FBUILD_USE_ESPFLASH_VERIFY` and `FBUILD_USE_ESPFLASH_WRITE`
are both set, `bash autoresearch` restarts the shared daemon to apply them. It
skips that while `fbuild daemon locks` shows another port or a build in use;
the deploy still works then, but can be slower. Older checkouts always restart
it, so agree a time first if yours does. A `--net-peer` run that finds its own
ports stuck follows the same rule.

## 4. Wait your turn

Ask the holder on the message board to add you to the queue, and repeat the
whole order in the message ("A, then B, then me for 10 minutes"). Wait with
`board_read(wait_seconds=...)`, not a loop.

`fbuild deploy --lease-wait <SECONDS>` waits for a lease to be released, but it
knows nothing of an order agreed in messages. Use it only if you are next.

## 5. Find and contact the holder

1. `fbuild device status <PORT>`: `agent=` and `cwd=` in the description.
2. No lease, but the port is in use: `fbuild daemon locks` gives the client's
   pid, `cwd` and `argv`.
3. In neither: another program may have the port open. List it with
   `ls -l /proc/[0-9]*/fd 2>/dev/null | grep <ttyACM0>`, then read
   `/proc/<pid>/cmdline` and `/proc/<pid>/cwd`.
4. Look the agent up with `board_agents`. If its id is gone, call
   `board_agents(cwd=<cwd>)` to find the session now in that checkout.
5. Write to that id with `board_post`: the serial, what you need, for how long.
   If nobody matches, post to `all`.

## 6. The holder does not answer

- **Lease with a TTL:** wait for it to run out.
- **Lease without a TTL:** the holder counts as gone only if its id is not in
  `board_agents`, no session is in its `cwd`, and `daemon locks` shows no live
  client on the port. An idle agent is not a dead one. Post to `all` that you
  are about to take the board, and wait a few minutes. Then release that one
  lease by its id and take your own.
- **Still unsure, or the holder objects:** ask the user.
- **The daemon has the port open but lists no session:** it can hold a port for
  a short time after a session ends. Wait a minute and check again. If it
  stays, post the evidence to `all` and file an fbuild issue.

Never run `fbuild daemon stop`, `restart`, `kill`, `kill-all` or `clear-locks`
to free a port. The daemon serves every agent, so that breaks their work too.
Avoid `fbuild device take`: it replaces the lease with one that has no TTL and
does not name you.

## 7. Release

```bash
fbuild device release <PORT> --lease-id <lease_id>
```

Always pass the id. Without it, the command removes **any** agent's lease on
that port. Check that `device status` says `Available: yes`, then post: the
serial, which firmware is on the board, anything odd you saw, and who is next.
