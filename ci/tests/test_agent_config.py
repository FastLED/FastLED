"""Tests for the cross-agent config generator and hook adapter (issue #5544)."""

from __future__ import annotations

import json
import shutil
import sys
from pathlib import Path
from typing import cast

from running_process import PIPE, RunningProcess

from ci import agent_config
from ci.hooks import agent_hook
from ci.hooks.agent_hook import AntigravityReply, HookPayload, ScriptResult, ToolCall
from ci.util.json_types import JsonObject, as_object, get_object, get_str, load_json


REPO = Path(__file__).resolve().parent.parent.parent
FORBIDDEN = "ci/hooks/check_forbidden_commands.py"

PATCH = """*** Begin Patch
*** Add File: examples/Foo/Foo.ino
+void setup() {}
+void loop() {}
*** Update File: src/fl/a.h
@@
-int a = 1;
+int a = 2;
*** Delete File: old.txt
*** End Patch"""


def antigravity_payload(
    tool: str = "", args: JsonObject | None = None, event: str = "PreToolUse"
) -> JsonObject:
    """An Antigravity hook payload as it arrives on stdin."""
    payload: JsonObject = {
        "hookEventName": event,
        "cwd": "/repo",
        "conversationId": "c1",
    }
    if tool:
        payload["toolCall"] = {"id": "1", "name": tool, "args": args or {}}
    return payload


def codex_payload(tool: str, tool_input: JsonObject) -> JsonObject:
    """A Codex hook payload as it arrives on stdin."""
    return {
        "hook_event_name": "PreToolUse",
        "tool_name": tool,
        "tool_input": tool_input,
        "cwd": str(REPO),
    }


def run_adapter(agent: str, script: str, payload: JsonObject) -> ScriptResult:
    proc = RunningProcess.run(
        [sys.executable, "ci/hooks/agent_hook.py", "--agent", agent, script],
        input=json.dumps(payload),
        stdout=PIPE,
        stderr=PIPE,
        text=True,
        encoding="utf-8",
        cwd=str(REPO),
        check=False,
    )
    return ScriptResult(
        proc.returncode,
        cast("str | None", proc.stdout) or "",
        cast("str | None", proc.stderr) or "",
    )


def tool_of(payload: HookPayload) -> ToolCall:
    assert payload.tool is not None
    return payload.tool


# ------------------------------------------------------------ payload shapes


def test_parse_apply_patch_splits_files() -> None:
    files = agent_hook.parse_apply_patch(PATCH)
    assert [(f.op, f.path) for f in files] == [
        ("add", "examples/Foo/Foo.ino"),
        ("update", "src/fl/a.h"),
        ("delete", "old.txt"),
    ]
    assert files[0].new_text == "void setup() {}\nvoid loop() {}"
    assert (files[1].old_text, files[1].new_text) == ("int a = 1;", "int a = 2;")


def test_codex_apply_patch_becomes_write_and_edit() -> None:
    calls = agent_hook.normalize_codex(
        {**codex_payload("apply_patch", {"command": PATCH}), "cwd": "/repo"}
    )
    tools = [tool_of(c) for c in calls]
    assert [t.name for t in tools] == ["Write", "Edit"]
    assert tools[0].file_path == str(Path("/repo/examples/Foo/Foo.ino"))
    assert tools[1].new_string == "int a = 2;"


def test_codex_bash_keeps_original_fields() -> None:
    payload = {**codex_payload("Bash", {"command": "ls"}), "turn_id": "t1"}
    (call,) = agent_hook.normalize_codex(payload)
    assert tool_of(call).command == "ls"
    out = call.to_json()
    assert get_str(out, "turn_id") == "t1"
    assert get_str(get_object(out, "tool_input"), "command") == "ls"


def test_antigravity_run_command_maps_to_bash() -> None:
    call = agent_hook.normalize_antigravity(
        antigravity_payload("run_command", {"CommandLine": "ls -la"})
    )
    assert tool_of(call).name == "Bash"
    assert tool_of(call).command == "ls -la"
    assert call.session_id == "c1"


