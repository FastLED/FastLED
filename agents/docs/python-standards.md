# Python Code Standards

## Type Annotations
Use modern PEP 585 and PEP 604 type hints (Python 3.10+ native syntax):
- Use `list[T]`, `dict[K, V]`, `set[T]` instead of `List[T]`, `Dict[K, V]`, `Set[T]`
- Use `X | Y` for unions instead of `Union[X, Y]`
- Use `T | None` instead of `Optional[T]`
- No need for `from __future__ import annotations` (works natively in Python 3.10+)

## Structured Return Types
Prefer `@dataclass` over tuples and dicts for function return types:
- Correct: Return a `@dataclass` with named fields (e.g., `CompileResult(success=True, error_output="")`)
- Avoid: Returning `tuple[bool, str]` or `dict[str, Any]` -- unnamed fields are error-prone and hard to read
- Named fields are self-documenting, support IDE autocomplete, and make refactoring safer
- Exception: Single-value returns or well-established conventions (e.g., `divmod`) don't need a dataclass

## No `Any`, no untyped dictionary access
`bash lint` runs basedpyright with `reportAny` and `reportExplicitAny` over `ci/`
(`ci/lint/basedpyright_any.py`), so a value typed `Any` is a lint error:
- Parse JSON into a `@dataclass` at the boundary. Read fields with the typed
  helpers in `ci/util/json_types.py` (`load_json`, `as_object`, `get_str`,
  `get_object`, ...), never `json.loads(text)["a"]["b"]`
- Use `JsonObject` (`dict[str, JsonValue]`) instead of `dict[str, Any]`
- Type argparse results with a `Namespace` subclass:
  `parser.parse_args(argv, namespace=_Args())`
- At an untyped library boundary, `cast` once to the real type
- Amnesty: `# pyright: ignore[reportAny]` with a reason, or the pre-existing
  violations in `ci/basedpyright.baseline.json`, which only shrinks. Never add
  entries to it by hand

## Exception Handling - KeyboardInterrupt
- **CRITICAL**: NEVER silently catch or suppress `KeyboardInterrupt` exceptions
- When catching broad `Exception`, ALWAYS explicitly re-raise `KeyboardInterrupt` first:
  ```python
  try:
      operation()
  except KeyboardInterrupt:
      raise  # MANDATORY: Always re-raise KeyboardInterrupt
  except Exception as e:
      logger.error(f"Operation failed: {e}")
  ```
- **Thread-aware KeyboardInterrupt handling**: When handling KeyboardInterrupt in worker threads, use the global interrupt handler:
  ```python
  from ci.util.global_interrupt_handler import notify_main_thread

  try:
      # Worker thread operation
      operation()
  except KeyboardInterrupt:
      print("KeyboardInterrupt: Cancelling operation")
      notify_main_thread()  # Propagate interrupt to main thread
      raise
  ```
- `notify_main_thread()` calls `_thread.interrupt_main()` to ensure the main thread receives the interrupt signal
- This is essential for multi-threaded applications to properly coordinate shutdown across all threads
- KeyboardInterrupt (Ctrl+C) is a user signal to stop execution - suppressing it creates unresponsive processes
- This applies to ALL exception handlers, including hook handlers, cleanup code, and background tasks
- Ruff's **BLE001** (blind-except) rule can detect this but is NOT active by default
- Consider enabling BLE001 with `--select BLE001` for automatic detection

## Device serial - No raw pyserial
- **NEVER open a device serial port with `pyserial` (`import serial; serial.Serial(...)`)** in autoresearch, bench runners, or any CI code. Route through fbuild's native (Rust) serial monitor.
- Use `ci.util.serial_interface.create_serial_interface(port)` (returns the fbuild-backed `FbuildSerialAdapter` by default) and `ci.rpc_client.RpcClient` on top of it — the same path `ci/autoresearch/{ble,decode,driver_sweep}.py` and the coroutine tests already use. You get correct framing, mandatory JSON-RPC id correlation, retries, crash-trace decoding, and reconnect for free.
- **Correct:**
  ```python
  from ci.rpc_client import RpcClient
  from ci.util.serial_interface import create_serial_interface
  iface = create_serial_interface(port)
  client = RpcClient(port, serial_interface=iface)
  await client.connect()
  resp = await client.send("echo", args=[42])
  ```
- **Wrong:**
  ```python
  import serial
  s = serial.Serial(port, 115200, timeout=1)   # raw pyserial — banned
  ```
- **Why:** on Windows, hand-rolled pyserial request/response loops drop replies (~one per session) — `in_waiting` under-reports, a pre-write `reset_input_buffer()` races the reply, byte-at-a-time reads straddle the port timeout. Silicon-diagnosed 2026-07-04 on the LPC845 SPI/UART benches: the firmware answered every RPC; pyserial lost them. The only sanctioned pyserial touch is fbuild's own `PySerialAdapter` fallback inside `ci/util/serial_interface.py` (selected only via an explicit `use_pyserial=True`). Full rationale: `agents/docs/hardware-autoresearch.md` → "Device serial: fbuild's Rust monitor ONLY".

## Process Execution - the stdlib subprocess module is banned
- **The stdlib `subprocess` module may not appear anywhere in the tree** — no `import subprocess`, no `subprocess.run()` / `Popen()` / `check_output()`, no `subprocess.PIPE` or `subprocess.TimeoutExpired`, and no `os.system()` / `os.popen()`. `bash lint` enforces this with `ci/lint_python/subprocess_capture_checker.py`; there is no baseline and no `# noqa` escape.
- `RunningProcess` (from the `running_process` package) is the one way to spawn a child: it drains stdout and stderr concurrently, streams output while the child runs, honours timeouts, and propagates KeyboardInterrupt.
- Everything a caller still needs from the stdlib is re-exported by the package: `from running_process import RunningProcess, PIPE, DEVNULL, STDOUT, CompletedProcess, CalledProcessError, TimeoutExpired, CREATE_NEW_PROCESS_GROUP, EndOfStream`. Long-lived daemons use `running_process.launch_detached()`.
- A capturing call in text mode must name its encoding (`encoding="utf-8", errors="replace"`); the lint reports SRC004 otherwise. `capture_output=True` merges stderr into `.stdout`; pass `stdout=PIPE, stderr=PIPE` when the two streams must stay separate.
- **Correct:**
  ```python
  from running_process import RunningProcess
  result = RunningProcess.run(["git", "status"], check=False, timeout=10, capture_output=True, encoding="utf-8", errors="replace")
  print(result.stdout)

  proc = RunningProcess(["fbuild", "build"], auto_run=False, capture=True, encoding="utf-8")
  proc.start()
  proc.wait(echo=True)
  ```
- **Wrong:** any use of the stdlib module — `import subprocess`, `subprocess.run(...)`, `subprocess.Popen(...)`, `os.system(...)`.
