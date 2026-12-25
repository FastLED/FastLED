"""Recording, replaying and logging sketch control changes (#5782)."""

import json
from collections.abc import Iterator
from dataclasses import dataclass
from pathlib import Path

import pytest
from playwright.sync_api import ConsoleMessage, Page, expect

from ci.tests.test_wasm_react_frontend import (  # noqa: F401  (pytest fixtures)
    OUTPUT,
    browser_page,
    built_dist,
    fresh_page,
    mock_server_url,
)
from ci.util.json_types import JsonObject, JsonValue, as_object, get_str, load_json


pytestmark = pytest.mark.slow

# Written by the pre-React frontend's recorder: control 1 is a slider, 3 a
# dropdown, 4 a checkbox, and 99 a control this sketch does not have.
LEGACY_RECORDING = {
    "recording": {
        "version": "1.0",
        "startTime": "2025-08-01T10:00:00.000Z",
        "endTime": "2025-08-01T10:00:00.400Z",
        "metadata": {
            "recordingId": "ui_recording_1754042400000_abc123def",
            "layoutMode": "desktop",
            "totalDuration": 400,
            "eventCount": 6,
        },
    },
    "events": [
        {
            "timestamp": 0,
            "type": "add",
            "elementId": "1",
            "data": {
                "elementType": "slider",
                "elementConfig": {
                    "type": "slider",
                    "id": 1,
                    "name": "Brightness",
                    "min": 0,
                    "max": 255,
                    "value": 128,
                },
            },
        },
        {
            "timestamp": 100,
            "type": "update",
            "elementId": "1",
            "data": {"value": 77, "previousValue": 128},
        },
        {
            "timestamp": 200,
            "type": "update",
            "elementId": "99",
            "data": {"value": 5, "previousValue": 4},
        },
        {
            "timestamp": 250,
            "type": "update",
            "elementId": "4",
            "data": {"value": True, "previousValue": False},
        },
        {
            "timestamp": 300,
            "type": "update",
            "elementId": "3",
            "data": {"value": 2, "previousValue": 0},
        },
        {
            "timestamp": 400,
            "type": "remove",
            "elementId": "1",
            "data": {"elementSnapshot": None},
        },
    ],
}


@pytest.fixture
def sketch(fresh_page: Page, mock_server_url: str) -> Iterator[Page]:  # noqa: F811
    """A running sketch with one control of every type."""
    page = fresh_page
    page.request.get(f"{mock_server_url}/_mode/controls")
    page.goto(f"{mock_server_url}/")
    expect(page.get_by_role("slider", name="Brightness")).to_be_visible()
    expect(page.locator(OUTPUT)).to_contain_text("FlowRing frame 1")
    yield page


def _messages(page: Page) -> list[JsonObject]:
    """Every control change message the sketch has received, in order."""
    lines = (page.locator(OUTPUT).text_content() or "").splitlines()
    return [
        as_object(load_json(line.strip()[3:]))
        for line in lines
        if line.strip().startswith("ui {")
    ]


def _received(page: Page) -> list[tuple[str, JsonValue]]:
    """Every (control, value) change the sketch has received, in order."""
    return [change for message in _messages(page) for change in message.items()]


def _by_control(
    changes: list[tuple[str, JsonValue]],
) -> dict[str, list[JsonValue]]:
    """Changes per control. Those in one message have no order between controls."""
    result: dict[str, list[JsonValue]] = {}
    for control, value in changes:
        result.setdefault(control, []).append(value)
    return result


def _wait_for_changes(page: Page, count: int) -> None:
    page.wait_for_function(
        """(count) => {
          const text = document.querySelector('#output').textContent;
          const messages = [...text.matchAll(/ui (\\{.*\\})/g)].map((m) => Object.keys(JSON.parse(m[1])).length);
          return messages.reduce((a, b) => a + b, 0) >= count;
        }""",
        arg=count,
    )


