---
type: concept
title: A tty path does not identify a board
description: A /dev/ttyACM number can move to another board after a reset or a flash, so a stored path can flash the wrong one. Select boards by USB serial with SER=.
sources: ["#4823", "#5740", "#4226"]
status: active
---

# A tty path does not identify a board

## The trap

The kernel numbers serial devices in the order they appear. A board that resets
or is flashed can come back as `/dev/ttyACM1` instead of `/dev/ttyACM2`. With one
board the run fails with "port is busy or doesn't exist", which looks like a dead
board. With two boards the old path can now be the other board.

## How it showed up

Unattended two-board runs failed on a stored path while the board was healthy
under a new number (recorded in
[lessons.md](../../agents/tasks/lessons.md)). #4823 made AutoResearch follow a
board after a flash, and #5740 added selection by USB serial.

## What to do instead

1. Run `fbuild port scan` to get the USB serial.
2. Pass `SER=<usb serial>` to `--upload-port` and `--peer-upload-port`. An absent
   serial stops the run and lists what is attached.
3. Keep the serial through a build and resolve it to a path only right before
   use. The path can change while the firmware compiles.
4. Before you call a board dead, scan again. Boards disappear for a few seconds
   while they are flashed.

## Checks

- `ci/autoresearch/args.py`: `upload_serial`, `peer_upload_serial`,
  `deploy_port`.
- `ci/util/port_utils.py`: `find_port_by_serial()`.
- `ci/tests/test_port_follow_serial.py`.
- [hardware-autoresearch.md](../../agents/docs/hardware-autoresearch.md) has the
  commands.
