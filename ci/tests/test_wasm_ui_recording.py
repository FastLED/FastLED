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


def _received(page: Page) -> list[tuple[str, JsonValue]]:
    """Every (control, value) change the sketch has been sent, in order."""
    lines = (page.locator(OUTPUT).text_content() or "").splitlines()
    return [
        change
        for line in lines
        if line.strip().startswith("ui {")
        for change in as_object(load_json(line.strip()[3:])).items()
    ]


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
    assert replayed[3:] == recorded
    expect(page.get_by_role("slider", name="Brightness")).to_have_value("200")


def test_changes_replayed_together_are_all_sent(sketch: Page) -> None:
    """The C++ side merges them (#5788); its unit test covers what a sketch sees."""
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
    assert _received(page) == [("1", 10), ("4", True), ("5", True), ("5", False)]


def test_replay_keeps_the_recorded_gaps(sketch: Page) -> None:
    """The old player fired every event after the first too early."""
    page = sketch
    page.evaluate("""() => {
          const event = (timestamp, value) => ({ timestamp, type: 'update', elementId: '1', data: { value } });
          window.times = [];
          window.fastLEDEvents.on('ui:changed', () => window.times.push(performance.now() - window.start));
          window.loadUIRecordingForPlayback({
            recording: { version: '1.0', metadata: { totalDuration: 1500 } },
            events: [event(500, 1), event(1000, 2), event(1500, 3)],
          });
          window.start = performance.now();
          window.startUIPlayback();
        }""")
    page.wait_for_function("() => window.times.length >= 3")
    # Never early; how late depends on the host.
    assert page.evaluate(
        "() => window.times.map((time, i) => time >= 500 * (i + 1) - 5)"
    ) == [True, True, True]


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
    assert _received(page) == [("1", 77), ("4", True), ("3", 2)]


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
    assert dict(_received(page)) == {"1": 77, "4": True}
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
    received = _received(page)
    assert dict(received[:2]) == {"1": 90, "4": True}
    assert dict(received[2:]) == {"1": 77, "4": False}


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


def test_seek_before_the_first_event_restores_the_initial_value(sketch: Page) -> None:
    page = sketch
    page.evaluate("""() => {
          window.loadUIRecordingForPlayback({
            recording: { version: '1.0', metadata: {} },
            events: [{ timestamp: 5, type: 'add', elementId: '1', data: { elementConfig: { value: 55 } } }],
          });
          window.seekUIPlayback(0);
        }""")
    _wait_for_changes(page, 1)
    assert _received(page) == [("1", 55)]


def test_seek_ignores_an_invalid_value_in_an_add(sketch: Page) -> None:
    """The next change still says what the control was before it."""
    page = sketch
    page.evaluate("""() => {
          window.fastLEDWorkerManager.setUiValue(1, 200, true);
          window.loadUIRecordingForPlayback({
            recording: { version: '1.0', metadata: {} },
            events: [
              { timestamp: 0, type: 'add', elementId: '1', data: { elementConfig: { value: {} } } },
              { timestamp: 100, type: 'update', elementId: '1', data: { value: 7, previousValue: 128 } },
            ],
          });
          window.seekUIPlayback(50);
        }""")
    _wait_for_changes(page, 2)
    assert _received(page) == [("1", 200), ("1", 128)]


def test_replay_ends_when_another_sketch_worker_starts(sketch: Page) -> None:
    """Its controls may have the same numbers and mean something else."""
    page = sketch
    _load(page, Update(60000, "4", True, False))
    assert page.evaluate("""async () => {
          const runtime = window.fastLEDWorkerManager;
          const first = runtime.worker;
          let ended = false;
          const terminate = first.terminate.bind(first);
          first.terminate = () => { ended = true; terminate(); };
          window.startUIPlayback();
          const before = window.getUIPlaybackStatus().isPlaying;
          await runtime.attachCanvas(document.createElement('canvas'));
          return [before, ended, runtime.worker !== first, window.getUIPlaybackStatus().isPlaying];
        }""") == [True, True, True, False]


