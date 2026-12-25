"""Browser layout and interaction regressions for the React WASM frontend (#5729)."""

import hashlib
import json
import os
import re
import threading
from collections.abc import Callable, Iterator
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.parse import urlparse

import pytest
from playwright.sync_api import (
    ConsoleMessage,
    Page,
    Response,
    Route,
    WebSocketRoute,
    expect,
    sync_playwright,
)
from playwright.sync_api import Error as PlaywrightError

from ci.esbuild_frontend import build_dist
from ci.util.json_types import as_object, get_bool, get_str, load_json


pytestmark = pytest.mark.slow

# Longer than the app's own 30 s limits, so a hung startup still fails the test
# while a busy host does not.
STARTUP_TIMEOUT_MS = 60_000


def _mock_wasm_js(with_controls: bool) -> str:
    controls_block = (
        """
            if (typeof globalThis.FastLED_onUiElementsAdded === 'function') {
              globalThis.FastLED_onUiElementsAdded([
                { id: 1, name: 'Brightness', type: 'slider', value: 128, min: 0, max: 255, step: 1, group: 'Display' },
                { id: 2, name: 'Flow Speed', type: 'slider', value: 42, min: 1, max: 100, step: 1, group: 'Display' },
                { id: 3, name: 'Palette', type: 'dropdown', value: 0, options: ['Ocean', 'Heat', 'Rainbow'], group: 'Display' },
                { id: 4, name: 'Reverse', type: 'checkbox', value: false, group: 'Display' },
                { id: 5, name: 'Pulse', type: 'button', value: false, group: 'Actions' },
                { id: 6, name: 'LED Count', type: 'number', value: 64, min: 1, max: 256, step: 1, group: 'Actions' },
                { id: 7, name: 'About', type: 'help', markdownContent: 'Smoke test sketch', group: 'Actions' },
              ]);
            }
        """
        if with_controls
        else ""
    )
    return f"""
async function fastled(moduleConfig = {{}}) {{
  const mem = new ArrayBuffer(65536);
  const HEAPU8 = new Uint8Array(mem);
  const HEAP32 = new Int32Array(mem);
  let heapCursor = 64;
  let controlsAdded = false;
  let frame = 0;

  function writeUtf8(str) {{
    const bytes = new TextEncoder().encode(str);
    const ptr = heapCursor;
    heapCursor += bytes.length + 16;
    if (heapCursor > 60000) heapCursor = 64;
    HEAPU8.set(bytes, ptr);
    HEAPU8[ptr + bytes.length] = 0;
    return {{ ptr, len: bytes.length }};
  }}

  return {{
    HEAPU8,
    HEAP32,
    _malloc(n) {{
      const p = heapCursor;
      heapCursor += ((n + 7) & ~7);
      if (heapCursor > 60000) heapCursor = 64;
      return p;
    }},
    _free() {{}},
    lengthBytesUTF8: (str) => new TextEncoder().encode(str).length,
    stringToUTF8(str, ptr) {{
      const bytes = new TextEncoder().encode(str);
      HEAPU8.set(bytes, ptr);
      HEAPU8[ptr + bytes.length] = 0;
    }},
    ccall(name, _ret, _types, args) {{
      if (name === 'jsAppendFile') {{
        const [pathPtr, dataPtr, len] = args;
        const path = new TextDecoder().decode(HEAPU8.subarray(pathPtr, HEAPU8.indexOf(0, pathPtr)));
        const text = new TextDecoder().decode(HEAPU8.subarray(dataPtr, dataPtr + len));
        moduleConfig.print(`vfs ${{path}}=${{text}}`);
        return path.includes('rejected') ? 0 : 1;
      }}
      return 1;
    }},
    getValue(ptr) {{
      return HEAP32[ptr >> 2];
    }},
    UTF8ToString(ptr, len) {{
      const slice = typeof len === 'number' ? HEAPU8.subarray(ptr, ptr + len) : HEAPU8.subarray(ptr);
      return new TextDecoder().decode(slice);
    }},
    cwrap(name) {{
      if (name === 'extern_setup') {{
        return () => {{
          if (moduleConfig.print) {{
            moduleConfig.print('FlowRing setup complete');
          }}
          if (typeof globalThis.FastLED_onStripUpdate === 'function') {{
            globalThis.FastLED_onStripUpdate({{
              event: 'set_canvas_map',
              strip_id: 0,
              map: {{ x: [0, 1, 2, 3], y: [0, 0, 1, 1] }},
              diameter: 0.5,
            }});
          }}
          if (!controlsAdded) {{
            controlsAdded = true;
            {controls_block}
          }}
          return 0;
        }};
      }}
      if (name === 'extern_loop') {{
        return () => {{
          frame += 1;
          if (frame === 1 && moduleConfig.print) {{
            moduleConfig.print('FlowRing frame 1');
          }}
          return 0;
        }};
      }}
      if (name === 'getFrameData') {{
        return (sizePtr) => {{
          const {{ ptr, len }} = writeUtf8(JSON.stringify([{{ strip_id: 0, type: 'r8g8b8' }}]));
          HEAP32[sizePtr >> 2] = len;
          return ptr;
        }};
      }}
      if (name === 'getStripPixelData') {{
        return (_stripId, sizePtr) => {{
          const ptr = heapCursor;
          heapCursor += 32;
          if (heapCursor > 60000) heapCursor = 64;
          for (let i = 0; i < 12; i += 3) {{
            HEAPU8[ptr + i] = 255;
            HEAPU8[ptr + i + 1] = 80;
            HEAPU8[ptr + i + 2] = 30;
          }}
          HEAP32[sizePtr >> 2] = 12;
          return ptr;
        }};
      }}
      if (name === 'processUiInput') {{
        return (json) => moduleConfig.print(`ui ${{json}}`);
      }}
      if (name === 'getScreenMapData' || name === 'getUiUpdateData') {{
        return () => 0;
      }}
      return () => 0;
    }},
  }};
}}
"""


