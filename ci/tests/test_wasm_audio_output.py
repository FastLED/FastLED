"""Audio playback, level meter, PNG capture and worker log delivery (#5731)."""

import math
import struct
from collections.abc import Iterator

import pytest
from playwright.sync_api import Page, Route

from ci.tests.test_wasm_react_frontend import (
    STARTUP_TIMEOUT_MS,
    _mock_wasm_js,
    browser_page,
    built_dist,
    fresh_page,
    mock_server_url,
)


# Imported so that pytest finds them.
__all__ = ["browser_page", "built_dist", "fresh_page", "mock_server_url"]

pytestmark = pytest.mark.slow

# Route everything the page plays through an analyser the test can read, and
# keep what the page itself prints: Playwright also reports worker messages.
PROBES = """
(() => {
  const real = Object.getOwnPropertyDescriptor(BaseAudioContext.prototype, 'destination').get;
  let speaker = null;
  Object.defineProperty(BaseAudioContext.prototype, 'destination', {
    get() {
      if (!speaker) {
        speaker = this.createAnalyser();
        speaker.connect(real.call(this));
      }
      return speaker;
    },
  });
  window.speakerPeak = () => {
    if (!speaker) return 0;
    const data = new Float32Array(speaker.fftSize);
    speaker.getFloatTimeDomainData(data);
    return Math.max(...data.map(Math.abs));
  };
  window.pageConsole = [];
  const log = console.log.bind(console);
  console.log = (...args) => { window.pageConsole.push(args.join(' ')); log(...args); };
})();
"""


def _wav(left: float, right: float, tone_seconds: float, total_seconds: float) -> bytes:
    """A stereo 440 Hz tone followed by silence."""
    rate = 44100
    frames = bytearray()
    for i in range(int(rate * total_seconds)):
        tone = (
            math.sin(2 * math.pi * 440 * i / rate) if i < rate * tone_seconds else 0.0
        )
        frames += struct.pack(
            "<hh", int(32767 * left * tone), int(32767 * right * tone)
        )
    header = b"RIFF" + struct.pack("<I", 36 + len(frames)) + b"WAVEfmt "
    header += struct.pack("<IHHIIHH", 16, 1, 2, rate, rate * 4, 4, 16)
    return header + b"data" + struct.pack("<I", len(frames)) + bytes(frames)


@pytest.fixture
def sketch(fresh_page: Page, mock_server_url: str) -> Iterator[Page]:
    """A running sketch with an audio control and a layout that arrives late."""
    page = fresh_page
    page.request.get(f"{mock_server_url}/_mode/controls")
    page.add_init_script(PROBES)
    body = (
        _mock_wasm_js(True)
        .replace("{ id: 5,", "{ id: 9, name: 'Audio', type: 'audio' }, { id: 5,")
        .replace("event: 'set_canvas_map'", "event: 'none'")
        .replace(
            "if (name === 'getScreenMapData' ||",
            """if (name === 'getScreenMapData') {
        return (sizePtr) => {
          if (frame === 0) return 0;
          const map = { x: [0, 1, 2, 3], y: [0, 0, 1, 1] };
          const { ptr, len } = writeUtf8(JSON.stringify({ 0: { strips: { 0: { map, diameter: 0.5 } } } }));
          HEAP32[sizePtr >> 2] = len;
          return ptr;
        };
      }
      if (""",
        )
    )
    page.route(
        "**/fastled.js",
        lambda route: route.fulfill(body=body, content_type="text/javascript"),
    )
    page.goto(f"{mock_server_url}/")
    page.wait_for_function("globalThis.fastLEDFrameCount > 3")
    yield page


def _play(page: Page, wav: bytes) -> None:
    def serve(route: Route) -> None:
        route.fulfill(body=wav, content_type="audio/wav")

    page.route("**/track.wav", serve)
    # The click is the user gesture that lets the browser play audio.
    page.get_by_role("button", name="Pulse").click()
    page.evaluate("() => window.fastLEDRuntime.audio.loadUrl('./track.wav')")


def test_right_channel_of_a_stereo_file_is_audible(sketch: Page) -> None:
    _play(sketch, _wav(0.0, 0.8, 20, 20))
    sketch.wait_for_function("window.speakerPeak() > 0.2", timeout=STARTUP_TIMEOUT_MS)