def test_recording_ends_when_another_sketch_worker_starts(sketch: Page) -> None:
    page = sketch
    page.evaluate("""() => {
          const runtime = window.fastLEDWorkerManager;
          window.startUIRecording();
          runtime.setUiValue('4', true, true);
          window.swapped = runtime.attachCanvas(document.createElement('canvas'));
          runtime.setUiValue('1', 7, true);
        }""")
    # The notice is gone again before a slow sketch has started.
    expect(page.get_by_text("Recording stopped: the sketch was")).to_be_visible()
    assert page.evaluate("""async () => {
          await window.swapped;
          const { events } = JSON.parse(window.exportUIRecording());
          return [window.getUIRecordingStatus().isRecording,
            events.filter((event) => event.type === 'update').map((event) => event.elementId)];
        }""") == [False, ["4"]]
    expect(page.get_by_role("button", name="Save actions")).to_be_enabled()


def test_recording_ends_when_the_sketch_fails_to_start(sketch: Page) -> None:
    """Its setup() may have added controls before the start went wrong."""
    page = sketch
    assert (
        page.evaluate("""() => {
          window.startUIRecording();
          window.fastLEDRuntime.isSketchReady = false;
          window.fastLEDRuntime.dispose();
          return window.getUIRecordingStatus().isRecording;
        }""")
        is False
    )


def test_recording_does_not_start_with_the_controls_of_a_gone_sketch(
    sketch: Page,
) -> None:
    page = sketch
    record = page.get_by_role("button", name="Record actions")
    expect(record).to_be_enabled()
    page.evaluate("window.fastLEDRuntime.dispose()")
    expect(record).to_be_disabled()
    assert page.evaluate("window.startUIRecording()") is None
    page.evaluate(
        "window.fastLEDRuntime.attachCanvas(document.createElement('canvas'))"
    )
    expect(record).to_be_enabled()
    assert page.evaluate("window.startUIRecording() !== null")


def test_replay_and_seek_need_a_running_sketch(sketch: Page) -> None:
    """Otherwise its first changes would be logged but never arrive."""
    page = sketch
    _load(page, Update(0, "4", True, False), Update(60000, "4", False, True))
    replay = page.get_by_role("button", name="Replay", exact=True)
    expect(replay).to_be_enabled()
    page.evaluate("window.fastLEDRuntime.dispose()")
    expect(replay).to_be_disabled()
    attempt = """() => {
      window.seekUIPlayback(1);
      return [window.startUIPlayback(), window.getUIPlaybackStatus().currentEventIndex,
        document.querySelector('input[type=checkbox][aria-label="Reverse"]')?.checked ?? false];
    }"""
    assert page.evaluate(attempt) == [False, 0, False]
    # Also while the next sketch is still starting.
    starting = """() => {
      window.started = window.fastLEDRuntime.attachCanvas(document.createElement('canvas'));
      return (%s)();
    }"""
    assert page.evaluate(starting % attempt) == [False, 0, False]
    page.evaluate("window.started")
    expect(replay).to_be_enabled()
    assert page.evaluate("window.startUIPlayback()")


def test_stop_lets_go_of_a_button_the_replay_holds(sketch: Page) -> None:
    """The next real click would not count on a button that is still down."""
    page = sketch
    _load(page, Update(0, "5", True, False), Update(60000, "5", False, True))
    page.evaluate("window.startUIPlayback()")
    _wait_for_changes(page, 1)
    page.evaluate("window.stopUIPlayback()")
    _wait_for_changes(page, 2)
    assert _received(page) == [("5", True), ("5", False)]


def test_stop_does_not_let_go_of_a_button_the_user_holds(sketch: Page) -> None:
    page = sketch
    _load(page, Update(0, "5", True, False), Update(60000, "5", False, True))
    page.evaluate("window.startUIPlayback()")
    _wait_for_changes(page, 1)
    assert (
        page.evaluate("""() => {
          window.fastLEDRuntime.setUiValue('5', false, true);
          window.fastLEDRuntime.setUiValue('5', true, true);
          const live = [];
          window.fastLEDEvents.on('ui:changed', (detail) => live.push(detail.value));
          window.stopUIPlayback();
          return live;
        }""")
        == []
    )


def _hold_two_buttons(page: Page) -> None:
    """Start a replay that presses the buttons 5 and 10 and keeps them down."""
    page.evaluate("""() => window.fastLEDRuntime.worker.onmessage({ data: {
          type: 'ui_elements_add', payload: { elements: [
            { id: 5, name: 'Pulse', type: 'button', value: false },
            { id: 10, name: 'Fire', type: 'button', value: false }] } } })""")
    _load(
        page,
        Update(0, "5", True, False),
        Update(0, "10", True, False),
        Update(60000, "1", 7, 5),
    )
    page.evaluate("window.startUIPlayback()")
    _wait_for_changes(page, 2)