@dataclass(slots=True)
class Update:
    timestamp: int
    control: str
    value: JsonValue
    previous: JsonValue


def _load(page: Page, *updates: Update) -> None:
    recording = {
        "recording": {"version": "1.0", "metadata": {}},
        "events": [
            {
                "timestamp": update.timestamp,
                "type": "update",
                "elementId": update.control,
                "data": {"value": update.value, "previousValue": update.previous},
            }
            for update in updates
        ],
    }
    assert page.evaluate(
        "(text) => window.loadUIRecordingForPlayback(text)", json.dumps(recording)
    )


def _click(page: Page, name: str) -> None:
    page.get_by_role("button", name=name, exact=True).click()


def _wait_for_replay_end(page: Page) -> None:
    expect(page.get_by_role("button", name="Replay", exact=True)).to_be_visible()


def _change_every_control(page: Page) -> None:
    """One change at a time: the page batches changes made in the same frame."""
    output = page.locator(OUTPUT)
    page.get_by_role("slider", name="Brightness").fill("200")
    expect(output).to_contain_text('ui {"1":200}')
    page.get_by_label("Reverse").check(force=True)
    expect(output).to_contain_text('ui {"4":true}')
    page.get_by_label("Palette").select_option("1")
    expect(output).to_contain_text('ui {"3":1}')
    page.get_by_role("button", name="Pulse").click()
    expect(output).to_contain_text('ui {"5":false}')


def test_replay_sends_the_sketch_the_recorded_changes(sketch: Page) -> None:
    page = sketch
    _click(page, "Record actions")
    _change_every_control(page)
    _click(page, "Stop (5)")
    recorded = _received(page)
    assert recorded == [("1", 200), ("4", True), ("3", 1), ("5", True), ("5", False)]

    _click(page, "Replay")
    _wait_for_replay_end(page)
    # Replay first puts the controls back as they were when recording started.
    _wait_for_changes(page, 2 * len(recorded) + 3)
    replayed = _received(page)[len(recorded) :]
    assert dict(replayed[:3]) == {"1": 128, "3": 0, "4": False}
    assert _by_control(replayed[3:]) == _by_control(recorded)
    expect(page.get_by_role("slider", name="Brightness")).to_have_value("200")


def test_changes_replayed_together_all_reach_the_sketch(sketch: Page) -> None:
    """The sketch acts on one message per frame, and on one value per control in it."""
    page = sketch
    _load(
        page,
        Update(0, "1", 10, 128),
        Update(0, "4", True, False),
        Update(0, "5", True, False),
        Update(0, "5", False, True),
    )
    page.evaluate("() => window.startUIPlayback()")
    _wait_for_changes(page, 4)
    # Timers may spread the first three over frames, but the release always
    # comes in a later message than the press.
    assert _by_control(_received(page)) == {"1": [10], "4": [True], "5": [True, False]}
    assert _messages(page)[-1] == {"5": False}


def test_replay_keeps_the_recorded_gaps(sketch: Page) -> None:
    """The old player fired every event after the first too early."""
    page = sketch
    assert page.evaluate("""async () => {
          const event = (timestamp, value) => ({ timestamp, type: 'update', elementId: '1', data: { value } });
          const times = [];
          window.fastLEDEvents.on('ui:changed', () => times.push(performance.now()));
          window.loadUIRecordingForPlayback({
            recording: { version: '1.0', metadata: { totalDuration: 1500 } },
            events: [event(500, 1), event(1000, 2), event(1500, 3)],
          });
          const start = performance.now();
          window.startUIPlayback();
          while (times.length < 3) await new Promise((r) => setTimeout(r, 20));
          // Never early; how late depends on the host.
          return times.map((t, i) => t - start >= 500 * (i + 1) - 5);
        }""") == [True, True, True]


