"""Audio playback, level meter, PNG capture and worker log delivery (#5731)."""

import base64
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


def _sketch_js() -> str:
    """A sketch with an audio control and a layout that arrives late."""
    return (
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


@pytest.fixture
def sketch(fresh_page: Page, mock_server_url: str) -> Iterator[Page]:
    """The sketch of `_sketch_js`, running."""
    page = fresh_page
    page.request.get(f"{mock_server_url}/_mode/controls")
    page.add_init_script(PROBES)
    page.route(
        "**/fastled.js",
        lambda route: route.fulfill(body=_sketch_js(), content_type="text/javascript"),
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


def _expect_lit_saved_picture(page: Page) -> None:
    """Press Save PNG and look for a lit pixel in the downloaded file."""
    # Software rendering of the 2048 x 2048 canvas takes seconds on a busy host.
    with page.expect_download(timeout=60000) as download:
        page.get_by_role("button", name="Save PNG").click()
    png = base64.b64encode(download.value.path().read_bytes()).decode()
    assert page.evaluate(
        """async (png) => {
          const file = await fetch('data:image/png;base64,' + png);
          const picture = await createImageBitmap(await file.blob());
          const canvas = document.createElement('canvas');
          canvas.width = picture.width;
          canvas.height = picture.height;
          const context = canvas.getContext('2d');
          context.drawImage(picture, 0, 0);
          const { data } = context.getImageData(0, 0, canvas.width, canvas.height);
          return data.some((value, i) => i % 4 < 3 && value > 4);
        }""",
        png,
    )


@pytest.mark.parametrize("renderer", ["Bloom", "Tile"])
def test_saved_png_of_a_paused_sketch_is_not_black(sketch: Page, renderer: str) -> None:
    sketch.get_by_role("button", name=renderer, exact=True).click()
    sketch.evaluate("window.drawnBefore = globalThis.fastLEDFrameCount")
    sketch.wait_for_function("globalThis.fastLEDFrameCount > window.drawnBefore + 3")
    sketch.get_by_role("button", name="Pause", exact=True).click()
    sketch.wait_for_timeout(500)
    _expect_lit_saved_picture(sketch)


def test_saved_png_is_not_black_when_the_page_draws(sketch: Page) -> None:
    """WebKitGTK has no WebGL2 in workers, so the page itself draws there."""
    sketch.add_init_script("OffscreenCanvas.prototype.getContext = () => null;")
    sketch.reload()
    sketch.wait_for_function(
        "globalThis.fastLEDFrameCount > 3 && window.fastLEDRuntime.renderOnMainThread"
    )
    sketch.wait_for_timeout(500)
    _expect_lit_saved_picture(sketch)


def test_png_capture_finishes_when_playback_stops(sketch: Page) -> None:
    assert sketch.evaluate(
        """async () => {
          const runtime = window.fastLEDRuntime;
          const capture = runtime.sendMessageWithResponse(
            { type: 'fastled_test_capture' }, [], 30000);
          const stop = runtime.sendMessageWithResponse({ type: 'stop' }, [], 5000);
          const [picture] = await Promise.all([capture, stop]);
          return picture.stats.nonBlackPixels > 0;
        }"""
    )


def test_png_saved_before_the_first_picture_does_not_spoil_later_ones(
    sketch: Page,
) -> None:
    """The first user of the canvas decides for good if its picture is kept."""
    # The sketch shows its first LEDs only after the first capture request.
    held = (
        _sketch_js()
        .replace(
            "if (name === 'getFrameData') {",
            """if (name === 'getFrameData' && !globalThis.sawCapture) {
        globalThis.addEventListener('message', (event) => {
          if (event.data.type === 'fastled_test_capture') globalThis.sawCapture = true;
        });
      }
      if (name === 'getFrameData') {""",
        )
        .replace(
            "JSON.stringify([{ strip_id: 0, type: 'r8g8b8' }])",
            "globalThis.sawCapture ? JSON.stringify([{ strip_id: 0, type: 'r8g8b8' }]) : '[]'",
        )
    )
    assert held.count("sawCapture") == 3
    sketch.route(
        "**/fastled.js",
        lambda route: route.fulfill(body=held, content_type="text/javascript"),
    )
    sketch.reload()
    sketch.wait_for_function(
        "window.pageConsole.some((line) => line.includes('FlowRing frame 1'))"
    )
    assert sketch.evaluate(
        """async () => {
          const { stats } = await window.fastLEDRuntime.sendMessageWithResponse(
            { type: 'fastled_test_capture' }, [], 30000);
          window.drawnBefore = globalThis.fastLEDFrameCount;
          return stats.nonBlackPixels === 0;
        }"""
    )
    sketch.wait_for_function("globalThis.fastLEDFrameCount > window.drawnBefore + 3")
    sketch.get_by_role("button", name="Pause", exact=True).click()
    sketch.wait_for_timeout(500)
    _expect_lit_saved_picture(sketch)


def test_late_layout_is_reported_on_the_page_console(sketch: Page) -> None:
    """FastLED/cli forwards the page console, not the worker's, to its log."""
    sketch.wait_for_function(
        "window.pageConsole.some((line) => line.includes('[fastled] late screenmap recovered'))",
        timeout=STARTUP_TIMEOUT_MS,
    )