@pytest.mark.parametrize("end", ["stop", "completion"])
def test_nothing_starts_while_a_replay_lets_go(sketch: Page, end: str) -> None:
    """A recording or replay started there would mix with the buttons let go."""
    page = sketch
    _hold_two_buttons(page)
    page.evaluate("""() => {
          window.attempts = [];
          window.fastLEDEvents.on('ui:changed', ({ elementId, value }) => {
            if (value !== false) return;
            window.seekUIPlayback(1);
            window.attempts.push([elementId, value,
              window.startUIRecording(), window.startUIPlayback()]);
          });
        }""")
    if end == "stop":
        page.evaluate("window.stopUIPlayback()")
    else:
        page.evaluate("window.setUIPlaybackSpeed(10)")
    page.wait_for_function("window.attempts.length === 2")
    assert page.evaluate("window.attempts") == [
        ["5", False, None, False],
        ["10", False, None, False],
    ]
    assert not page.evaluate("window.getUIPlaybackStatus().isPlaying")
    assert not page.evaluate("window.getUIRecordingStatus().isRecording")
    # Both work again afterwards.
    assert page.evaluate("window.startUIPlayback()")
    page.evaluate("window.stopUIPlayback()")
    assert page.evaluate("window.startUIRecording()")


def test_button_taken_over_while_a_replay_lets_go_stays_down(sketch: Page) -> None:
    page = sketch
    _hold_two_buttons(page)
    assert page.evaluate("""() => {
          const runtime = window.fastLEDRuntime;
          let done = false;
          window.fastLEDEvents.on('ui:changed', () => {
            if (done) return;
            done = true;
            runtime.setUiValue('10', false, true);
            runtime.setUiValue('10', true, true);
          });
          const changes = [];
          window.fastLEDEvents.on('ui:changed', ({ elementId, value }) => {
            changes.push([elementId, value]);
          });
          window.stopUIPlayback();
          return changes.filter(([id]) => id === '10');
        }""") == [["10", False], ["10", True]]


@pytest.mark.parametrize("outer", ["load", "clear"])
def test_recording_loaded_while_a_replay_lets_go_is_kept(
    sketch: Page, outer: str
) -> None:
    """Save and Replay must mean the same recording."""
    page = sketch
    _hold_two_buttons(page)
    assert page.evaluate(
        """(outer) => {
          const recording = (value) => ({
            recording: { version: '1.0', metadata: {} },
            events: [{ timestamp: value, type: 'update', elementId: '1',
              data: { value, previousValue: 5 } }],
          });
          let done = false;
          window.fastLEDEvents.on('ui:changed', () => {
            if (done) return;
            done = true;
            window.loadUIRecordingForPlayback(recording(200));
          });
          if (outer === 'load') window.loadUIRecordingForPlayback(recording(100));
          else window.clearUIRecording();
          return [JSON.parse(window.exportUIRecording()).events[0].timestamp,
            window.getUIPlaybackStatus().totalDuration];
        }""",
        outer,
    ) == [200, 200]


def test_change_not_yet_sent_does_not_reach_the_next_sketch(sketch: Page) -> None:
    """A hidden page draws no frames, so it can wait until that sketch runs."""
    page = sketch
    page.evaluate("""async () => {
          const runtime = window.fastLEDRuntime;
          const frames = [];
          const real = window.requestAnimationFrame;
          window.requestAnimationFrame = (callback) => frames.push(callback);
          runtime.setUiValue('1', 77);
          window.requestAnimationFrame = real;
          await runtime.attachCanvas(document.createElement('canvas'));
          frames.forEach((callback) => callback(performance.now()));
          runtime.setUiValue('3', 2, true);
        }""")
    _wait_for_changes(page, 1)
    assert _received(page) == [("3", 2)]