def test_analysis_path_does_not_add_to_the_volume(sketch: Page) -> None:
    _play(sketch, _wav(0.4, 0.4, 20, 20))
    sketch.wait_for_function("window.speakerPeak() > 0.3", timeout=STARTUP_TIMEOUT_MS)
    sketch.wait_for_timeout(500)
    assert sketch.evaluate("window.speakerPeak() < 0.5")


def test_level_meter_falls_to_zero_during_silence(sketch: Page) -> None:
    _play(sketch, _wav(0.8, 0.8, 2, 30))
    sketch.wait_for_function(
        "parseFloat(document.querySelector('.fl-audio-meter-fill')?.style.width) > 50",
        timeout=STARTUP_TIMEOUT_MS,
    )
    sketch.wait_for_function(
        "document.querySelector('audio').currentTime > 3", timeout=STARTUP_TIMEOUT_MS
    )
    assert sketch.evaluate("!document.querySelector('audio').paused")
    sketch.wait_for_function(
        "document.querySelector('.fl-audio-meter-fill').style.width === '0%'",
        timeout=5_000,
    )


def test_concurrent_png_captures_each_get_a_picture(sketch: Page) -> None:
    assert sketch.evaluate(
        """async () => {
          const capture = () => window.fastLEDRuntime.sendMessageWithResponse(
            { type: 'fastled_test_capture', payload: {} }, [], 20000);
          const results = await Promise.all([capture(), capture(), capture()]);
          return results.every((r) => r.bytes.byteLength > 0);
        }"""
    )


def test_png_capture_finishes_when_playback_stops(sketch: Page) -> None:
    """A capture that was waiting when the sketch stopped is still answered."""
    assert sketch.evaluate(
        """async () => {
          const runtime = window.fastLEDRuntime;
          const capture = runtime.sendMessageWithResponse(
            { type: 'fastled_test_capture', payload: {} }, [], 30000);
          const stop = runtime.sendMessageWithResponse({ type: 'stop' }, [], 5000);
          const [picture] = await Promise.all([capture, stop]);
          return picture.bytes.byteLength > 0 && picture.stats.nonBlackPixels > 0;
        }"""
    )


def test_png_capture_of_a_paused_sketch_shows_the_last_frame(sketch: Page) -> None:
    sketch.get_by_role("button", name="Pause", exact=True).click()
    sketch.wait_for_timeout(500)
    assert sketch.evaluate(
        """async () => {
          const picture = await window.fastLEDRuntime.sendMessageWithResponse(
            { type: 'fastled_test_capture', payload: {} }, [], 30000);
          return picture.stats.nonBlackPixels > 0;
        }"""
    )


# A 250 Hz display: the renderer limits itself to 60 fps and skips most frames.
FAST_DISPLAY = """{
  const callbacks = new Map();
  let last = 0;
  self.requestAnimationFrame = (f) => { callbacks.set(++last, f); return last; };
  self.cancelAnimationFrame = (id) => callbacks.delete(id);
  setInterval(() => {
    const due = [...callbacks.values()];
    callbacks.clear();
    const now = performance.now();
    for (const f of due) f(now);
  }, 4);
}
"""


def test_png_captures_on_a_fast_display_are_never_blank(sketch: Page) -> None:
    def serve_worker(route: Route) -> None:
        response = route.fetch()
        route.fulfill(response=response, body=FAST_DISPLAY + response.text())

    sketch.route("**/fastled_background_worker.js*", serve_worker)
    sketch.reload()
    sketch.wait_for_function("globalThis.fastLEDFrameCount > 3")
    assert sketch.evaluate(
        """async () => {
          const send = (type) => window.fastLEDRuntime.sendMessageWithResponse(
            { type, payload: {} }, [], 30000);
          const capture = async () =>
            (await send('fastled_test_capture')).stats.nonBlackPixels > 0;
          const pictures = [];
          for (let i = 0; i < 4; i++) {
            pictures.push(await capture());
            const stopping = capture();
            await send('stop');
            pictures.push(await stopping, await capture());
            await send('start');
          }
          return pictures.every(Boolean);
        }"""
    )


def test_late_layout_is_reported_on_the_page_console(sketch: Page) -> None:
    """FastLED/cli forwards the page console, not the worker's, to its log."""
    sketch.wait_for_function(
        "window.pageConsole.some((line) => line.includes('[fastled] late screenmap recovered'))",
        timeout=STARTUP_TIMEOUT_MS,
    )