def _mime_type(path: Path) -> str:
    return {
        ".html": "text/html; charset=utf-8",
        ".js": "text/javascript; charset=utf-8",
        ".css": "text/css; charset=utf-8",
        ".json": "application/json; charset=utf-8",
        ".woff2": "font/woff2",
        ".ttf": "font/ttf",
        ".svg": "image/svg+xml",
    }.get(path.suffix, "application/octet-stream")


@pytest.fixture(scope="module")
def built_dist() -> Path:
    return build_dist()


@pytest.fixture(scope="module")
def mock_server_url(built_dist: Path) -> Iterator[str]:
    state = {"with_controls": True}

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, format: str, *args: object) -> None:
            del format, args

        def do_GET(self) -> None:
            parsed = urlparse(self.path)
            req_path = parsed.path.lstrip("/")
            if req_path == "_mode/empty":
                state["with_controls"] = False
                self._send(200, "text/plain", b"ok")
                return
            if req_path == "_mode/controls":
                state["with_controls"] = True
                self._send(200, "text/plain", b"ok")
                return
            if not req_path:
                req_path = "index.html"
            if req_path == "fastled.js":
                body = _mock_wasm_js(state["with_controls"]).encode("utf-8")
                self._send(200, "text/javascript; charset=utf-8", body)
                return
            if req_path == "asset_manifest.json":
                self._send(
                    200,
                    "application/json; charset=utf-8",
                    json.dumps({}).encode("utf-8"),
                )
                return
            if req_path == "files.json":
                self._send(
                    200,
                    "application/json; charset=utf-8",
                    json.dumps([]).encode("utf-8"),
                )
                return
            target = (built_dist / req_path).resolve()
            if target.is_file() and built_dist.resolve() in target.parents:
                self._send(200, _mime_type(target), target.read_bytes())
                return
            self._send(404, "text/plain", f"missing: {req_path}".encode("utf-8"))

        def _send(self, code: int, content_type: str, body: bytes) -> None:
            self.send_response(code)
            self.send_header("Content-Type", content_type)
            self.send_header("Content-Length", str(len(body)))
            self.end_headers()
            self.wfile.write(body)

    server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
    port = server.server_address[1]
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        yield f"http://127.0.0.1:{port}"
    finally:
        server.shutdown()
        server.server_close()