def test_recording_from_the_old_frontend_loads_and_replays(
    sketch: Page, tmp_path: Path
) -> None:
    page = sketch
    file = tmp_path / "old.json"
    file.write_text(json.dumps(LEGACY_RECORDING), encoding="utf-8")
    page.get_by_label("Action recording file").set_input_files(file)
    _click(page, "Replay")
    _wait_for_changes(page, 3)
    _wait_for_replay_end(page)
    assert _by_control(_received(page)) == {"1": [77], "4": [True], "3": [2]}


def test_saved_recording_loads_again_in_the_old_format(
    sketch: Page, tmp_path: Path
) -> None:
    page = sketch
    _click(page, "Record actions")
    page.get_by_label("Reverse").check(force=True)
    page.get_by_role("button", name="Stop (").click()
    with page.expect_download() as download:
        _click(page, "Save actions")
    file = tmp_path / "saved.json"
    download.value.save_as(file)

    saved = as_object(load_json(file.read_text(encoding="utf-8")))
    header = as_object(saved["recording"])
    assert get_str(header, "version") == "1.0"
    raw_events = saved["events"]
    assert isinstance(raw_events, list)
    events = [as_object(event) for event in raw_events]
    assert {get_str(event, "type") for event in events} == {"add", "update"}
    update = events[-1]
    assert get_str(update, "elementId") == "4"
    assert as_object(update["data"]) == {"value": True, "previousValue": False}

    page.get_by_label("Action recording file").set_input_files(file)
    expect(page.get_by_role("button", name="Replay", exact=True)).to_be_enabled()


@pytest.mark.parametrize(
    "bad",
    [
        "not json",
        "{}",
        '{"recording":{"version":"9.0"},"events":[]}',
        '{"recording":{"version":"1.0"},"events":[{"timestamp":0,"type":"update","elementId":"1","data":{"value":{}}}]}',
    ],
)
def test_unusable_file_is_refused(sketch: Page, bad: str) -> None:
    page = sketch
    assert (
        page.evaluate("(text) => window.loadUIRecordingForPlayback(text)", bad) is False
    )
    assert page.evaluate("() => window.startUIPlayback()") is False
    assert _received(page) == []


def test_pause_seek_and_stop(sketch: Page) -> None:
    page = sketch
    recording = json.dumps(LEGACY_RECORDING)
    assert page.evaluate("(text) => window.loadUIRecordingForPlayback(text)", recording)
    page.evaluate(
        "() => { window.setUIPlaybackSpeed(0.1); window.startUIPlayback(); window.pauseUIPlayback(); }"
    )
    page.evaluate("() => window.seekUIPlayback(260)")
    _wait_for_changes(page, 2)
    assert page.evaluate(
        "() => { const s = window.getUIPlaybackStatus(); return [s.isPaused, s.currentEventIndex]; }"
    ) == [True, 4]
    assert _messages(page) == [{"1": 77, "4": True}]
    page.evaluate("() => window.stopUIPlayback()")
    assert page.evaluate("() => window.getUIPlaybackStatus().isPlaying") is False


def test_seek_backwards_restores_earlier_values(sketch: Page) -> None:
    page = sketch
    _load(
        page,
        Update(100, "1", 77, 128),
        Update(250, "4", True, False),
        Update(300, "1", 90, 77),
    )
    page.evaluate("() => window.seekUIPlayback(300)")
    _wait_for_changes(page, 2)
    page.evaluate("() => window.seekUIPlayback(150)")
    _wait_for_changes(page, 4)
    # Control 4 has not changed yet at 150 ms, so it goes back to its old value.
    assert _messages(page) == [{"1": 90, "4": True}, {"1": 77, "4": False}]


def test_seek_ignores_a_later_removal(sketch: Page) -> None:
    page = sketch
    page.evaluate(
        "(text) => { window.loadUIRecordingForPlayback(text); window.seekUIPlayback(400); }",
        json.dumps(LEGACY_RECORDING),
    )
    _wait_for_changes(page, 3)
    assert dict(_received(page)) == {"1": 77, "4": True, "3": 2}


