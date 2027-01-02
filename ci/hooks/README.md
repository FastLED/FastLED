# FastLED Pre-Command Hook

## Overview

This directory contains pre-command hooks that prevent Claude AI agents from running dangerous or forbidden build commands that could bypass FastLED's build system safety checks.

Claude launches these hooks with `uv run --frozen --no-sync python` from the
project root. Keep both flags: hooks use the existing environment without
resolving or installing project dependencies, so an in-progress `pyproject.toml`
pin cannot disable every hook. Run `uv sync` separately when dependencies change.

## One set of scripts, three agents

The scripts here are shared by Claude Code, Codex and Antigravity. Which
script runs on which event is the `HOOKS` table in `ci/agent_config.py`;
`uv run python ci/agent_config.py` generates the registrations:

| Agent | Generated file | How scripts run |
|-------|----------------|-----------------|
| Claude Code | `.claude/settings.json` (`hooks` key) | directly |
| Codex | `.codex/hooks.json` | through `agent_hook.py --agent codex` (splits `apply_patch` into per-file `Edit`/`Write`); trust once with `/hooks` |
| Antigravity | `.agents/hooks.json` | through `agent_hook.py --agent antigravity` (maps `run_command`/`edit_file`/`write_file`, returns JSON `decision`) |

Scripts keep reading the Claude payload and blocking with exit 2;
`agent_hook.py` does the translation. Codex has no `Notification` event and
Antigravity has neither `Notification` nor `UserPromptSubmit`, so those hooks
are Claude-only. Never edit a generated file; `bash lint` fails on drift.

## check_forbidden_commands.py

**Purpose:** Blocks direct invocation of build system commands that should go through FastLED's bash wrapper scripts.

**Location:** `ci/hooks/check_forbidden_commands.py`
**Hook Type:** `PreToolUse` (runs before any Bash command)
**Configuration:** `ci/agent_config.py` (`HOOKS` table)

### Forbidden Commands and Recommended Alternatives

The hook blocks these commands to prevent bypassing the build system. Use the recommended alternatives instead:

| Forbidden Command | Category | Recommended Alternative | Notes |
|-------------------|----------|------------------------|-------|
| `ninja` | Build Tool | `bash test` | FastLED build system handles ninja invocation |
| `meson` | Build Tool | `bash test` | FastLED build system handles meson configuration |
| `clang` | Compiler | `bash test` | Build system uses clang-tool-chain internally |
| `clang++` | Compiler | `bash test` | Build system uses clang-tool-chain internally |
| `gcc` | Compiler | ❌ **Not supported** | FastLED requires Clang 21.1.5 - GCC is not supported |
| `g++` | Compiler | ❌ **Not supported** | FastLED requires Clang 21.1.5 - GCC is not supported |
| `gdb` | Debugger | `clang-tool-chain-lldb` | Use FastLED's LLDB wrapper for debugging |
| `lldb` | Debugger | `clang-tool-chain-lldb` | Use FastLED's LLDB wrapper for debugging |
| The banned board build tool (names in `ci/lint/banned_build_tools.py`) | Build Tool | `bash compile`, `bash debug`, `bash autoresearch` | Banned repo-wide; fbuild is the only board build backend |

**Key Points:**
- ✅ **Build Tools (ninja/meson)**: Always use `bash test` - the build system manages these internally
- ✅ **Compilers (clang/clang++)**: Always use `bash test` - the build system uses clang-tool-chain wrappers
- ❌ **GCC/G++**: Not supported by FastLED - project requires Clang 21.1.5 for MSVC compatibility
- 🔍 **Debuggers (gdb/lldb)**: Use `clang-tool-chain-lldb` for consistent debugging experience
- 🔌 **Board builds**: Use `bash compile` (build), `bash debug` (interactive debugging), or `bash autoresearch` (hardware testing)

### Forbidden Patterns

The hook also blocks dangerous patterns:

#### Cache Deletion
- `rm -rf .build` - Use `bash test --clean` instead
- `rm -rf .fbuild` - Use `bash compile --clean` instead

**Rationale:** Build system is self-healing and has special cache invalidation code. Manual deletion can corrupt build state.

#### Fingerprint Caching
- `--no-fingerprint` - Use `bash test --clean` instead

**Rationale:** Makes builds 10-100x slower. Fingerprint cache is reliable and tracks changes correctly.

#### Wrong Python Invocation
- `uv run python test.py` - Use `bash test` or `uv run test.py` instead

