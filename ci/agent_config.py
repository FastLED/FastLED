#!/usr/bin/env python3
"""Generate per-agent config from the shared sources (issue #5544).

Sources of truth:

* ``.agents/skills/``   skills, read natively by Codex and Antigravity
* ``HOOKS`` below       which ci/hooks/ script runs on which event

Generated (do not edit by hand; ``bash lint`` fails on drift):

* ``.claude/skills/``                Claude Code only reads this path, and the
                                     repo bans symlinks, so it is a copy
* ``.claude/settings.json`` "hooks"  Claude Code (other keys are kept as-is)
* ``.codex/hooks.json``              Codex, via ci/hooks/agent_hook.py
* ``.agents/hooks.json``             Antigravity, via ci/hooks/agent_hook.py

Run ``uv run python ci/agent_config.py`` after editing a skill or HOOKS, and
``--check`` to verify without writing.
"""

from __future__ import annotations

import argparse
import json
import sys
from dataclasses import dataclass, field
from pathlib import Path

from ci.util.json_types import JsonObject, JsonValue, as_object, load_json


PROJECT_ROOT = Path(__file__).resolve().parent.parent


SKILLS_SRC = PROJECT_ROOT / ".agents" / "skills"
SKILLS_CLAUDE = PROJECT_ROOT / ".claude" / "skills"
CLAUDE_SETTINGS = PROJECT_ROOT / ".claude" / "settings.json"
CODEX_HOOKS = PROJECT_ROOT / ".codex" / "hooks.json"
ANTIGRAVITY_HOOKS = PROJECT_ROOT / ".agents" / "hooks.json"


@dataclass(frozen=True)
class Hook:
    """One ci/hooks/ script and when it runs.

    ``tools`` is "any" (every tool), "shell", "edit", or None for events
    that have no tool.
    """

    event: str
    tools: str | None
    script: str
    timeout: int | None = None
    status_message: str | None = None


# Order is execution order.
HOOKS: list[Hook] = [
    Hook("PreToolUse", "any", "check_forbidden_commands.py"),
    Hook("PreToolUse", "edit", "check_test_file_pairing.py"),
    Hook("PreToolUse", "edit", "protect_example_ino.py", 10),
    Hook("PreToolUse", "shell", "check_pr_merge_reviews.py", 45),
    Hook("PreToolUse", "shell", "rust_tool_guard.py", 10),
    Hook("PreToolUse", "edit", "tdd_guard.py", 10),
    Hook("PreToolUse", "edit", "protect_platform_headers.py", 10),
    Hook("PostToolUse", "edit", "lint-on-save.py", 30),
    Hook("PostToolUse", "edit", "auto_test_suggest.py", 10),
    Hook("PostToolUse", "edit", "compile_example.py", 300, "Compiling example..."),
    Hook("SessionStart", None, "check-on-start.py", 10),
    Hook("Stop", None, "check-on-stop.py", 600),
    Hook("Notification", None, "desktop_notify.py", 10),
    Hook("UserPromptSubmit", None, "git_context.py", 10),
]

CLAUDE_MATCHERS = {"any": "*", "shell": "Bash", "edit": "Edit|Write"}
CODEX_MATCHERS = {"any": "*", "shell": "^Bash$", "edit": "^(apply_patch|Edit|Write)$"}
CODEX_EVENTS = {"PreToolUse", "PostToolUse", "SessionStart", "Stop", "UserPromptSubmit"}
ANTIGRAVITY_MATCHERS = {
    "any": "*",
    "shell": "run_command",
    "edit": "edit_file|write_file",
}
ANTIGRAVITY_EVENTS = {"PreToolUse", "PostToolUse", "SessionStart", "Stop"}