@pytest.fixture(scope="module")
def browser_page() -> Iterator[Page]:
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(
            args=["--use-angle=swiftshader", "--enable-unsafe-swiftshader"],
            env={
                key: value
                for key, value in os.environ.items()
                if key not in ("DISPLAY", "WAYLAND_DISPLAY")
            },
        )
        context = browser.new_context(viewport={"width": 1440, "height": 900})
        page = context.new_page()
        yield page
        context.close()
        browser.close()


@pytest.mark.parametrize(
    ("width", "height"),
    [(1440, 900), (1024, 768), (800, 600), (390, 844)],
)
def test_react_frontend_layout_invariants(
    browser_page: Page, mock_server_url: str, width: int, height: int
) -> None:
    page = browser_page
    console_errors: list[str] = []
    page_errors: list[str] = []
    dup_three: list[str] = []
    failed_urls: list[str] = []

    def on_console(msg: ConsoleMessage) -> None:
        text = msg.text
        if "Multiple instances of Three.js" in text:
            dup_three.append(text)
        if msg.type == "error":
            console_errors.append(text)

    def on_pageerror(err: PlaywrightError) -> None:
        page_errors.append(str(err))

    def on_response(resp: Response) -> None:
        if resp.status >= 400 and "screenmap.json" not in resp.url:
            failed_urls.append(f"{resp.status} {resp.url}")

    page.on("console", on_console)
    page.on("pageerror", on_pageerror)
    page.on("response", on_response)
    try:
        page.request.get(f"{mock_server_url}/_mode/controls")
        page.set_viewport_size({"width": width, "height": height})
        page.goto(f"{mock_server_url}/", wait_until="networkidle")
        page.wait_for_selector(
            "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
        )

        raw_metrics: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
            """() => JSON.stringify((() => {
            const overflowX = document.documentElement.scrollWidth - window.innerWidth;
            const canvas = document.querySelector('#myCanvas');
            const controls = document.querySelector('#ui-controls');
            const canvasRect = canvas ? canvas.getBoundingClientRect() : null;
            const controlsRect = controls ? controls.getBoundingClientRect() : null;
            const overlaps = (a, b) =>
              !!(a && b && a.width > 0 && b.width > 0 &&
                 a.left < b.right - 1 && a.right > b.left + 1 &&
                 a.top < b.bottom - 1 && a.bottom > b.top + 1);

            let sliderOverlaps = 0;
            const sliderRows = document.querySelectorAll('#ui-controls .slider-control');
            for (const row of sliderRows) {
              const header = row.querySelector('.fl-control-row')?.getBoundingClientRect();
              const input = row.querySelector('input[type="range"]')?.getBoundingClientRect();
              if (overlaps(header, input)) {
                sliderOverlaps += 1;
              }
            }

            const landmarks = document.querySelectorAll('header, nav, main, aside').length;
            const ariaAttrs = document.querySelectorAll('[aria-label], [aria-pressed], [aria-expanded], [role]').length;
            return {
              overflowX,
              canvasOverlapsControls: overlaps(canvasRect, controlsRect),
              sliderCount: sliderRows.length,
              sliderOverlaps,
              landmarks,
              ariaAttrs,
            };
        })())"""
        )
        assert isinstance(raw_metrics, str)
        metrics = as_object(load_json(raw_metrics))
        overflow_x = metrics.get("overflowX")
        slider_count = metrics.get("sliderCount")
        slider_overlaps = metrics.get("sliderOverlaps")
        landmarks = metrics.get("landmarks")
        aria_attrs = metrics.get("ariaAttrs")

        assert isinstance(overflow_x, (int, float)) and overflow_x <= 0, (
            f"horizontal overflow at {width}x{height}: {metrics}"
        )
        assert not get_bool(metrics, "canvasOverlapsControls"), (
            f"canvas overlaps controls at {width}x{height}"
        )
        assert slider_count == 2
        assert slider_overlaps == 0, f"slider label/track overlap at {width}x{height}"
        assert isinstance(landmarks, int) and landmarks >= 4
        assert isinstance(aria_attrs, int) and aria_attrs >= 10
        assert dup_three == []
        assert failed_urls == []
        assert page_errors == []
        assert console_errors == []
    finally:
        page.remove_listener("console", on_console)
        page.remove_listener("pageerror", on_pageerror)
        page.remove_listener("response", on_response)


