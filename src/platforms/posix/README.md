# FastLED Platform: posix

POSIX helpers for networking in host environments (non‑Windows).

## Files (quick pass)
- `socket_posix.h`: Includes the system socket headers when `FASTLED_HAS_NETWORKING` is defined and the host is not Windows. It declares no wrappers; call the system functions directly (`::socket`, `::bind`, ...).
- `socket_posix.cpp.hpp`: Former passthrough wrappers, disabled with `#if 0`.

## Supported hosts and notes

- Linux, macOS, BSD-like environments with standard sockets.
- Keep socket operations non-blocking to avoid stalling render loops.