# Walk up from $PWD to the checkout that owns this script, honour
# FL_HOOK_SKIP / FL_HOOK_SOFT, and skip while pyproject.toml has conflict
# markers. Rationale: the "_cwd_resolution" and "_conflict_marker_guard"
# notes in .claude/settings.json.
_SHELL_TEMPLATE = (
    '[ "${{FL_HOOK_SKIP:-}}" = "1" ] && exit 0; S=ci/hooks/{script}; d=$PWD; '
    'while [ "$d" != / ] && {{ [ ! -f "$d/pyproject.toml" ] || [ ! -f "$d/$S" ]; }}; '
    'do d=$(dirname "$d"); done; '
    'if [ -f "$d/pyproject.toml" ] && [ -f "$d/$S" ] && '
    "! grep -q '^<<<<<<< ' \"$d/pyproject.toml\"; then "
    'cd "$d" && uv run --frozen --no-sync python {runner}; ST=$?; '
    'if [ "$ST" != 0 ] && [ "${{FL_HOOK_SOFT:-}}" = "1" ]; then '
    'echo "FL_HOOK_SOFT: $S exited $ST (forced to 0)" >&2; exit 0; fi; exit $ST; '
    'else echo "FastLED hook skipped: project root with $S not found above $PWD, '
    'or pyproject.toml has merge conflict markers" >&2; exit 0; fi'
)


@dataclass(frozen=True)
class Handler:
    command: str
    timeout: int | None = None
    status_message: str | None = None

    def to_json(self) -> JsonObject:
        out: JsonObject = {"type": "command", "command": self.command}
        if self.timeout is not None:
            out["timeout"] = self.timeout
        if self.status_message is not None:
            out["statusMessage"] = self.status_message
        return out


@dataclass
class MatcherGroup:
    matcher: str | None
    handlers: list[Handler] = field(default_factory=list)

    def to_json(self) -> JsonObject:
        out: JsonObject = {}
        if self.matcher is not None:
            out["matcher"] = self.matcher
        out["hooks"] = [h.to_json() for h in self.handlers]
        return out


@dataclass
class EventTable:
    """Event -> matcher groups, merging consecutive hooks with one matcher."""

    events: dict[str, list[MatcherGroup]] = field(default_factory=dict)

    def add(self, event: str, matcher: str | None, handler: Handler) -> None:
        groups = self.events.setdefault(event, [])
        if groups and groups[-1].matcher == matcher:
            groups[-1].handlers.append(handler)
        else:
            groups.append(MatcherGroup(matcher, [handler]))

    def to_json(self) -> JsonObject:
        return {
            event: [g.to_json() for g in groups]
            for event, groups in self.events.items()
        }


def claude_hooks() -> EventTable:
    table = EventTable()
    for h in HOOKS:
        cmd = _SHELL_TEMPLATE.format(script=h.script, runner='"$S"')
        matcher = CLAUDE_MATCHERS[h.tools] if h.tools is not None else None
        table.add(h.event, matcher, Handler(cmd, h.timeout, h.status_message))
    return table


def codex_hooks() -> EventTable:
    table = EventTable()
    for h in HOOKS:
        if h.event not in CODEX_EVENTS:
            continue
        cmd = _SHELL_TEMPLATE.format(
            script=h.script, runner='ci/hooks/agent_hook.py --agent codex "$S"'
        )
        matcher = CODEX_MATCHERS[h.tools] if h.tools is not None else None
        table.add(h.event, matcher, Handler(cmd, h.timeout, h.status_message))
    return table


@dataclass(frozen=True)
class AntigravityHook:
    name: str
    event: str
    matcher: str | None
    handler: Handler

    def to_json(self) -> JsonObject:
        entry = self.handler.to_json()
        if self.matcher is not None:
            handlers: list[JsonValue] = []
            handlers.append(entry)
            wrapper: JsonObject = {}
            wrapper["matcher"] = self.matcher
            wrapper["hooks"] = handlers
            entry = wrapper
        entries: list[JsonValue] = []
        entries.append(entry)
        return {self.event: entries}


def antigravity_hooks() -> list[AntigravityHook]:
    # Antigravity's documentation does not say commands run in a shell, so
    # these are plain argv commands from the workspace root; agent_hook.py
    # handles FL_HOOK_SKIP / FL_HOOK_SOFT itself.
    out: list[AntigravityHook] = []
    for h in HOOKS:
        if h.event not in ANTIGRAVITY_EVENTS:
            continue
        cmd = (
            "uv run --frozen --no-sync python ci/hooks/agent_hook.py "
            f"--agent antigravity ci/hooks/{h.script}"
        )
        name = "fastled-" + Path(h.script).stem.replace("_", "-")
        matcher = ANTIGRAVITY_MATCHERS[h.tools] if h.tools is not None else None
        out.append(AntigravityHook(name, h.event, matcher, Handler(cmd, h.timeout)))
    return out