def test_button_pressed_again_in_answer_to_the_replay_stays_down(sketch: Page) -> None:
    """Only the replay's own change of a control counts as the replay's."""
    page = sketch
    _load(page, Update(0, "5", True, False), Update(60000, "5", False, True))
    page.evaluate("""() => {
          let done = false;
          window.fastLEDEvents.on('ui:changed', () => {
            if (done) return;
            done = true;
            window.fastLEDRuntime.setUiValue('5', false, true);
            window.fastLEDRuntime.setUiValue('5', true, true);
          });
          window.startUIPlayback();
        }""")
    _wait_for_changes(page, 3)
    page.evaluate("window.stopUIPlayback()")
    assert _received(page) == [("5", True), ("5", False), ("5", True)]


def test_seek_does_not_press_a_button(sketch: Page) -> None:
    """A press makes the sketch act; a seek only restores the state."""
    page = sketch
    _load(
        page,
        Update(100, "5", True, False),
        Update(200, "4", True, False),
        Update(500, "5", False, True),
    )
    page.evaluate("window.seekUIPlayback(300)")
    _wait_for_changes(page, 1)
    assert _received(page) == [("4", True)]
    # It still lets go of a button that is down.
    page.evaluate("window.fastLEDRuntime.setUiValue('5', true, true)")
    page.evaluate("window.seekUIPlayback(600)")
    _wait_for_changes(page, 3)
    assert _received(page) == [("4", True), ("5", True), ("5", False)]


def test_recording_stops_when_it_is_full(sketch: Page) -> None:
    """Dropping events instead would make the replay differ from what happened."""
    page = sketch
    assert page.evaluate(
        """() => {
          console.log = () => {}; // Not 10,000 lines through the test browser
          window.startUIRecording();
          for (let i = 0; i < 10050; i += 1) {
            window.fastLEDEvents.emit('ui:changed', { elementId: '1', value: i, previousValue: i - 1 });
          }
          const { isRecording } = window.getUIRecordingStatus();
          const { events } = JSON.parse(window.exportUIRecording());
          const updates = events.filter((event) => event.type === 'update');
          return [isRecording, events.length, updates[0].data.value];
        }"""
    ) == [False, 10000, 0]
    expect(page.get_by_text("Recording stopped: it reached")).to_be_visible()


def test_recording_limit_holds_when_controls_are_added_together(sketch: Page) -> None:
    page = sketch
    assert page.evaluate(
        """() => {
          console.log = () => {};
          window.startUIRecording();
          for (let i = window.getUIRecordingStatus().eventCount; i < 9999; i += 1) {
            window.fastLEDEvents.emit('ui:changed', { elementId: '1', value: i, previousValue: i - 1 });
          }
          const elements = [101, 102].map((id) => ({ type: 'checkbox', id, name: `New ${id}`, value: false }));
          const data = { type: 'ui_elements_add', payload: { elements } };
          window.fastLEDWorkerManager.worker.dispatchEvent(new MessageEvent('message', { data }));
          const { isRecording, eventCount } = window.getUIRecordingStatus();
          return [isRecording, eventCount];
        }"""
    ) == [False, 10000]
    expect(page.get_by_text("Recording stopped: it reached")).to_be_visible()


def test_replay_first_restores_old_values_without_a_snapshot(sketch: Page) -> None:
    """Old recordings may lack the `add` event that holds a control's first value."""
    page = sketch
    page.get_by_label("Reverse").check(force=True)
    _wait_for_changes(page, 1)
    _load(page, Update(60000, "4", True, False))
    page.evaluate("() => window.startUIPlayback()")
    _wait_for_changes(page, 2)
    assert _received(page) == [("4", True), ("4", False)]


def test_replay_lasts_as_long_as_the_recording(sketch: Page) -> None:
    page = sketch
    page.evaluate("""() => {
          window.loadUIRecordingForPlayback({
            recording: { version: '1.0', metadata: { totalDuration: 60000 } },
            events: [{ timestamp: 1, type: 'update', elementId: '1', data: { value: 7 } }],
          });
          window.startUIPlayback();
        }""")
    _wait_for_changes(page, 1)
    assert page.evaluate("() => window.getUIPlaybackStatus().isPlaying") is True
    page.evaluate("() => window.setUIPlaybackSpeed(10)")
    page.evaluate("() => window.pauseUIPlayback()")
    page.evaluate("() => window.seekUIPlayback(59990)")
    page.evaluate("() => window.startUIPlayback()")
    _wait_for_replay_end(page)


