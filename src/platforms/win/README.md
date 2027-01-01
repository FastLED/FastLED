# FastLED Platform: win

Windows‑specific networking helpers.

## Files (quick pass)
- `socket_win.h`: Normalizes POSIX‑style socket API on Windows (Winsock2). Provides typedefs, constants, and wrappers (`socket/bind/connect/...`) plus init/teardown helpers.
- `socket_win.cpp.hpp`: Implementation.

## Behavior and constraints
- Requires Winsock initialization (e.g., `WSAStartup` via helper) and cleanup; wraps errors to POSIX‑like errno values (e.g., `EWOULDBLOCK`).
- Mirrors POSIX calls for cross‑platform code while respecting Windows differences (e.g., `closesocket` vs `close`).

## Winsock initialization sequence

Before using any socket functions on Windows:

1. `fl::socket()` calls `fl::initialize_winsock()` (which calls `WSAStartup`) for you; call it yourself only if you need Winsock before creating a socket.
2. Use the POSIX‑style wrappers (`socket/bind/connect/send/recv`, etc.).
3. On shutdown, call `fl::cleanup_winsock()`.

Limitations vs POSIX:

- File descriptors are not interchangeable with CRT file handles; use the wrapped `fl::close()` (which calls `::closesocket`, `socket_win.cpp.hpp:225`) rather than the CRT `close()`.
- Non‑blocking and error codes map to POSIX‑like values, but not all errno values are identical. Check for `EWOULDBLOCK`/`EINPROGRESS` via wrapper helpers.