#### Full-Suite Debug Runs
- `bash test --debug` with no test name - Run `bash test --debug TestName` for one test, or `bash test` for the full suite in quick mode

**Rationale:** Sanitizer builds of the full suite are very slow. `bash test --debug TestName` is allowed.

#### PowerShell SerialPort
- `powershell ... System.IO.Ports.SerialPort` - Use `uv run fbuild serial probe read <port>` to read output. `bash autoresearch <board>` builds and flashes firmware first, so use it only when you mean to replace what is on the board

**Rationale:** FastLED #3336. PowerShell's SerialPort defaults DTR/RTS to false, which silently drops bytes from USB-VCOM bridges.

#### Build Commands in Command Chains
- ` meson ` anywhere in command - Use `bash test` instead
- ` ninja ` anywhere in command - Use `bash test` instead

**Rationale:** Catches build commands in the middle of command chains (e.g., `cd .build/meson-quick && meson test`). Uses literal space matching to detect commands with spaces around them.

#### Environment Variables
- `ZCCACHE_DISABLE=1` - Never disable zccache

**Rationale:** zccache provides critical compilation performance optimization.

### Override Mechanism

To bypass the hook for legitimate reasons, set the environment variable `FL_AGENT_ALLOW_ALL_CMDS=1`:

**Option 1: Set in command (recommended for one-off commands):**
```bash
FL_AGENT_ALLOW_ALL_CMDS=1 ninja --version
FL_AGENT_ALLOW_ALL_CMDS=1 rm -rf .build/meson-quick
FL_AGENT_ALLOW_ALL_CMDS=1 clang++ test.cpp -o test.exe
```

**Option 2: Set in shell environment (for multiple commands):**
```bash
export FL_AGENT_ALLOW_ALL_CMDS=1
ninja --version
clang++ test.cpp -o test.exe
```

**How it works:**
- The hook first checks if `FL_AGENT_ALLOW_ALL_CMDS=1` is set in the command string
- If not found, it checks the Claude Code process environment
- If set in either location, the command is allowed

**Warning:** Only use the override when you have a specific, documented reason to run these commands directly.

### Testing

The hook has been tested with:

✅ All forbidden commands (ninja, meson, clang, clang++, gcc, g++, gdb, lldb, and the banned board build tool)
✅ All forbidden patterns (cache deletion, --no-fingerprint, `uv run python test.py`, full-suite `bash test --debug`, PowerShell SerialPort, `ZCCACHE_DISABLE`)
✅ Environment variable override works
✅ Normal commands pass through

### Error Messages

When blocked, you'll see clear error messages:

```
ninja is forbidden. If you really want to run this manually, set environment variable "FL_AGENT_ALLOW_ALL_CMDS"

rm -rf .build is forbidden - use 'bash test --clean' instead

--no-fingerprint is forbidden - makes builds 10-100x slower, use 'bash test --clean' instead

Setting ZCCACHE_DISABLE is forbidden. If you really want to set this, use environment variable "FL_AGENT_ALLOW_ALL_CMDS"
```

### Architecture

**Hook Flow:**
1. Claude attempts Bash command
2. Hook receives JSON input via stdin
3. Hook checks command against forbidden lists
4. Hook checks for `FL_AGENT_ALLOW_ALL_CMDS` override
5. Hook exits with:
   - Exit 0: Allow command
   - Exit 2: Block command (error message to Claude)

**Key Functions:**
- `is_forbidden_command()` - Checks command starts with forbidden binary
- `check_forbidden_pattern()` - Checks command matches forbidden regex
- `check_forbidden_env_vars()` - Checks command sets forbidden env vars

### Adding New Forbidden Commands

To add more forbidden commands, edit `ci/hooks/check_forbidden_commands.py`:

```python
FORBIDDEN_COMMANDS = [
    # Add new command here
    "new_forbidden_cmd",
]

FORBIDDEN_PATTERNS = [
    # Add new pattern here
    (r"pattern_regex", "Error message to show"),
]

FORBIDDEN_ENV_VARS = [
    # Add new env var here
    "NEW_FORBIDDEN_VAR",
]
```

### Debugging

To see hook execution in detail:
- Run Claude Code with `--debug` flag
- Toggle verbose mode with `Ctrl+O` during session
- Check the `HOOKS` table in `ci/agent_config.py` for hook configuration

### Related Documentation

- `agents/docs/build-system.md` - Build system standards
- `AGENTS.md` - Core agent rules
- `agents/docs/testing-commands.md` - Testing commands