def test_damaged_initial_value_does_not_stop_replay(sketch: Page) -> None:
    page = sketch
    page.evaluate(
        """(text) => {
          const recording = JSON.parse(text);
          recording.events[0].data.elementConfig.value = { toString: null };
          window.loadUIRecordingForPlayback(recording);
          window.startUIPlayback();
        }""",
        json.dumps(LEGACY_RECORDING),
    )
    _wait_for_changes(page, 3)
    _wait_for_replay_end(page)


def test_invalid_duration_is_ignored(sketch: Page) -> None:
    page = sketch
    assert (
        page.evaluate("""() => {
          window.loadUIRecordingForPlayback({
            recording: { version: '1.0', metadata: { totalDuration: NaN } },
            events: [{ timestamp: 100, type: 'update', elementId: '1', data: { value: 7 } }],
          });
          window.seekUIPlayback(100);
          return window.getUIPlaybackStatus().currentTimestamp;
        }""")
        == 100
    )
    _wait_for_changes(page, 1)


def test_long_recording_keeps_the_initial_values(sketch: Page) -> None:
    page = sketch
    assert page.evaluate(
        """() => {
          window.startUIRecording();
          for (let i = 0; i < 10050; i += 1) {
            window.fastLEDEvents.emit('ui:changed', { elementId: '1', value: i, previousValue: i - 1 });
          }
          const { events } = window.stopUIRecording();
          const adds = events.filter((event) => event.type === 'add').map((event) => event.elementId);
          return [events.length, adds.includes('4'), events[events.length - 1].data.value];
        }"""
    ) == [10000, True, 10049]


def test_recording_and_replay_exclude_each_other(sketch: Page) -> None:
    page = sketch
    _load(page, Update(100, "1", 77, 128))
    page.evaluate("() => { window.startUIRecording(); window.seekUIPlayback(100); }")
    assert page.evaluate("() => window.stopUIRecording().events.at(-1).type") == "add"
    page.evaluate("() => window.setUIPlaybackSpeed(0.1)")
    page.evaluate("() => window.startUIPlayback()")
    assert page.evaluate("() => window.startUIRecording()") is None


def test_clear_also_unloads_the_replay(sketch: Page) -> None:
    page = sketch
    _load(page, Update(100, "1", 77, 128))
    expect(page.get_by_role("button", name="Replay", exact=True)).to_be_enabled()
    page.evaluate("() => window.clearUIRecording()")
    expect(page.get_by_role("button", name="Replay", exact=True)).to_be_disabled()
    assert page.evaluate("() => window.startUIPlayback()") is False


def test_actions_are_logged_to_the_console_and_the_engine_log(sketch: Page) -> None:
    page = sketch
    printed: list[str] = []

    def on_console(message: ConsoleMessage) -> None:
        printed.append(message.text)

    page.on("console", on_console)
    _click(page, "Record actions")
    page.get_by_label("Reverse").check(force=True)
    page.get_by_role("button", name="Stop (").click()
    _click(page, "Replay")
    _wait_for_replay_end(page)

    expected = [
        "[UIRecorder] Recording started: ui_recording_",
        "[UIRecorder] Recorded ADD: 4 (checkbox)",
        "[UIRecorder] Recorded UPDATE: 4 = true (was false)",
        "[UIRecorder] Recording stopped: ui_recording_",
        "[UIPlayback] Playback started from event 0 at speed 1x",
        "[UIPlayback] Replayed ADD: 4 = false",
        "[UIPlayback] Replayed UPDATE: 4 = true",
        "[UIPlayback] Playback completed",
    ]
    positions = [
        next((i for i, line in enumerate(printed) if line.startswith(text)), -1)
        for text in expected
    ]
    assert -1 not in positions, list(zip(expected, positions))
    assert positions == sorted(positions)

    page.get_by_role("button", name="Console").click()
    page.get_by_label("Engine debug").check()
    for text in expected:
        expect(page.locator(OUTPUT)).to_contain_text(text)