def test_antigravity_edit_and_write_map_to_claude_tools() -> None:
    edit = tool_of(
        agent_hook.normalize_antigravity(
            antigravity_payload(
                "edit_file", {"Path": "src/x.h", "Target": "a", "Replacement": "b"}
            )
        )
    )
    assert (edit.name, edit.file_path) == ("Edit", str(Path("/repo/src/x.h")))
    assert (edit.old_string, edit.new_string) == ("a", "b")
    write = tool_of(
        agent_hook.normalize_antigravity(
            antigravity_payload("write_file", {"Path": "/abs/y.h", "Content": "z"})
        )
    )
    assert (write.name, write.file_path, write.content) == ("Write", "/abs/y.h", "z")


def test_antigravity_stop_maps_continuation_flag() -> None:
    payload = antigravity_payload(event="Stop")
    payload["continuationActive"] = True
    assert agent_hook.normalize_antigravity(payload).stop_hook_active is True


def test_antigravity_responses() -> None:
    blocked = ScriptResult(2, "", "nope")
    ok = ScriptResult(0, "", "")
    respond = agent_hook.antigravity_response
    assert respond("PreToolUse", blocked) == AntigravityReply("deny", "nope")
    assert respond("PreToolUse", ok) == AntigravityReply("allow")
    assert respond("Stop", blocked) == AntigravityReply("continue", "nope")
    assert respond("Stop", ok) == AntigravityReply("stop")
    assert respond("PostToolUse", ok) is None


# ------------------------------------------------- end to end, real scripts


def test_forbidden_command_blocked_via_codex() -> None:
    r = run_adapter(
        "codex", FORBIDDEN, codex_payload("Bash", {"command": "meson setup build"})
    )
    assert r.returncode == 2
    assert "forbidden" in r.stderr


def test_forbidden_command_denied_via_antigravity() -> None:
    def decide(command: str) -> AntigravityReply:
        payload = antigravity_payload("run_command", {"CommandLine": command})
        payload["cwd"] = str(REPO)
        r = run_adapter("antigravity", FORBIDDEN, payload)
        assert r.returncode == 0
        return AntigravityReply.parse(r.stdout)

    assert decide("meson setup build").decision == "deny"
    assert decide("ls") == AntigravityReply("allow")


def test_new_example_ino_blocked_via_codex_apply_patch() -> None:
    patch = (
        "*** Begin Patch\n*** Add File: examples/ZzNoSuchSketch/ZzNoSuchSketch.ino\n"
        "+void setup() {}\n*** End Patch"
    )
    r = run_adapter(
        "codex",
        "ci/hooks/protect_example_ino.py",
        codex_payload("apply_patch", {"command": patch}),
    )
    assert r.returncode == 2


# ------------------------------------------------------------- generator


def test_generated_config_is_in_sync() -> None:
    assert agent_config.check() == []


def test_codex_table_skips_unsupported_events() -> None:
    events = agent_config.codex_hooks().events
    assert "Notification" not in events
    assert events["PreToolUse"][0].matcher == "*"
    assert any(g.matcher == "^(apply_patch|Edit|Write)$" for g in events["PreToolUse"])


def test_antigravity_hooks_use_the_adapter() -> None:
    hooks = agent_config.antigravity_hooks()
    assert {h.event for h in hooks} <= agent_config.ANTIGRAVITY_EVENTS
    assert all("agent_hook.py --agent antigravity" in h.handler.command for h in hooks)


def test_claude_settings_keep_non_hook_keys() -> None:
    raw = agent_config.expected_files()[agent_config.CLAUDE_SETTINGS]
    settings = as_object(load_json(raw.decode()))
    assert "_escape_hatches" in settings
    assert settings.get("hooks") == agent_config.claude_hooks().to_json()


def test_hook_preserves_failure_with_unset_flags() -> None:
    bash = shutil.which("bash")
    if bash is None:
        return
    command = agent_config.codex_hooks().events["PreToolUse"][0].handlers[0].command
    # Simulate a denying hook without depending on the caller's environment.
    setup = "unset FL_HOOK_SKIP FL_HOOK_SOFT; uv() { return 2; }; "
    result = RunningProcess.run([bash, "-uc", setup + command], cwd=REPO)
    assert result.returncode == 2