def test_replay_waits_out_a_gap_longer_than_a_browser_timer(sketch: Page) -> None:
    page = sketch
    _load(page, Update(3_000_000_000, "1", 77, 128))
    assert (
        page.evaluate("""async () => {
          window.startUIPlayback();
          await new Promise((done) => setTimeout(done, 200));
          return window.getUIPlaybackStatus().currentEventIndex;
        }""")
        == 0
    )
    assert _received(page) == []


@pytest.mark.parametrize("action", ["pause", "stop"])
def test_listener_can_end_the_replay_it_hears(sketch: Page, action: str) -> None:
    page = sketch
    _load(page, Update(1, "1", 10, 128), Update(50, "1", 20, 10))
    assert page.evaluate(
        """async (action) => {
          const values = [];
          window.fastLEDEvents.on('ui:changed', ({ value }) => {
            values.push(value);
            window[`${action}UIPlayback`]();
          });
          window.startUIPlayback();
          await new Promise((done) => setTimeout(done, 400));
          return values;
        }""",
        action,
    ) == [10]


def test_listener_can_seek_back_from_the_change_it_hears(sketch: Page) -> None:
    page = sketch
    _load(page, Update(1, "1", 10, 128))
    page.evaluate("""() => {
          window.fastLEDEvents.on('ui:changed', ({ value }) => {
            if (value !== 10) return;
            window.pauseUIPlayback();
            window.seekUIPlayback(0);
          });
          window.startUIPlayback();
        }""")
    _wait_for_changes(page, 2)
    assert _received(page) == [("1", 10), ("1", 128)]
    expect(page.get_by_role("slider", name="Brightness")).to_have_value("128")


@pytest.mark.parametrize("action", ["startUIPlayback()", "seekUIPlayback(30000)"])
def test_stop_also_ends_the_restoring_of_controls(sketch: Page, action: str) -> None:
    page = sketch
    _load(page, Update(60000, "1", 5, 128), Update(60000, "4", True, False))
    assert page.evaluate(
        """(action) => {
          window.fastLEDWorkerManager.setUiValue('1', 200, true);
          window.fastLEDWorkerManager.setUiValue('4', true, true);
          const heard = [];
          window.fastLEDEvents.on('ui:changed', ({ elementId }) => {
            heard.push(elementId);
            window.stopUIPlayback();
          });
          new Function(`window.${action}`)();
          return [heard, window.getUIPlaybackStatus().currentTimestamp];
        }""",
        action,
    ) == [["1"], 0]


def test_replay_restores_a_control_added_without_a_value(sketch: Page) -> None:
    page = sketch
    page.evaluate("""() => {
          window.fastLEDWorkerManager.setUiValue('1', 200, true);
          window.loadUIRecordingForPlayback({
            recording: { version: '1.0', metadata: {} },
            events: [
              { timestamp: 0, type: 'add', elementId: '1', data: {} },
              { timestamp: 60000, type: 'update', elementId: '1', data: { value: 5, previousValue: 128 } },
            ],
          });
          window.startUIPlayback();
        }""")
    _wait_for_changes(page, 2)
    assert _received(page) == [("1", 200), ("1", 128)]


def test_overdue_changes_share_one_timer(sketch: Page) -> None:
    """Browsers hold back chains of short timers, which slowed fast replays."""
    page = sketch
    _load(page, *(Update(i, "1", i % 2, 128) for i in range(1, 201)))
    page.evaluate("""() => {
          const original = window.setTimeout;
          window.timers = 0;
          window.setTimeout = (...args) => { window.timers += 1; return original(...args); };
          window.startUIPlayback();
          const start = performance.now();
          while (performance.now() - start < 300); // All 200 changes are now overdue
        }""")
    page.wait_for_function("() => !window.getUIPlaybackStatus().isPlaying")
    assert page.evaluate("() => window.timers < 100") is True
    _wait_for_changes(page, 200)


def test_stop_works_while_many_changes_are_overdue(sketch: Page) -> None:
    page = sketch
    _load(page, *(Update(0, "1", i % 2, 128) for i in range(5000)))
    assert (
        page.evaluate("""async () => {
          console.log = () => {};
          let heard = 0;
          window.fastLEDEvents.on('ui:changed', () => {
            heard += 1;
            if (heard === 1) setTimeout(window.stopUIPlayback, 0);
          });
          window.startUIPlayback();
          await new Promise((done) => setTimeout(done, 1000));
          return heard < 5000;
        }""")
        is True
    )