def _dump(data: JsonValue) -> str:
    return json.dumps(data, indent=2, ensure_ascii=False) + "\n"


def expected_files() -> dict[Path, bytes]:
    """Every generated path and the exact bytes it must contain."""
    files: dict[Path, bytes] = {}
    for src in sorted(SKILLS_SRC.rglob("*")):
        if src.is_file() and "__pycache__" not in src.parts:
            files[SKILLS_CLAUDE / src.relative_to(SKILLS_SRC)] = src.read_bytes()
    files[SKILLS_CLAUDE / "README.md"] = (
        b"# Generated - do not edit\n\n"
        b"Claude Code only reads skills from `.claude/skills/`, and this repo bans\n"
        b"symlinks, so this directory is a copy of `.agents/skills/` (the canonical\n"
        b"skills, read natively by Codex and Antigravity). Edit the skill there and\n"
        b"run `uv run python ci/agent_config.py`. `bash lint` fails on drift.\n"
    )
    settings = as_object(load_json(CLAUDE_SETTINGS.read_text(encoding="utf-8")))
    settings["hooks"] = claude_hooks().to_json()
    files[CLAUDE_SETTINGS] = _dump(settings).encode()
    codex: JsonObject = {
        "description": "Generated by ci/agent_config.py from its HOOKS table. "
        "Do not edit by hand.",
        "hooks": codex_hooks().to_json(),
    }
    files[CODEX_HOOKS] = _dump(codex).encode()
    antigravity: JsonObject = {}
    for hook in antigravity_hooks():
        antigravity[hook.name] = hook.to_json()
    files[ANTIGRAVITY_HOOKS] = _dump(antigravity).encode()
    return files


def _stale_skill_files(expected: dict[Path, bytes]) -> list[Path]:
    if not SKILLS_CLAUDE.exists():
        return []
    return [
        p
        for p in SKILLS_CLAUDE.rglob("*")
        if p.is_file() and "__pycache__" not in p.parts and p not in expected
    ]


def check() -> list[str]:
    """Return a description of every drifted generated file."""
    expected = expected_files()
    problems = []
    for path, data in expected.items():
        rel = path.relative_to(PROJECT_ROOT)
        if not path.exists():
            problems.append(f"missing: {rel}")
        elif path.read_bytes() != data:
            problems.append(f"out of date: {rel}")
    for p in _stale_skill_files(expected):
        problems.append(f"not in .agents/skills: {p.relative_to(PROJECT_ROOT)}")
    return problems


def write() -> None:
    expected = expected_files()
    for p in _stale_skill_files(expected):
        p.unlink()
    for path, data in expected.items():
        path.parent.mkdir(parents=True, exist_ok=True)
        if not path.exists() or path.read_bytes() != data:
            path.write_bytes(data)
    # Drop directories left empty by removed skills.
    for d in sorted(SKILLS_CLAUDE.rglob("*"), reverse=True):
        if d.is_dir() and not any(d.iterdir()):
            d.rmdir()


def run() -> bool:
    """Lint entry point: True when every generated file is current."""
    problems = check()
    if not problems:
        print(
            "✅ Agent config: .claude/skills, .claude/settings.json hooks, "
            ".codex/hooks.json and .agents/hooks.json are in sync."
        )
        return True
    print("[agent-config] ERROR: generated agent config has drifted:")
    for p in problems:
        print(f"  {p}")
    print(
        "Edit .agents/skills/ or the HOOKS table in ci/agent_config.py, then run\n"
        "  uv run python ci/agent_config.py"
    )
    return False


class _Args(argparse.Namespace):
    check: bool = False


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--check", action="store_true", help="verify only")
    args = parser.parse_args(argv, namespace=_Args())
    if args.check:
        return 0 if run() else 1
    write()
    return 0 if run() else 1


if __name__ == "__main__":
    sys.exit(main())