def test_react_frontend_interactions(browser_page: Page, mock_server_url: str) -> None:
    page = browser_page
    page.request.get(f"{mock_server_url}/_mode/controls")
    page.set_viewport_size({"width": 1280, "height": 800})
    page.goto(f"{mock_server_url}/", wait_until="networkidle")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )

    # Clicking canvas must NOT hijack into stdout drawer.
    page.click("#myCanvas")
    assert page.locator(".fl-drawer").count() == 0

    # Live Tile <-> Bloom switch must not reload the page.
    page.evaluate("() => { window.__stayAlive = true; }")
    page.click("button:has-text('Tile')")
    assert page.evaluate("() => window.__stayAlive === true")
    page.click("button:has-text('Bloom')")
    assert page.evaluate("() => window.__stayAlive === true")

    # Video Settings dialog opens and persists FPS to localStorage.
    page.click("button:has-text('Video')")
    page.wait_for_selector("#video-settings-popup[open]")
    page.select_option("#video-fps", "30")
    page.click("#video-settings-apply")
    persisted_fps: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "() => JSON.parse(localStorage.getItem('fastled.videoSettings.v1') || '{}').fps ?? null"
    )
    assert persisted_fps == 30

    # Serial Console separates sketch stdout from engine debug logs.
    page.click("button:has-text('Console')")
    page.wait_for_selector("#output")
    console_text = page.locator("#output").inner_text()
    assert "FlowRing setup complete" in console_text
    assert "[Worker" not in console_text

    # No-UI sketch (e.g. Blink) renders clean centered canvas without empty aside.
    page.request.get(f"{mock_server_url}/_mode/empty")
    page.goto(f"{mock_server_url}/", wait_until="networkidle")
    page.wait_for_selector("#myCanvas")
    page.wait_for_timeout(300)
    assert page.locator("#ui-controls").count() == 0


OUTPUT = "#output"
# The worker shares its thread with software rendering, so a busy host answers late.
expect.set_options(timeout=STARTUP_TIMEOUT_MS)


@pytest.fixture
def fresh_page(browser_page: Page) -> Iterator[Page]:
    """A page with its own routes and clock, in the shared browser."""
    browser = browser_page.context.browser
    assert browser is not None
    # Both pages would share one software GPU, and a second sketch animating there
    # starves this page of the animation frames that flush slider updates.
    browser_page.goto("about:blank")
    page = browser.new_page(viewport={"width": 1280, "height": 800})
    yield page
    page.close()


def _serve_controls(page: Page, url: str) -> None:
    page.request.get(f"{url}/_mode/controls")


def _fulfill(body: bytes) -> Callable[[Route], None]:
    def handler(route: Route) -> None:
        route.fulfill(
            body=body,
            content_type="application/octet-stream",
            headers={"Access-Control-Allow-Origin": "*"},
        )

    return handler


def test_controls_dispatch_expected_updates(
    fresh_page: Page, mock_server_url: str
) -> None:
    """#5733: every control type sends its exact value to processUiInput()."""
    page = fresh_page
    _serve_controls(page, mock_server_url)
    page.goto(f"{mock_server_url}/")
    page.get_by_label("Palette").select_option("1")
    expect(page.locator(OUTPUT)).to_contain_text('ui {"3":1}')
    page.get_by_role("slider", name="Brightness").fill("200")
    expect(page.locator(OUTPUT)).to_contain_text('ui {"1":200}')
    page.get_by_label("Reverse").check(force=True)
    expect(page.locator(OUTPUT)).to_contain_text('ui {"4":true}')
    page.get_by_role("button", name="Pulse").click()
    expect(page.locator(OUTPUT)).to_contain_text('ui {"5":true}')
    expect(page.locator(OUTPUT)).to_contain_text('ui {"5":false}')