def test_recording_started_during_a_seek_holds_no_seek_changes(sketch: Page) -> None:
    page = sketch
    _load(page, Update(1, "1", 5, 128), Update(1, "4", True, False))
    assert (
        page.evaluate("""() => {
          let started = false;
          window.fastLEDEvents.on('ui:changed', () => {
            if (started) return;
            started = true;
            window.startUIRecording();
          });
          window.seekUIPlayback(1);
          return window.stopUIRecording().events.filter((event) => event.type === 'update').length;
        }""")
        == 0
    )


def test_recording_does_not_start_when_the_controls_fill_it(sketch: Page) -> None:
    page = sketch
    assert page.evaluate("""() => {
          console.log = () => {};
          const elements = Array.from({ length: 10050 }, (_, i) => ({ type: 'none', id: 1000 + i, name: 'x' }));
          const data = { type: 'ui_elements_add', payload: { elements } };
          window.fastLEDWorkerManager.worker.dispatchEvent(new MessageEvent('message', { data }));
          window.startUIRecording();
          const { isRecording, eventCount } = window.getUIRecordingStatus();
          return [isRecording, eventCount];
        }""") == [False, 10000]


def test_replay_wins_over_a_file_still_being_read(sketch: Page, tmp_path: Path) -> None:
    page = sketch
    file = tmp_path / "old.json"
    file.write_text(json.dumps(LEGACY_RECORDING), encoding="utf-8")
    _load(page, Update(60000, "1", 5, 128))
    page.evaluate("""() => {
          const read = File.prototype.text;
          const gate = new Promise((open) => { window.finishReading = open; });
          File.prototype.text = async function () { await gate; return read.call(this); };
        }""")
    page.get_by_label("Action recording file").set_input_files(file)
    assert page.evaluate("""async () => {
          window.startUIPlayback();
          window.finishReading();
          await new Promise((done) => setTimeout(done, 300));
          const { isPlaying, totalDuration } = window.getUIPlaybackStatus();
          return [isPlaying, totalDuration];
        }""") == [True, 60000]


def test_unreadable_file_is_reported(sketch: Page, tmp_path: Path) -> None:
    page = sketch
    file = tmp_path / "old.json"
    file.write_text(json.dumps(LEGACY_RECORDING), encoding="utf-8")
    page.evaluate(
        "() => { File.prototype.text = () => Promise.reject(new Error('gone')); }"
    )
    page.get_by_label("Action recording file").set_input_files(file)
    expect(page.get_by_text("That file could not be read")).to_be_visible()


@pytest.mark.parametrize(
    ("newer_action", "expected_changes"),
    [
        ("window.loadUIRecordingForPlayback(newer)", 1),
        ("window.clearUIRecording()", 0),
        ("window.startUIRecording()", 0),
    ],
)
def test_slow_file_does_not_replace_something_newer(
    sketch: Page, tmp_path: Path, newer_action: str, expected_changes: int
) -> None:
    page = sketch
    file = tmp_path / "old.json"
    file.write_text(json.dumps(LEGACY_RECORDING), encoding="utf-8")
    page.evaluate("""() => {
          const read = File.prototype.text;
          const gate = new Promise((open) => { window.finishReading = open; });
          File.prototype.text = async function () { await gate; return read.call(this); };
        }""")
    page.get_by_label("Action recording file").set_input_files(file)
    page.evaluate(
        """async ([action, expected]) => {
          const event = { timestamp: 1, type: 'update', elementId: '1', data: { value: 9 } };
          const newer = { recording: { version: '1.0', metadata: {} }, events: [event] };
          new Function('newer', action)(newer);
          window.finishReading();
          await new Promise((done) => setTimeout(done, 300));
          const recording = JSON.parse(window.exportUIRecording() ?? '{"events":[]}');
          const changes = recording.events.filter((e) => e.type === 'update').length;
          if (changes !== expected) throw new Error(`${changes} changes, not ${expected}`);
        }""",
        [newer_action, expected_changes],
    )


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
    page.get_by_role("group", name="Log filter").get_by_role(
        "button", name="Engine"
    ).click()
    for text in expected:
        expect(page.locator("#fl-log-dock-list")).to_contain_text(text)