def test_linked_assets_are_verified_before_the_sketch_sees_them(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    good = b"good"
    digest = hashlib.sha256(good).hexdigest()
    page.route("http://assets.test/good", _fulfill(good))
    page.route("http://assets.test/tampered", _fulfill(b"evil"))
    page.route(
        "**/asset_manifest.json",
        lambda route: route.fulfill(
            json={
                "data/ok.bin": {"url": "http://assets.test/good", "sha256": digest},
                "data/rescued.bin": {
                    "url": "http://assets.test/tampered",
                    "fallback": "http://assets.test/good",
                    "sha256": digest,
                },
                "data/bad.bin": {
                    "url": "http://assets.test/tampered",
                    "sha256": digest,
                },
                "data/short.bin": {"url": "http://assets.test/good", "size": 99},
            }
        ),
    )
    page.goto(f"{mock_server_url}/")
    expect(page.locator(OUTPUT)).to_contain_text("FlowRing setup complete")
    text = page.locator(OUTPUT).text_content() or ""
    before_setup = text.split("FlowRing setup complete")[0]
    assert sorted(re.findall(r"vfs (\S+)", before_setup)) == [
        "data/ok.bin=good",
        "data/rescued.bin=good",
    ]
    assert "vfs" not in text.split("FlowRing setup complete")[1]


def test_stalled_asset_times_out_and_play_cannot_skip_it(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    page.clock.install()
    stalled: list[Route] = []
    page.route("http://assets.test/stalled", stalled.append)
    page.route("http://assets.test/good", _fulfill(b"good"))
    page.route(
        "**/asset_manifest.json",
        lambda route: route.fulfill(
            json={
                "data/a.bin": {
                    "url": "http://assets.test/stalled",
                    "fallback": "http://assets.test/good",
                }
            }
        ),
    )
    with page.expect_request("http://assets.test/stalled"):
        page.goto(f"{mock_server_url}/")

    # The worker answers by now, but its files are not installed yet.
    page.get_by_role("button", name="Play").click()
    page.wait_for_timeout(300)
    assert "setup complete" not in (page.locator(OUTPUT).text_content() or "")

    page.clock.fast_forward(31_000)
    expect(page.locator(OUTPUT)).to_contain_text("FlowRing setup complete")
    text = page.locator(OUTPUT).text_content() or ""
    assert text.index("vfs data/a.bin=good") < text.index("FlowRing setup complete")


def test_short_local_file_is_reported_not_installed(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    page.route("**/data/*.txt", _fulfill(b"abcd"))
    page.route(
        "**/files.json",
        lambda route: route.fulfill(
            json=[
                {"path": "data/whole.txt", "size": 4},
                {"path": "data/short.txt", "size": 9},
            ]
        ),
    )
    page.goto(f"{mock_server_url}/")
    output = page.locator(OUTPUT)
    expect(output).to_contain_text("FlowRing setup complete")
    expect(output).to_contain_text("vfs data/whole.txt=abcd")
    expect(output).to_contain_text("Asset 'data/short.txt' is unavailable")
    expect(output).not_to_contain_text("vfs data/short.txt")


def test_rejected_file_install_releases_the_worker(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    page.route("**/data/*.txt", _fulfill(b"abcd"))
    page.route(
        "**/files.json",
        lambda route: route.fulfill(json=[{"path": "data/rejected.txt"}]),
    )
    page.goto(f"{mock_server_url}/")
    expect(page.get_by_role("alert")).to_contain_text("rejected the file append")
    assert page.evaluate("() => window.fastLEDRuntime.worker === null")


def test_sketch_output_reaches_the_browser_console(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    # Headless tools read sketch output here, not from the page.
    with page.expect_console_message(
        lambda message: message.text == "FlowRing setup complete"
    ):
        page.goto(f"{mock_server_url}/")


def test_crashing_loop_is_reported_once_in_the_browser_console(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    body = _mock_wasm_js(True).replace(
        "if (name === 'extern_setup') {",
        "if (name === 'extern_loop') return () => { throw new Error('loop trap'); };\n"
        "      if (name === 'extern_setup') {",
    )
    page.route(
        "**/fastled.js",
        lambda route: route.fulfill(body=body, content_type="text/javascript"),
    )
    errors: list[str] = []
    page.on(
        "console",
        lambda message: (
            errors.append(message.text) if message.type == "error" else None
        ),
    )
    with page.expect_console_message(lambda message: "loop trap" in message.text):
        page.goto(f"{mock_server_url}/")
    page.wait_for_timeout(500)
    assert [text for text in errors if "loop trap" in text] == [
        "Worker error: loop trap"
    ]


def test_failed_setup_releases_the_worker(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    body = _mock_wasm_js(True).replace(
        "moduleConfig.print('FlowRing setup complete');",
        "throw new Error('setup exploded');",
    )
    page.route(
        "**/fastled.js",
        lambda route: route.fulfill(body=body, content_type="text/javascript"),
    )
    page.goto(f"{mock_server_url}/")
    expect(page.get_by_role("alert")).to_contain_text("setup exploded")
    assert page.evaluate("() => window.fastLEDRuntime.worker === null")


def test_failed_initialization_releases_the_worker(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.route("**/fastled.js", lambda route: route.fulfill(status=500, body="no"))
    page.goto(f"{mock_server_url}/")
    expect(page.get_by_role("alert")).to_contain_text("HTTP 500")
    assert page.evaluate("() => window.fastLEDRuntime.worker === null")
    assert page.workers == []


def test_restored_page_keeps_running(fresh_page: Page, mock_server_url: str) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    page.goto(f"{mock_server_url}/")
    expect(page.get_by_role("button", name="Pause")).to_be_visible()
    alive = """(persisted) => {
        window.dispatchEvent(new PageTransitionEvent('pagehide', {persisted}));
        return window.fastLEDRuntime.isWorkerActive;
    }"""
    assert page.evaluate(alive, True)
    assert not page.evaluate(alive, False)


def _wav() -> bytes:
    samples = b"\x00\x10" * 8000
    fmt = (
        b"WAVEfmt \x10\0\0\0\x01\0\x01\0"
        + (8000).to_bytes(4, "little")
        + (16000).to_bytes(4, "little")
        + b"\x02\0\x10\0data"
        + len(samples).to_bytes(4, "little")
    )
    body = fmt + samples
    return b"RIFF" + len(body).to_bytes(4, "little") + body


@pytest.mark.parametrize("cors", [True, False])
def test_sketch_audio_url_loads_without_a_gesture(
    fresh_page: Page, mock_server_url: str, cors: bool
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)

    def serve_song(route: Route) -> None:
        # Playwright adds CORS headers to fulfilled requests by itself, so model a
        # server without them by failing the CORS-mode request as a browser would.
        if not cors and "origin" in route.request.headers:
            route.abort()
            return
        route.fulfill(body=_wav(), content_type="audio/wav")

    page.route("http://assets.test/song.wav", serve_song)
    body = _mock_wasm_js(True).replace(
        "{ id: 5,",
        "{ id: 9, name: 'Audio', type: 'audio', url: 'http://assets.test/song.wav' }, "
        "{ id: 10, name: 'Second', type: 'audio', url: 'http://assets.test/other.wav' }, { id: 5,",
    )
    page.route(
        "**/fastled.js",
        lambda route: route.fulfill(body=body, content_type="text/javascript"),
    )
    page.goto(f"{mock_server_url}/")
    page.wait_for_function(
        """(cors) => {
        const audio = document.querySelector('audio.audio-player');
        return audio && audio.src.endsWith('/song.wav') && audio.loop &&
            audio.readyState >= 1 && (audio.crossOrigin === 'anonymous') === cors;
    }""",
        arg=cors,
    )
    # Playing or blocked by autoplay policy, the user can control the track.
    control = page.get_by_role("region", name="Audio", exact=True)
    expect(control.get_by_text("song.wav")).to_be_visible()
    # The first track keeps the sketch's single audio stream.
    assert page.locator("audio.audio-player").count() == 1
    # Pausing and resuming must not hide why the sketch hears nothing.
    page.evaluate(
        """async () => {
        const audio = document.querySelector('audio.audio-player');
        audio.pause();
        await audio.play();
    }"""
    )
    expect(control.get_by_text("CORS headers")).to_have_count(0 if cors else 1)


def test_terminal_keyboard_focus_release(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    sent: list[str] = []

    def shell(ws: WebSocketRoute) -> None:
        ws.on_message(lambda message: sent.append(str(message)))

    page.route_web_socket("**/terminal/ws", shell)
    page.goto(f"{mock_server_url}/?terminal=1")
    page.click("#terminal-open")
    expect(page.locator("#terminal-status")).to_contain_text("Connected")
    for key in ("Tab", "Shift+Tab", "Escape"):
        page.keyboard.press(key)
    page.wait_for_timeout(100)
    messages = [as_object(load_json(m)) for m in sent]
    inputs = [get_str(m, "data") for m in messages if m.get("type") == "input"]
    assert inputs == ["\t", "\x1b[Z", "\x1b"]
    page.keyboard.press("Shift+F6")
    expect(page.locator("#terminal-copy")).to_be_focused()
    page.locator("#terminal-close").focus()
    page.keyboard.press("Enter")
    expect(page.locator("#terminal-dialog")).not_to_be_visible()


def test_terminal_sends_the_run_token_of_the_link(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    urls: list[str] = []

    def shell(ws: WebSocketRoute) -> None:
        urls.append(ws.url)
        ws.on_message(lambda _: None)

    page.route_web_socket("**/terminal/ws*", shell)
    connected = page.locator("#terminal-status")

    # A cli without tokens prints a plain link, and the terminal still connects.
    page.goto(f"{mock_server_url}/?terminal=1")
    page.click("#terminal-open")
    expect(connected).to_contain_text("Connected")
    assert "token=" not in urls[-1]

    # The token moves from the address bar to the terminal's connection.
    page.goto("about:blank")
    page.goto(f"{mock_server_url}/?terminal=1#fastled-terminal=run-7&other=1")
    page.click("#terminal-open")
    expect(connected).to_contain_text("Connected")
    assert urls[-1].endswith("/terminal/ws?token=run-7")
    assert page.url.endswith("/?terminal=1#other=1")

    # A reload keeps it.
    page.reload()
    page.click("#terminal-open")
    expect(connected).to_contain_text("Connected")
    assert len(urls) == 3
    assert "token=run-7" in urls[-1]


def test_terminal_reconnects_after_a_reload_without_tab_storage(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _serve_controls(page, mock_server_url)
    urls: list[str] = []

    def shell(ws: WebSocketRoute) -> None:
        urls.append(ws.url)
        ws.on_message(lambda _: None)

    page.route_web_socket("**/terminal/ws*", shell)
    page.add_init_script(
        "Storage.prototype.setItem = () => { throw new Error('blocked'); };"
    )
    page.goto(f"{mock_server_url}/?terminal=1#fastled-terminal=run-7")
    for _ in range(2):
        page.click("#terminal-open")
        expect(page.locator("#terminal-status")).to_contain_text("Connected")
        assert urls[-1].endswith("/terminal/ws?token=run-7")
        # Without storage the token stays in the fragment, and only there.
        assert page.url.endswith("/?terminal=1#fastled-terminal=run-7")
        page.reload()
    assert len(urls) == 2
