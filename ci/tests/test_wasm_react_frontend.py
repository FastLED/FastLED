"""Browser layout and interaction regressions for the React WASM frontend (#5729)."""

import hashlib
import json
import os
import re
import threading
from collections.abc import Callable, Iterator
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from typing import cast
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
NAVIGATION_TIMEOUT_MS = 120_000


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
          if (typeof globalThis.FastLED_onStripAdded === 'function') {{
            globalThis.FastLED_onStripAdded(0, 4);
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
    page.wait_for_selector("#fl-log-dock-list")
    console_text = page.locator("#fl-log-dock-list").inner_text()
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
    # Navigation shares the host with software rendering; 30 s is not always enough.
    browser_page.goto("about:blank", timeout=NAVIGATION_TIMEOUT_MS)
    page = browser.new_page(viewport={"width": 1280, "height": 800})
    page.set_default_navigation_timeout(NAVIGATION_TIMEOUT_MS)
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
    # A bound builtin cannot carry the attribute Playwright sets on handlers.
    page.route("http://assets.test/stalled", lambda route: stalled.append(route))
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
    page.get_by_role("button", name="Play", exact=True).click()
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
    expect(page.locator("#terminal-container")).not_to_be_visible()
    expect(page.locator("#terminal-open")).to_be_focused()


# Records whether the terminal is fitted while a ResizeObserver callback runs.
_RECORD_TERMINAL_FITS = """
    window.__fits = { inObserver: 0, later: 0 };
    let inObserver = false;
    const NativeResizeObserver = window.ResizeObserver;
    window.ResizeObserver = class extends NativeResizeObserver {
      constructor(callback) {
        super((...args) => {
          inObserver = true;
          try {
            callback(...args);
          } finally {
            inObserver = false;
          }
        });
      }
    };
    window.__fastled_create_xterm = () => ({
      terminal: {
        cols: 80, rows: 24, buffer: { active: { length: 0, getLine() {} } },
        open() {}, focus() {}, dispose() {}, write(data, done) { done?.(); },
        onData() {}, onBinary() {}, getSelection: () => '',
      },
      fit: () => { window.__fits[inObserver ? 'inObserver' : 'later'] += 1; },
    });
"""


def test_terminal_fits_after_the_resize_observer_callback(
    fresh_page: Page, mock_server_url: str
) -> None:
    """Fitting inside the callback makes WebKit report a page error (FastLED/cli#307)."""
    page = fresh_page
    page.add_init_script(_RECORD_TERMINAL_FITS)
    _serve_controls(page, mock_server_url)
    page.route_web_socket("**/terminal/ws", lambda ws: None)
    page.goto(f"{mock_server_url}/?terminal=1")
    page.click("#terminal-open")
    expect(page.locator("#terminal-status")).to_contain_text("Connected")
    page.evaluate("() => { window.__fits = { inObserver: 0, later: 0 }; }")
    page.set_viewport_size({"width": 900, "height": 700})
    page.wait_for_function("() => window.__fits.inObserver + window.__fits.later > 0")
    assert page.evaluate("() => window.__fits.inObserver") == 0


# --- #5772: real-time sketch logs, docked below the canvas or overlaid on it ---

LOG_VIEW_KEY = "fastled.logView.v1"
DOCK_BUTTON = "[data-log-mode='dock']"
HUD_BUTTON = "[data-log-mode='hud']"
HUD = ".fl-canvas-frame .fl-log-hud"
DOCK_LOG = "#fl-log-dock-list"

_OVERFLOW_X = "() => document.documentElement.scrollWidth - window.innerWidth"


def _open_sketch(page: Page, url: str) -> None:
    _serve_controls(page, url)
    page.goto(f"{url}/")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(page.locator(OUTPUT)).to_contain_text("FlowRing setup complete")


def _emit(page: Page, kind: str, text: str, count: int = 1) -> None:
    """Deliver worker log messages to the runtime, as the sketch's print() does."""
    page.evaluate(
        """([kind, text, count]) => {
            const worker = window.fastLEDRuntime.worker;
            for (let i = 0; i < count; i++) {
              worker.dispatchEvent(new MessageEvent('message', { data: { type: kind, payload: { text } } }));
            }
        }""",
        [kind, text, count],
    )


def _stored_log_mode(page: Page) -> object:
    mode: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        f"() => JSON.parse(localStorage.getItem('{LOG_VIEW_KEY}') || '{{}}').mode ?? null"
    )
    return mode


def _number(page: Page, script: str) -> float:
    value: object = page.evaluate(script)  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
    assert isinstance(value, (int, float)), f"{script} returned {value!r}"
    return float(value)


def test_log_modes_persist_and_show_live_output(
    fresh_page: Page, mock_server_url: str
) -> None:
    """Hidden, docked and overlay modes survive a reload and render lines as they arrive."""
    page = fresh_page
    _open_sketch(page, mock_server_url)

    # Hidden is the default: a clean canvas, with sketch output still readable.
    expect(page.locator(".fl-drawer")).to_have_count(0)
    expect(page.locator(".fl-log-hud")).to_have_count(0)
    expect(page.locator(OUTPUT)).to_be_hidden()

    # A sketch that logs a warning or an error while hidden says so on the button.
    _emit(page, "stderr", "sensor warning: low voltage")
    _emit(page, "stderr", "sensor fault", 2)
    # The hidden #output keeps one line per occurrence for harnesses that count.
    expect(page.locator(OUTPUT)).to_contain_text("sensor fault\nsensor fault")
    badge = page.locator(f"{DOCK_BUTTON} .fl-log-badge")
    expect(badge).to_have_text("3")
    expect(badge).to_have_attribute("data-level", "error")
    expect(badge).to_have_attribute("aria-label", "2 unread errors, 1 unread warning")

    page.locator(DOCK_BUTTON).click()
    expect(page.locator(".fl-drawer")).to_be_visible()
    expect(page.locator(DOCK_LOG)).to_be_visible()
    expect(page.locator(DOCK_BUTTON)).to_have_attribute("aria-pressed", "true")
    expect(badge).to_have_count(0)
    assert _stored_log_mode(page) == "dock"
    _emit(page, "stdout", "live while docked")
    expect(page.locator(f"{DOCK_LOG} .fl-log-row").last).to_have_text(
        "live while docked"
    )
    expect(page.locator(f"{DOCK_LOG} .fl-log-row[data-level='warn']")).to_have_text(
        "sensor warning: low voltage"
    )

    # Harnesses read #output. Searching the dock narrows what is displayed,
    # never what #output holds: one line per Serial line, in every mode.
    _emit(page, "stdout", "tick", 3)
    page.get_by_label("Search logs").fill("no such line")
    expect(page.locator(f"{DOCK_LOG} .fl-log-row")).to_have_count(0)
    expect(page.locator(OUTPUT)).to_be_hidden()
    expect(page.locator(OUTPUT)).to_contain_text("live while docked\ntick\ntick\ntick")
    page.get_by_label("Search logs").fill("")

    # Scrolling up, even slightly, stops the log following new lines.
    for i in range(60):
        _emit(page, "stdout", f"filler {i}")
    expect(page.locator(f"{DOCK_LOG} .fl-log-row").last).to_have_text("filler 59")
    jump = page.get_by_role("button", name=re.compile("Jump to latest"))
    expect(jump).to_have_count(0)
    page.locator(DOCK_LOG).evaluate("(el) => { el.scrollTop -= 10; }")
    expect(jump).to_be_visible()
    scroll_top: object = page.locator(DOCK_LOG).evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "(el) => el.scrollTop"
    )
    _emit(page, "stdout", "arrived while reading")
    expect(jump).to_have_text("Jump to latest (1 new)")
    assert page.locator(DOCK_LOG).evaluate("(el) => el.scrollTop") == scroll_top
    jump.click()
    expect(jump).to_have_count(0)
    at_end: object = page.locator(DOCK_LOG).evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "(el) => el.scrollHeight - el.scrollTop - el.clientHeight < 2"
    )
    assert at_end is True

    page.reload()
    expect(page.locator(".fl-drawer")).to_be_visible()
    expect(page.locator(OUTPUT)).to_contain_text("FlowRing setup complete")

    # `O` moves the logs onto the canvas; the dock closes.
    page.keyboard.press("o")
    expect(page.locator(HUD)).to_be_visible()
    expect(page.locator(".fl-drawer")).to_have_count(0)
    assert _stored_log_mode(page) == "hud"
    page.reload()
    expect(page.locator(HUD)).to_contain_text("FlowRing setup complete")
    _emit(page, "stdout", "live on the canvas")
    expect(page.locator(f"{HUD} .fl-log-row").last).to_have_text("live on the canvas")

    # ` toggles the dock, and typing in a text field is never a shortcut.
    page.keyboard.press("`")
    expect(page.locator(".fl-drawer")).to_be_visible()
    expect(page.locator(".fl-log-hud")).to_have_count(0)
    search = page.get_by_label("Search logs")
    search.click()
    page.keyboard.type("o`")
    expect(search).to_have_value("o`")
    expect(page.locator(".fl-drawer")).to_be_visible()
    search.fill("")
    page.locator("#myCanvas").click()
    expect(page.locator(".fl-drawer")).to_be_visible()  # no canvas-click hijack
    page.keyboard.press("`")
    expect(page.locator(".fl-drawer")).to_have_count(0)
    assert _stored_log_mode(page) == "hidden"


def test_regex_log_search_cannot_freeze_the_page(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    page.locator(DOCK_BUTTON).click()
    rows = page.locator(f"{DOCK_LOG} .fl-log-row")
    search = page.get_by_label("Search logs")
    _emit(page, "stdout", "alpha 12")
    _emit(page, "stdout", "beta x")
    _emit(page, "stdout", "literal (a|a)*$ text")
    _emit(page, "stdout", "a" * 40 + "!")

    # An ordinary pattern filters as a regular expression.
    page.get_by_role("button", name="Regular expression search").click()
    search.fill("^alpha \\d+$")
    expect(rows).to_have_count(1)
    expect(rows).to_contain_text("alpha 12")
    expect(search).to_have_attribute("aria-invalid", "false")
    # Lines that arrive later get a verdict too.
    _emit(page, "stdout", "alpha 13")
    expect(rows).to_have_count(2)

    # This one would run for minutes on the forty a's. It is given up on,
    # the page keeps working meanwhile, and the search goes on as plain text.
    search.fill("(a|a)*$")
    page.get_by_role("button", name="Pause").click()
    expect(page.get_by_role("button", name="Play", exact=True)).to_be_visible()
    expect(search).to_have_attribute("aria-invalid", "true", timeout=20_000)
    expect(search).to_have_attribute("title", re.compile("took too long"))
    expect(rows).to_have_count(1)
    expect(rows).to_contain_text("literal (a|a)*$ text")

    # A new pattern gets a new start.
    search.fill("^beta")
    expect(search).to_have_attribute("aria-invalid", "false")
    expect(rows).to_have_count(1)
    expect(rows).to_contain_text("beta x")


def test_regex_log_search_without_a_worker_matches_plain_text(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    # The page's policy forbids workers made from a blob, as the search's is.
    page.add_init_script(
        """
        const RealWorker = window.Worker;
        window.Worker = function (url, options) {
          if (String(url).startsWith('blob:')) throw new Error('blocked');
          return new RealWorker(url, options);
        };
        """
    )
    _open_sketch(page, mock_server_url)
    page.locator(DOCK_BUTTON).click()
    rows = page.locator(f"{DOCK_LOG} .fl-log-row")
    search = page.get_by_label("Search logs")
    _emit(page, "stdout", "alpha 12")
    _emit(page, "stdout", "literal (a|a)*$ text")
    _emit(page, "stdout", "a" * 40 + "!")

    page.get_by_role("button", name="Regular expression search").click()
    search.fill("(a|a)*$")
    # Not run on the UI thread either: the page answers at once.
    page.get_by_role("button", name="Pause").click()
    expect(page.get_by_role("button", name="Play", exact=True)).to_be_visible(
        timeout=5_000
    )
    expect(search).to_have_attribute("aria-invalid", "true")
    expect(search).to_have_attribute("title", re.compile("need a web worker"))
    expect(rows).to_have_count(1)
    expect(rows).to_contain_text("literal (a|a)*$ text")
    # An invalid pattern still says what is wrong with it.
    search.fill("[x")
    expect(search).to_have_attribute(
        "title", re.compile("unterminated|invalid", re.IGNORECASE)
    )
    # Plain search is unaffected.
    page.get_by_role("button", name="Regular expression search").click()
    search.fill("ALPHA")
    expect(search).to_have_attribute("aria-invalid", "false")
    expect(rows).to_have_count(1)


def test_followed_log_stays_at_its_end_when_narrowed(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.set_viewport_size({"width": 1280, "height": 800})
    _open_sketch(page, mock_server_url)
    page.locator(DOCK_BUTTON).click()
    for i in range(60):
        _emit(page, "stdout", f"line {i} " + "wrapping words " * 12)
    expect(page.locator(DOCK_LOG)).to_contain_text("line 59")
    from_end = (
        "() => { const el = document.querySelector('#fl-log-dock-list');"
        " return el.scrollHeight - el.scrollTop - el.clientHeight; }"
    )
    height = "() => document.querySelector('#fl-log-dock-list').scrollHeight"
    page.wait_for_function(f"() => ({from_end})() <= 1")
    before = _number(page, height)

    # Narrower, the lines wrap onto more rows; nothing new is printed.
    page.set_viewport_size({"width": 700, "height": 800})
    page.wait_for_function(f"(h) => ({height})() > h", arg=before)
    page.wait_for_function(f"() => ({from_end})() <= 1")
    expect(page.get_by_role("button", name="Jump to latest")).to_have_count(0)


@pytest.mark.parametrize(
    ("width", "height"),
    [(1440, 900), (1024, 768), (800, 600), (390, 844)],
)
def test_log_dock_resizes_within_bounds(
    fresh_page: Page, mock_server_url: str, width: int, height: int
) -> None:
    page = fresh_page
    page.set_viewport_size({"width": width, "height": height})
    _open_sketch(page, mock_server_url)
    page.locator(DOCK_BUTTON).click()
    drawer = page.locator(".fl-drawer")
    handle = page.locator(".fl-drawer-resizer")
    expect(drawer).to_be_visible()

    def dock_height() -> float:
        return _number(
            page,
            "() => document.querySelector('.fl-drawer').getBoundingClientRect().height",
        )

    def drag(dy: int) -> None:
        handle.scroll_into_view_if_needed()
        box = handle.bounding_box()
        assert box is not None
        x = box["x"] + box["width"] / 2
        y = box["y"] + box["height"] / 2
        page.mouse.move(x, y)
        page.mouse.down()
        page.mouse.move(x, y + dy / 2, steps=4)
        page.mouse.move(x, y + dy, steps=4)
        page.mouse.up()

    max_height = int(height * 0.55)
    assert dock_height() == 230
    drag(-60)
    assert dock_height() == 290
    assert _number(page, _OVERFLOW_X) <= 0
    drag(-3000)
    assert dock_height() == max_height
    assert _number(page, _OVERFLOW_X) <= 0
    drag(3000)
    assert dock_height() == 120
    assert _number(page, _OVERFLOW_X) <= 0

    # Resizing is not scrolling: a log that was following still shows its last line.
    for i in range(60):
        _emit(page, "stdout", f"filler {i}")
    expect(page.locator(f"{DOCK_LOG} .fl-log-row").last).to_have_text("filler 59")
    for dy in (-90, 60):
        drag(dy)
        page.wait_for_timeout(200)
        expect(
            page.get_by_role("button", name=re.compile("Jump to latest"))
        ).to_have_count(0)
        pinned: object = page.locator(DOCK_LOG).evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
            "(el) => el.scrollHeight - el.scrollTop - el.clientHeight < 2"
        )
        assert pinned is True, f"log left the last line after a {dy}px resize"
    # A small scroll up in the same moment as a resize is still the reader's.
    grow = """([sel, dy]) => {
        const list = document.querySelector(sel);
        const drawer = document.querySelector('.fl-drawer');
        list.scrollTop -= dy;
        drawer.style.height = `${drawer.getBoundingClientRect().height + 30}px`;
    }"""
    jump_now = page.get_by_role("button", name=re.compile("Jump to latest"))
    page.evaluate(grow, [DOCK_LOG, 0])
    page.wait_for_timeout(300)
    expect(jump_now).to_have_count(0)
    # 45px up while the pane grows 30px leaves the list 15px short of its end:
    # inside the at-end slack, and still a scroll the reader made.
    page.evaluate(grow, [DOCK_LOG, 45])
    expect(jump_now).to_be_visible()
    page.evaluate("() => { document.querySelector('.fl-drawer').style.height = ''; }")
    jump_now.click()
    expect(jump_now).to_have_count(0)

    # Paused, a resize does not stop the reader getting back to the end.
    page.locator(DOCK_LOG).evaluate("(el) => { el.scrollTop -= 200; }")
    jump = page.get_by_role("button", name=re.compile("Jump to latest"))
    expect(jump).to_be_visible()
    drag(-40)
    page.wait_for_timeout(200)
    expect(jump).to_be_visible()
    page.locator(DOCK_LOG).evaluate("(el) => { el.scrollTop = el.scrollHeight; }")
    expect(jump).to_have_count(0)
    # A pane that grows until the reader is at the end follows again.
    page.locator(DOCK_LOG).evaluate("(el) => { el.scrollTop -= 30; }")
    expect(jump).to_be_visible()
    drag(-60)
    expect(jump).to_have_count(0)
    drag(3000)
    assert dock_height() == 120

    # The log stays inside the dock, and the dock stays clear of the canvas.
    overlaps: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """() => {
            const rect = (sel) => document.querySelector(sel).getBoundingClientRect();
            const dock = rect('.fl-drawer'), canvas = rect('#myCanvas'), log = rect('#fl-log-dock-list');
            return [canvas.bottom > dock.top + 1 && canvas.top < dock.bottom - 1,
                    log.top < dock.top - 1 || log.bottom > dock.bottom + 1];
        }"""
    )
    assert overlaps == [False, False]

    page.reload()
    expect(drawer).to_be_visible()
    assert dock_height() == 120
    handle.scroll_into_view_if_needed()
    handle.dblclick()
    assert dock_height() == 230


def test_log_hud_overlay_is_click_through_and_filters(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    page.locator(HUD_BUTTON).click()
    hud = page.locator(HUD)
    expect(hud).to_be_visible()
    expect(hud).to_have_attribute("data-interactive", "false")

    # Consecutive duplicates collapse into one counted row; ANSI colour is rendered, not printed.
    _emit(page, "stdout", "tick", 42)
    _emit(page, "stdout", "\u001b[32mgreen ok\u001b[0m")
    _emit(page, "stderr", "boom error")
    tick_row = page.locator(f"{HUD} .fl-log-row", has_text="tick")
    expect(tick_row.locator(".fl-log-count")).to_have_text("×42")
    green = page.locator(f"{HUD} .fl-log-text span", has_text="green ok")
    expect(green).to_have_css("color", "rgb(74, 222, 128)")
    expect(hud).not_to_contain_text("[32m")

    # Unpinned, the log passes pointer input to the canvas beneath it.
    under_log = """() => {
        const r = document.querySelector('.fl-log-hud .fl-log-list').getBoundingClientRect();
        const el = document.elementFromPoint(r.left + r.width / 2, r.top + r.height / 2);
        return el ? el.id || el.className : null;
    }"""
    assert page.evaluate(under_log) == "myCanvas"

    # It is composited inside the element that goes fullscreen.
    page.get_by_role("button", name="Toggle fullscreen").click()
    page.wait_for_function("() => document.fullscreenElement !== null")
    in_fullscreen: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """() => {
            const hud = document.querySelector('.fl-log-hud');
            const r = hud.getBoundingClientRect();
            return document.fullscreenElement.contains(hud) && r.width > 0 && r.height > 0;
        }"""
    )
    assert in_fullscreen is True
    assert page.evaluate(under_log) == "myCanvas"
    page.evaluate("() => document.exitFullscreen()")
    page.wait_for_function("() => document.fullscreenElement === null")

    # Hovering the handle makes it interactive: search, level filter, export.
    pin = page.get_by_role("button", name="Pin log overlay")
    pin.hover()
    expect(hud).to_have_attribute("data-interactive", "true")
    rows = page.locator(f"{HUD} .fl-log-row")
    page.get_by_label("Search logs").fill("tick")
    expect(rows).to_have_text(["tick×42"])
    page.get_by_label("Search logs").fill("")
    page.locator(f"{HUD} [data-filter='error']").click()
    expect(rows).to_have_text(["boom error"])
    page.locator(f"{HUD} [data-filter='serial']").click()
    with page.expect_download() as download_info:
        page.get_by_role("button", name="Download .log").click()
    download = download_info.value
    assert re.fullmatch(r"[\w.-]+-\d{8}-\d{6}\.log", download.suggested_filename)
    exported = Path(download.path()).read_text(encoding="utf-8")
    assert "tick (x42)\ngreen ok\n[error] boom error\n" in exported
    assert "\u001b" not in exported

    # Opacity is adjustable from 25% to 95%.
    page.get_by_label("Log overlay opacity").fill("25")
    expect(hud).to_have_css("background-color", "rgba(10, 14, 22, 0.25)")

    # Pinned, it keeps taking input after the pointer leaves.
    pin.click()
    page.mouse.move(2, 2)
    expect(hud).to_have_attribute("data-pinned", "true")
    expect(hud).to_have_attribute("data-interactive", "true")
    assert page.evaluate(under_log) != "myCanvas"
    pin.click()
    page.mouse.move(2, 2)
    expect(hud).to_have_attribute("data-interactive", "false")

    # One click moves the logs to the dock.
    pin.hover()
    page.locator(f"{HUD} button", has_text="Dock").click()
    expect(page.locator(".fl-log-hud")).to_have_count(0)
    expect(page.locator(".fl-drawer")).to_be_visible()

    # On a phone the overlay stays inside the canvas frame with no sideways scroll.
    page.locator(HUD_BUTTON).click()
    page.set_viewport_size({"width": 390, "height": 844})
    expect(hud).to_be_visible()
    inside: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """() => {
            const hud = document.querySelector('.fl-log-hud').getBoundingClientRect();
            const frame = document.querySelector('.fl-canvas-frame').getBoundingClientRect();
            const controls = document.querySelector('#ui-controls').getBoundingClientRect();
            return hud.left >= frame.left && hud.right <= frame.right &&
                   hud.top >= frame.top && hud.bottom <= frame.bottom &&
                   (hud.bottom <= controls.top || hud.top >= controls.bottom);
        }"""
    )
    assert inside is True
    assert _number(page, _OVERFLOW_X) <= 0


@pytest.mark.parametrize("mode_button", [DOCK_BUTTON, HUD_BUTTON])
def test_log_stream_does_not_rerender_controls(
    fresh_page: Page, mock_server_url: str, mode_button: str
) -> None:
    """100 lines of Serial output re-render the log view and nothing else."""
    page = fresh_page
    page.add_init_script("window.__fastledRenderCounts = {};")
    _open_sketch(page, mock_server_url)
    page.locator(mode_button).click()
    # Let startup settle, so every render counted below belongs to the stream.
    page.wait_for_timeout(1000)

    raw: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
            const counts = window.__fastledRenderCounts;
            const frame = () => new Promise((resolve) => requestAnimationFrame(resolve));
            const worker = window.fastLEDRuntime.worker;
            const before = { ...counts };
            const framesBefore = globalThis.fastLEDFrameCount;
            for (let i = 0; i < 100; i++) {
              worker.dispatchEvent(new MessageEvent('message', {
                data: { type: 'stdout', payload: { text: `stream ${i}` } },
              }));
              if (i % 4 === 3) await frame();
            }
            await frame();
            await frame();
            return JSON.stringify({ before, after: { ...counts }, frames: globalThis.fastLEDFrameCount - framesBefore });
        }"""
    )
    assert isinstance(raw, str)
    result = as_object(load_json(raw))
    before = as_object(result["before"])
    after = as_object(result["after"])
    for component in (
        "App",
        "Toolbar",
        "LogModeButtons",
        "CanvasViewport",
        "SketchControls",
        "SliderControl",
    ):
        assert before.get(component), f"{component} was never counted: {before}"
        assert after.get(component) == before.get(component), (
            f"{component} re-rendered during the log stream: {before} -> {after}"
        )
    log_view = "LogDockPanel" if mode_button == DOCK_BUTTON else "LogHud"
    renders_before = before.get(log_view)
    renders_after = after.get(log_view)
    assert isinstance(renders_before, int) and isinstance(renders_after, int)
    # Lines are batched per animation frame: 100 lines arrived over 25 frames.
    assert 1 <= renders_after - renders_before <= 40, result
    frames = result["frames"]
    assert isinstance(frames, int) and frames > 0, (
        "the sketch stopped delivering frames"
    )
    scope = DOCK_LOG if mode_button == DOCK_BUTTON else HUD
    expect(page.locator(f"{scope} .fl-log-row").last).to_have_text("stream 99")


# --- #5773: playback transport, single-frame stepping, frame rate, reset, shortcuts ---

_FRAMES = "() => globalThis.fastLEDFrameCount ?? 0"
_WORKER_STATS = """async () => JSON.stringify(
    await window.fastLEDRuntime.sendMessageWithResponse({ type: 'get_performance_stats', payload: {} })
)"""


def _frames(page: Page) -> int:
    return int(_number(page, _FRAMES))


def _worker_frame_rate(page: Page) -> object:
    raw: object = page.evaluate(_WORKER_STATS)  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
    assert isinstance(raw, str)
    return as_object(load_json(raw)).get("frameRate")


def _focus_page(page: Page) -> None:
    """Move keyboard focus off any control, as clicking the canvas does."""
    page.locator("#myCanvas").click()


def test_paused_sketch_steps_exactly_one_frame(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    step = page.get_by_role("button", name="Step one frame")
    expect(step).to_be_disabled()  # stepping is for a paused sketch

    page.get_by_role("button", name="Pause").click()
    expect(page.get_by_role("button", name="Play", exact=True)).to_be_visible()
    expect(step).to_be_enabled()
    paused_at = _frames(page)
    page.wait_for_timeout(400)
    assert _frames(page) == paused_at, "a paused sketch kept running"

    def expect_frames(expected: int) -> None:
        page.wait_for_function(f"() => globalThis.fastLEDFrameCount === {expected}")
        page.wait_for_timeout(250)
        assert _frames(page) == expected, "a step ran more than one frame"

    # The counter shows the frame the sketch stopped on, not stale telemetry.
    counter = page.get_by_label("Current frame")
    shown = counter.inner_text()
    assert re.fullmatch(r"#\d+", shown)
    step.click()
    expect_frames(paused_at + 1)
    expect(counter).to_have_text(f"#{int(shown[1:]) + 1}")

    _focus_page(page)
    page.keyboard.press(".")
    expect_frames(paused_at + 2)
    expect(counter).to_have_text(f"#{int(shown[1:]) + 2}")
    page.keyboard.press("ArrowRight")
    expect_frames(paused_at + 3)

    # Space resumes; stepping is off again while the sketch runs.
    page.keyboard.press("Space")
    expect(page.get_by_role("button", name="Pause")).to_be_visible()
    expect(step).to_be_disabled()
    page.wait_for_function(f"() => globalThis.fastLEDFrameCount > {paused_at + 3}")


def test_frame_rate_paces_the_loop_and_lasts_the_session(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    rate = page.get_by_label("Playback speed")
    expect(rate).to_have_value("60")
    assert _worker_frame_rate(page) == 60

    rate.select_option("15")
    page.wait_for_function(
        "async () => (await window.fastLEDRuntime.sendMessageWithResponse("
        "{ type: 'get_performance_stats', payload: {} })).frameRate === 15"
    )
    page.wait_for_timeout(300)  # let frames paced at the old rate drain
    ran: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
            const before = globalThis.fastLEDFrameCount;
            await new Promise((resolve) => setTimeout(resolve, 2000));
            return globalThis.fastLEDFrameCount - before;
        }"""
    )
    # Only the cap is timed; a loaded host may run far fewer frames than 30.
    assert isinstance(ran, int) and ran <= 36, f"{ran} frames in 2 s at 15 fps"
    capped = _frames(page)
    page.wait_for_function(f"() => globalThis.fastLEDFrameCount > {capped}")

    # The choice survives a reload in the same tab, and reaches the new worker.
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(rate).to_have_value("15")
    assert _worker_frame_rate(page) == 15

    # 2x runs two loop() ticks for each frame a 60 Hz display can show.
    rate.select_option("120")
    page.wait_for_function(
        "async () => (await window.fastLEDRuntime.sendMessageWithResponse("
        "{ type: 'get_performance_stats', payload: {} })).frameRate === 120"
    )
    ratio: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
            const loops = async () => (await window.fastLEDRuntime.sendMessageWithResponse(
              { type: 'get_performance_stats', payload: {} })).frameCount;
            const loopsBefore = await loops();
            const drawnBefore = globalThis.fastLEDFrameCount;
            while (globalThis.fastLEDFrameCount - drawnBefore < 10) {
              await new Promise((resolve) => setTimeout(resolve, 50));
            }
            const drawn = globalThis.fastLEDFrameCount - drawnBefore;
            return ((await loops()) - loopsBefore) / drawn;
        }"""
    )
    assert isinstance(ratio, (int, float)) and 1.5 <= ratio <= 2.5, ratio

    rate.select_option("0")
    page.wait_for_function(
        "async () => (await window.fastLEDRuntime.sendMessageWithResponse("
        "{ type: 'get_performance_stats', payload: {} })).frameRate === 0"
    )
    uncapped = _frames(page)
    page.wait_for_function(f"() => globalThis.fastLEDFrameCount > {uncapped + 5}")


def test_reset_restarts_the_sketch_without_reloading_the_page(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    page.evaluate("() => { window.__stayAlive = true; }")
    page.get_by_label("Playback speed").select_option("15")
    slider = page.get_by_role("slider", name="Brightness")
    slider.fill("200")
    expect(page.locator(OUTPUT)).to_contain_text('ui {"1":200}')
    page.wait_for_function("() => globalThis.fastLEDFrameCount >= 3")

    # The click itself restarts the frame counter, before any new frame can arrive.
    count_after_click: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """() => {
            const reset = [...document.querySelectorAll('.fl-transport button')]
              .find((button) => button.textContent.trim() === 'Reset');
            reset.click();
            return globalThis.fastLEDFrameCount;
        }"""
    )
    assert count_after_click == 0
    # setup() runs a second time, in a new WASM instance, on a new canvas.
    page.wait_for_function(
        "() => (document.querySelector('#output').textContent.match(/FlowRing setup complete/g) || []).length === 2"
    )
    expect(slider).to_have_value("128")
    page.wait_for_function("() => globalThis.fastLEDFrameCount >= 2")
    expect(page.get_by_role("button", name="Pause")).to_be_visible()
    expect(page.get_by_role("alert")).to_have_count(0)
    assert page.evaluate("() => window.__stayAlive === true"), "the page reloaded"
    assert _worker_frame_rate(page) == 15

    # The restarted sketch takes input like the first one did.
    slider.fill("77")
    expect(page.locator(OUTPUT)).to_contain_text('ui {"1":77}')


def test_keyboard_shortcuts_and_cheat_sheet(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    _focus_page(page)
    pause = page.get_by_role("button", name="Pause")
    play = page.get_by_role("button", name="Play", exact=True)
    dialog = page.locator("#shortcuts-dialog")
    record = page.locator("#record-btn")

    page.keyboard.press("Space")
    expect(play).to_be_visible()
    page.keyboard.press("Space")
    expect(pause).to_be_visible()

    # ? opens the cheat sheet, which lists every binding and owns the keyboard while open.
    page.keyboard.press("?")
    expect(dialog).to_be_visible()
    for action in (
        "Play or pause the sketch",
        "Step one frame while paused",
        "Start or stop recording",
        "Save the current frame as PNG",
        "Toggle fullscreen",
        "Toggle the docked log console",
        "Toggle the log overlay on the canvas",
    ):
        expect(dialog).to_contain_text(action)
    page.keyboard.press("o")
    expect(page.locator(".fl-log-hud")).to_have_count(0)
    page.keyboard.press("Escape")
    expect(dialog).to_be_hidden()
    page.get_by_role("button", name="Keyboard shortcuts").click()
    expect(dialog).to_be_visible()
    page.get_by_role("button", name="Close shortcuts").click()
    expect(dialog).to_be_hidden()

    _focus_page(page)
    page.keyboard.press("f")
    page.wait_for_function("() => document.fullscreenElement !== null")
    page.keyboard.press("f")
    page.wait_for_function("() => document.fullscreenElement === null")

    # S asks the runtime for a PNG of the frame. The capture itself is covered
    # by the worker tests and is slow on a loaded host, so only the binding is checked.
    page.evaluate(
        """() => {
            window.__pngRequests = 0;
            window.fastLEDRuntime.exportSnapshot = async () => { window.__pngRequests += 1; };
        }"""
    )
    page.keyboard.press("s")
    page.wait_for_function("() => window.__pngRequests === 1")

    page.keyboard.press("r")
    expect(record).to_have_attribute("aria-pressed", "true")
    page.keyboard.press("r")
    expect(record).to_have_attribute("aria-pressed", "false")

    # Typing in a text or number field never triggers a shortcut.
    page.keyboard.press("`")
    search = page.get_by_label("Search logs")
    search.click()
    page.keyboard.type("o rsf.?")
    expect(search).to_have_value("o rsf.?")
    number = page.get_by_label("LED Count")
    number.click()
    page.keyboard.press("r")
    page.keyboard.press("?")
    page.wait_for_timeout(300)
    expect(pause).to_be_visible()
    expect(dialog).to_be_hidden()
    expect(record).to_have_attribute("aria-pressed", "false")
    expect(page.locator(".fl-log-hud")).to_have_count(0)
    expect(page.locator(".fl-drawer")).to_be_visible()
    assert page.evaluate("() => document.fullscreenElement === null")

    # Space on a focused button presses that button once, not the shortcut too.
    pause.focus()
    page.keyboard.press("Space")
    expect(play).to_be_visible()
    page.wait_for_timeout(300)
    expect(play).to_be_visible()


VIEWPORT_KEY = "fastled.viewport.v1"
STAGE = ".fl-canvas-stage"
ZOOM_READOUT = ".fl-zoom-readout"

_BOX = """(sel) => {
    const r = document.querySelector(sel).getBoundingClientRect();
    return [r.left, r.top, r.width, r.height];
}"""


def _as_float(value: object) -> float:
    assert isinstance(value, (int, float)), value
    return float(value)


def _box(page: Page, selector: str) -> list[float]:
    raw: object = page.evaluate(_BOX, selector)  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
    assert isinstance(raw, list)
    return [_as_float(v) for v in cast(list[object], raw)]


def _zoom(page: Page) -> float:
    """The scale the stage is drawn at, from its transform matrix."""
    raw: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """(sel) => {
            const t = getComputedStyle(document.querySelector(sel)).transform;
            return t === 'none' ? 1 : new DOMMatrixReadOnly(t).a;
        }""",
        STAGE,
    )
    return _as_float(raw)


def _led_position(page: Page, led: int) -> tuple[float, float]:
    """Where an LED is on the page, from the renderer's layout and the canvas box."""
    raw: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async (led) => {
            let layout = null;
            for (let i = 0; i < 100 && !layout; i++) {
              layout = await window.fastLEDRuntime.getLedLayout();
              if (!layout) await new Promise((resolve) => setTimeout(resolve, 100));
            }
            if (!layout) return null;
            const r = document.querySelector('#myCanvas').getBoundingClientRect();
            const boxAspect = r.width / r.height;
            const w = boxAspect > layout.aspect ? r.height * layout.aspect : r.width;
            const h = boxAspect > layout.aspect ? r.height : r.width / layout.aspect;
            const left = r.left + (r.width - w) / 2, top = r.top + (r.height - h) / 2;
            return [left + layout.u[led] * w, top + layout.v[led] * h];
        }""",
        led,
    )
    assert isinstance(raw, list), "the renderer reported no LED layout"
    x, y = cast(list[object], raw)
    return _as_float(x), _as_float(y)


def test_viewport_buttons_fit_a_phone_frame_while_recording(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.set_viewport_size({"width": 390, "height": 844})
    _open_sketch(page, mock_server_url)
    page.locator("#record-btn").click()
    expect(page.locator(".fl-rec-timer")).to_be_visible()
    # The timer makes the row wider than the frame; it wraps instead of
    # pushing the zoom readout and the inspector out of reach.
    left, _, width, _ = _box(page, ".fl-canvas-frame")
    children = page.locator(".fl-canvas-hud > *").all()
    assert len(children) >= 3
    for child in children:
        box = child.bounding_box()
        assert box is not None
        assert box["x"] >= left and box["x"] + box["width"] <= left + width, box
    page.locator("#record-btn").click()
    expect(page.locator(".fl-rec-timer")).to_have_count(0)


@pytest.mark.parametrize(("width", "height"), [(1280, 800), (390, 844)])
def test_wheel_zoom_pans_and_resets_inside_the_frame(
    fresh_page: Page, mock_server_url: str, width: int, height: int
) -> None:
    page = fresh_page
    page.set_viewport_size({"width": width, "height": height})
    page.add_init_script("window.__fastledRenderCounts = {};")
    _open_sketch(page, mock_server_url)
    outer = _box(page, ".fl-canvas-frame")
    # The picture fills the frame inside its 1px border.
    frame = [outer[0] + 1, outer[1] + 1, outer[2] - 2, outer[3] - 2]
    controls = _box(page, "#ui-controls")
    expect(page.locator(ZOOM_READOUT)).to_have_text("100%")
    # The viewport buttons fit inside the frame, on a phone too.
    hud = _box(page, ".fl-canvas-hud")
    assert hud[0] >= outer[0] and hud[0] + hud[2] <= outer[0] + outer[2], (hud, outer)
    assert (
        page.evaluate(
            "(sel) => getComputedStyle(document.querySelector(sel)).transform", STAGE
        )
        == "none"
    ), "the default view sets no transform"

    counts_before: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "() => ({ ...window.__fastledRenderCounts })"
    )

    # Zoom in about a point off-centre: that point of the picture stays put.
    px, py = frame[0] + frame[2] * 0.7, frame[1] + frame[3] * 0.3
    page.mouse.move(px, py)
    page.mouse.wheel(0, -400)
    page.wait_for_function(
        "(sel) => getComputedStyle(document.querySelector(sel)).transform !== 'none'",
        arg=STAGE,
    )
    zoom = _zoom(page)
    assert 1.5 < zoom < 2.2, zoom
    expect(page.locator(ZOOM_READOUT)).to_have_text(f"{round(zoom * 100)}%")
    canvas = _box(page, "#myCanvas")
    assert canvas[2] == pytest.approx(frame[2] * zoom, abs=2)
    assert (px - canvas[0]) / canvas[2] == pytest.approx(0.7, abs=0.01)
    assert (py - canvas[1]) / canvas[3] == pytest.approx(0.3, abs=0.01)

    # The zoomed picture is clipped to the frame: nothing moves or overflows.
    assert _box(page, ".fl-canvas-frame") == outer
    assert _box(page, "#ui-controls") == controls
    assert _number(page, _OVERFLOW_X) <= 0
    sized: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "() => { const c = document.querySelector('#myCanvas'); return c.style.width + c.style.height; }"
    )
    assert sized == "", "zoom must not set the canvas's own size"

    # Zooming re-renders the viewport only.
    counts_after: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "() => ({ ...window.__fastledRenderCounts })"
    )
    before = cast(dict[str, int], counts_before)
    after = cast(dict[str, int], counts_after)
    for name in ("App", "Toolbar", "SketchControls", "SliderControl"):
        assert after.get(name, 0) == before.get(name, 0), f"{name} re-rendered on zoom"

    # Dragging pans, and stops at the picture's edge.
    page.mouse.move(frame[0] + frame[2] / 2, frame[1] + frame[3] / 2)
    page.mouse.down()
    page.mouse.move(frame[0] + frame[2] / 2 + 40, frame[1] + frame[3] / 2 + 25, steps=4)
    page.mouse.up()
    panned = _box(page, "#myCanvas")
    assert panned[0] == pytest.approx(canvas[0] + 40, abs=1.5)
    assert panned[1] == pytest.approx(min(frame[1], canvas[1] + 25), abs=1.5)
    page.mouse.down()
    page.mouse.move(
        frame[0] + frame[2] / 2 + 4000, frame[1] + frame[3] / 2 + 4000, steps=4
    )
    page.mouse.up()
    edge = _box(page, "#myCanvas")
    assert edge[0] == pytest.approx(frame[0], abs=1.5)
    assert edge[1] == pytest.approx(frame[1], abs=1.5)

    # The range is 50% to 800%; zoomed out, the picture is centred.
    page.mouse.move(px, py)
    for _ in range(12):
        page.mouse.wheel(0, -600)
    expect(page.locator(ZOOM_READOUT)).to_have_text("800%")
    # At a limit the wheel is left alone, so it can scroll the page.
    wheel = """(dy) => !document.querySelector('#myCanvas').dispatchEvent(
        new WheelEvent('wheel', { deltaY: dy, bubbles: true, cancelable: true, clientX: %f, clientY: %f }))""" % (
        px,
        py,
    )
    assert page.evaluate(wheel, -100) is False, "zoom-in at 800% took the wheel"
    assert page.evaluate(wheel, 100) is True, (
        "zoom-out from 800% did not take the wheel"
    )
    for _ in range(20):
        page.mouse.wheel(0, 600)
    expect(page.locator(ZOOM_READOUT)).to_have_text("50%")
    # Past the limit the wheel scrolled the page on a phone; measure from where the frame is now.
    now = _box(page, ".fl-canvas-frame")
    small = _box(page, "#myCanvas")
    assert small[2] == pytest.approx(frame[2] / 2, abs=2)
    assert small[0] - (now[0] + 1) == pytest.approx(frame[2] / 4, abs=2)
    assert small[1] - (now[1] + 1) == pytest.approx(frame[3] / 4, abs=2)
    page.evaluate("() => window.scrollTo(0, 0)")

    # Three ways back to 100%: the 0 key, a double-click, and the readout.
    _focus_page(page)
    page.keyboard.press("0")
    expect(page.locator(ZOOM_READOUT)).to_have_text("100%")
    page.mouse.move(px, py)
    page.mouse.wheel(0, -400)
    expect(page.locator(ZOOM_READOUT)).not_to_have_text("100%")
    page.mouse.dblclick(px, py)
    expect(page.locator(ZOOM_READOUT)).to_have_text("100%")
    page.mouse.wheel(0, -400)
    expect(page.locator(ZOOM_READOUT)).not_to_have_text("100%")
    page.locator(ZOOM_READOUT).click()
    expect(page.locator(ZOOM_READOUT)).to_have_text("100%")
    now = _box(page, ".fl-canvas-frame")
    assert _box(page, "#myCanvas") == pytest.approx(
        [now[0] + 1, now[1] + 1, frame[2], frame[3]], abs=1.5
    )


@pytest.mark.parametrize("query", ["", "?gfx=0"], ids=["bloom", "tile"])
def test_pixel_inspector_reads_the_led_under_the_pointer(
    fresh_page: Page, mock_server_url: str, query: str
) -> None:
    page = fresh_page
    page.context.grant_permissions(["clipboard-read", "clipboard-write"])
    _serve_controls(page, mock_server_url)
    page.goto(f"{mock_server_url}/{query}")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    page.wait_for_function("() => globalThis.fastLEDFrameCount >= 2")
    chip = page.locator(".fl-pixel-chip")
    toggle = page.get_by_role("button", name="Pixel inspector")

    # Off by default: hovering the canvas shows nothing.
    x2, y2 = _led_position(page, 2)
    page.mouse.move(x2, y2)
    expect(toggle).to_have_attribute("aria-pressed", "false")
    expect(chip).to_have_count(0)

    # The mock sketch has four LEDs at (0,0) (1,0) (2,1) (3,1), all rgb(255, 80, 30).
    toggle.click()
    expect(toggle).to_have_attribute("aria-pressed", "true")
    page.mouse.move(x2 + 3, y2 - 2)
    expect(chip).to_have_attribute("data-led", "2")
    expect(chip).to_have_attribute("data-strip", "0")
    expect(chip).to_have_attribute("data-hex", "#FF501E")
    expect(chip).to_have_text("Strip #0 · LED 2 · (2, 1) · rgb(255, 80, 30) #FF501E")
    swatch: object = page.locator(".fl-pixel-swatch").evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "(el) => getComputedStyle(el).backgroundColor"
    )
    assert swatch == "rgb(255, 80, 30)"

    x0, y0 = _led_position(page, 0)
    assert x0 < x2, "LED 0 is drawn left of LED 2"
    page.mouse.move(x0, y0)
    expect(chip).to_contain_text("Strip #0 · LED 0 · (0, 0)")

    # Zoomed about LED 3, the pointer still maps back to the right LEDs.
    x3, y3 = _led_position(page, 3)
    spread = x3 - x2
    page.mouse.move(x3, y3)
    page.mouse.wheel(0, -500)
    expect(page.locator(ZOOM_READOUT)).not_to_have_text("100%")
    expect(chip).to_contain_text("Strip #0 · LED 3 · (3, 1)")
    expect(chip).to_have_attribute("data-hex", "#FF501E")
    x2, y2 = _led_position(page, 2)
    assert _led_position(page, 3) == pytest.approx((x3, y3), abs=2)
    assert x3 - x2 > spread * 1.8, "zoom spread the LEDs apart"
    page.mouse.move(x2, y2)
    expect(chip).to_contain_text("Strip #0 · LED 2 · (2, 1)")

    # With the pointer still, undoing the zoom moves LED 2 out from under it.
    page.keyboard.press("0")
    expect(page.locator(ZOOM_READOUT)).to_have_text("100%")
    page.wait_for_function(
        "() => document.querySelector('.fl-pixel-chip')?.dataset.led !== '2'"
    )

    # LED 3 is by the frame's right edge; the readout opens leftward and fits.
    x3, y3 = _led_position(page, 3)
    page.mouse.move(x3, y3)
    expect(chip).to_contain_text("rgb(255, 80, 30) #FF501E")
    frame_box = _box(page, ".fl-canvas-frame")
    chip_box = _box(page, ".fl-pixel-chip")
    assert (
        chip_box[0] >= frame_box[0]
        and chip_box[0] + chip_box[2] <= frame_box[0] + frame_box[2]
    ), chip_box
    assert (
        chip_box[1] >= frame_box[1]
        and chip_box[1] + chip_box[3] <= frame_box[1] + frame_box[3]
    ), chip_box
    marker = _box(page, ".fl-pixel-marker")
    assert marker[0] + marker[2] / 2 == pytest.approx(x3, abs=2)
    assert marker[1] + marker[3] / 2 == pytest.approx(y3, abs=2)

    # A click copies the colour.
    page.mouse.click(x3, y3)
    expect(page.locator(".fl-toast")).to_have_text("Copied #FF501E")
    assert page.evaluate("() => navigator.clipboard.readText()") == "#FF501E"

    # Turned on while the sketch is paused, it reads the frame on screen.
    page.keyboard.press("i")
    expect(chip).to_have_count(0)
    page.get_by_role("button", name="Pause").click()
    expect(page.get_by_role("button", name="Play", exact=True)).to_be_visible()
    toggle.click()
    page.mouse.move(x3 - 2, y3 + 2)
    expect(chip).to_have_attribute("data-hex", "#FF501E")

    # Away from every LED there is nothing to report.
    frame = _box(page, ".fl-canvas-frame")
    page.mouse.move(frame[0] + 6, frame[1] + frame[3] - 6)
    expect(chip).to_have_count(0)

    # The I key turns the inspector off again.
    page.keyboard.press("i")
    expect(toggle).to_have_attribute("aria-pressed", "false")
    page.mouse.move(x3, y3)
    expect(chip).to_have_count(0)


def test_backdrop_and_screenmap_overlay(fresh_page: Page, mock_server_url: str) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    frame = page.locator(".fl-canvas-frame")
    backdrop = page.get_by_label("Backdrop")
    blend = "() => getComputedStyle(document.querySelector('#myCanvas')).mixBlendMode"
    stage_image = (
        "(sel) => getComputedStyle(document.querySelector(sel)).backgroundImage"
    )

    expect(page.locator(".fl-led-badge")).to_have_text("4 LEDs · 1 strip")
    expect(frame).to_have_attribute("data-backdrop", "black")
    assert page.evaluate(blend) == "normal"
    assert page.evaluate(f"() => localStorage.getItem('{VIEWPORT_KEY}')") is None

    backdrop.select_option(label="Subtle Grid")
    expect(frame).to_have_attribute("data-backdrop", "grid")
    assert page.evaluate(blend) == "screen"
    assert "linear-gradient" in str(page.evaluate(stage_image, STAGE))  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
    assert (
        page.evaluate(
            f"() => JSON.parse(localStorage.getItem('{VIEWPORT_KEY}')).backdrop"
        )
        == "grid"
    )

    # The overlay draws the strip from the same layout the inspector reads.
    overlay = page.locator(".fl-map-overlay")
    expect(overlay).to_have_count(0)
    page.get_by_role("button", name="ScreenMap overlay").click()
    expect(overlay).to_have_attribute("data-leds", "4")
    expect(overlay.locator("[data-strip='0'] .fl-map-strip")).to_have_text("Strip #0")
    expect(overlay.locator(".fl-map-index")).to_have_text(["0", "1", "2", "3"])
    expect(overlay.locator(".fl-map-axis")).to_have_text(["x 0", "x 3", "y 0", "y 1"])
    x1, y1 = _led_position(page, 1)
    dot = overlay.locator(".fl-map-dot").nth(1).bounding_box()
    assert dot is not None
    assert dot["x"] + dot["width"] / 2 == pytest.approx(x1, abs=1.5)
    assert dot["y"] + dot["height"] / 2 == pytest.approx(y1, abs=1.5)
    assert _number(page, _OVERFLOW_X) <= 0

    # The backdrop is kept for the next visit; the overlay is not.
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(frame).to_have_attribute("data-backdrop", "grid")
    expect(backdrop).to_have_value("grid")
    expect(overlay).to_have_count(0)
    backdrop.select_option(label="Pure Black")
    assert page.evaluate(blend) == "normal"


CHROME_KEY = "fastled.chrome.v1"
_RENDER_COUNTS = "() => ({ ...window.__fastledRenderCounts })"
_SLIDER_VALUE = "(el) => el.value"


def _render_counts(page: Page) -> dict[str, int]:
    raw: object = page.evaluate(_RENDER_COUNTS)  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
    return cast(dict[str, int], raw)


def test_slider_readout_edits_and_controls_reset(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.add_init_script("window.__fastledRenderCounts = {};")
    _open_sketch(page, mock_server_url)
    brightness = page.get_by_role("slider", name="Brightness")
    flow = page.get_by_role("slider", name="Flow Speed")
    output = page.locator(OUTPUT)

    # Click the readout, type a value, Enter: the slider and the sketch both get it.
    page.get_by_role("button", name="Brightness value 128. Edit").click()
    editor = page.get_by_label("Brightness value", exact=True)
    expect(editor).to_be_focused()
    editor.fill("200")
    editor.press("Enter")
    expect(brightness).to_have_value("200")
    expect(output).to_contain_text('ui {"1":200}')
    expect(
        page.get_by_role("button", name="Brightness value 200. Edit")
    ).to_be_visible()

    # Out of range is clamped, Escape cancels, and text is ignored.
    page.get_by_role("button", name="Brightness value 200. Edit").click()
    editor.fill("999")
    editor.press("Enter")
    expect(brightness).to_have_value("255")
    page.get_by_role("button", name="Brightness value 255. Edit").click()
    editor.fill("17")
    editor.press("Escape")
    expect(brightness).to_have_value("255")
    # Opening the editor and leaving it is not an edit.
    sent = output.inner_text().count("ui {")
    page.get_by_role("button", name="Brightness value 255. Edit").click()
    editor.press("Tab")
    expect(editor).to_have_count(0)
    assert output.inner_text().count("ui {") == sent
    page.get_by_role("button", name="Brightness value 255. Edit").click()
    editor.fill("bright")
    editor.press("Enter")
    expect(brightness).to_have_value("255")
    # Keys typed into the editor are not shortcuts: 0 would reset the zoom, r would record.
    expect(page.get_by_role("button", name="Pause")).to_be_visible()

    # A changed slider offers a reset; double-clicking its label does the same.
    assert "128" not in output.inner_text().split('ui {"1":255}')[-1]
    page.get_by_role("button", name="Reset Brightness to 128").click()
    expect(brightness).to_have_value("128")
    expect(output).to_contain_text('ui {"1":128}')
    expect(page.get_by_role("button", name="Reset Brightness to 128")).to_have_count(0)
    flow.fill("77")
    page.locator("label[for='slider-2']").dblclick()
    expect(flow).to_have_value("42")

    # Editing one slider re-renders that slider and nothing around it.
    page.wait_for_timeout(500)
    before = _render_counts(page)
    brightness.focus()
    for _ in range(5):
        page.keyboard.press("ArrowRight")
    expect(brightness).to_have_value("133")
    # The sketch has the last value, so the frame that sent it is over.
    expect(output).to_contain_text('ui {"1":133}')
    after = _render_counts(page)
    for name in ("App", "Toolbar", "SketchControls", "CanvasViewport"):
        assert before[name] > 0, f"{name} render counter was not active"
        assert after[name] == before[name], f"{name} re-rendered"
    assert after["SliderControl"] - before["SliderControl"] == 5

    # Reset Defaults puts every kind of control back.
    flow.fill("9")
    page.get_by_label("Palette").select_option("2")
    page.get_by_label("Reverse").check(force=True)
    page.get_by_label("LED Count").fill("99")
    page.get_by_role("button", name="Reset Defaults").click()
    expect(page.locator(".fl-toast")).to_have_text("5 controls reset")
    expect(brightness).to_have_value("128")
    expect(flow).to_have_value("42")
    expect(page.get_by_label("Palette")).to_have_value("0")
    expect(page.get_by_label("Reverse")).not_to_be_checked()
    expect(page.get_by_label("LED Count")).to_have_value("64")
    expect(output).to_contain_text('"2":42')
    expect(output).to_contain_text('"4":false')


def test_json_inspector_keyboard_navigation(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    opener = page.get_by_role("button", name="UI Events")
    opener.press("Enter")
    expect(page.locator("#fl-tab-inspector")).to_be_focused()
    first = page.get_by_role("separator", name="Resize dock")
    close = page.get_by_role("button", name="Close utility drawer")
    last = page.get_by_role("tabpanel", name="JSON UI Inspector")
    close.press("Tab")
    expect(last).to_be_focused(timeout=5000)
    # Force overflow even when the mock sketch has only a few events.
    last.evaluate(
        """panel => {
            const spacer = document.createElement('div');
            spacer.style.height = '3000px';
            panel.appendChild(spacer);
            panel.scrollTop = 0;
        }"""
    )
    page.keyboard.press("Space")
    page.wait_for_function(
        "document.querySelector('#fl-tabpanel-drawer').scrollTop > 0"
    )
    # Count from after the scroll so an in-flight frame cannot mask a pause.
    page.wait_for_function(
        "before => globalThis.fastLEDFrameCount > before + 3", arg=_frames(page)
    )
    first.press("Shift+Tab")
    expect(last).to_be_focused()
    page.keyboard.press("Tab")
    expect(first).to_be_focused()
    search = page.get_by_label("Filter UI JSON events")
    search.fill("brightness")
    search.press("Escape")
    expect(page.locator(".fl-drawer")).to_be_hidden()
    expect(opener).to_be_focused()


def test_json_inspector_follows_a_slider_without_rerendering_the_page(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.add_init_script("window.__fastledRenderCounts = {};")
    _open_sketch(page, mock_server_url)
    page.get_by_role("button", name="UI Events").click()
    tab = page.locator("#fl-tab-inspector")
    rows = page.locator(".fl-inspector-row")
    # The sketch's controls arrived as one event.
    expect(tab).to_have_text("JSON UI Inspector (1)")
    brightness = page.get_by_role("slider", name="Brightness")
    brightness.focus()
    before = _render_counts(page)

    page.keyboard.press("ArrowRight")
    expect(page.locator(OUTPUT)).to_contain_text('ui {"1":129}')
    expect(tab).to_have_text("JSON UI Inspector (2)")
    expect(rows.last).to_contain_text('{"1":129}')
    # Nothing that follows the change re-renders the page either.
    page.wait_for_timeout(1500)
    after = _render_counts(page)
    for name in ("App", "Toolbar", "SketchControls", "CanvasViewport"):
        assert before[name] > 0, f"{name} render counter was not active"
        assert after[name] == before[name], f"{name} re-rendered"

    # Paused, it lets changes pass; cleared, it is empty and then goes on.
    drawer = page.locator(".fl-drawer-actions")
    drawer.get_by_role("button", name="Pause").click()
    brightness.press("ArrowRight")
    expect(page.locator(OUTPUT)).to_contain_text('ui {"1":130}')
    expect(tab).to_have_text("JSON UI Inspector (2)")
    drawer.get_by_role("button", name="Clear").click()
    expect(tab).to_have_text("JSON UI Inspector (0)")
    expect(rows).to_have_count(0)
    drawer.get_by_role("button", name="Resume").click()
    brightness.press("ArrowRight")
    expect(rows).to_have_count(1)
    expect(rows.last).to_contain_text('{"1":131}')


def test_presets_and_share_link_restore_controls(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.context.grant_permissions(["clipboard-read", "clipboard-write"])
    _open_sketch(page, mock_server_url)
    brightness = page.get_by_role("slider", name="Brightness")
    palette = page.get_by_label("Palette")
    reverse = page.get_by_label("Reverse")
    preset = page.get_by_label("Preset", exact=True)

    brightness.fill("200")
    palette.select_option("2")
    reverse.check(force=True)

    # Save the values under a name.
    page.get_by_role("button", name="Save", exact=True).click()
    page.get_by_label("Preset name").fill("warm")
    page.get_by_label("Preset name").press("Enter")
    expect(page.locator(".fl-toast")).to_have_text('Preset "warm" saved')
    expect(preset).to_have_value("warm")

    # Change everything, then load the preset.
    brightness.fill("10")
    palette.select_option("0")
    reverse.uncheck(force=True)
    page.get_by_role("button", name="Load preset warm").click()
    expect(brightness).to_have_value("200")
    expect(palette).to_have_value("2")
    expect(reverse).to_be_checked()
    expect(page.locator(OUTPUT)).to_contain_text('"1":200,"3":2,"4":true')

    # The share link carries what differs from the sketch's defaults.
    page.get_by_role("button", name="Copy Share Link").click()
    expect(page.locator(".fl-toast")).to_have_text("Share link copied")
    link: object = page.evaluate("() => navigator.clipboard.readText()")  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
    assert isinstance(link, str) and "#ui=" in link, link

    # Presets outlive the page; the controls themselves start from defaults.
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(brightness).to_have_value("128")
    expect(preset.locator("option")).to_have_text(["Presets…", "warm"])
    preset.select_option("warm")
    expect(brightness).to_have_value("200")
    page.get_by_role("button", name="Delete preset warm").click()
    expect(preset.locator("option")).to_have_text(["No presets yet"])
    stored: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "() => Object.keys(localStorage).filter((k) => k.startsWith('fastled.presets.'))"
    )
    assert stored == []

    # Opening the share link starts the sketch with those values, and tells the sketch.
    # In the tab that already shows the sketch, the link applies without a reload.
    page.goto(link)
    expect(brightness).to_have_value("200")
    expect(palette).to_have_value("2")
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(brightness).to_have_value("200")
    expect(palette).to_have_value("2")
    expect(reverse).to_be_checked()
    expect(page.get_by_role("slider", name="Flow Speed")).to_have_value("42")
    expect(page.locator(OUTPUT)).to_contain_text('"1":200')
    expect(page.get_by_role("button", name="Reset Brightness to 128")).to_be_visible()

    # A sketch reset is a fresh start of the same link.
    brightness.fill("31")
    page.get_by_role("button", name="Reset", exact=True).click()
    expect(brightness).to_have_value("200", timeout=STARTUP_TIMEOUT_MS)

    # A damaged link is ignored.
    page.goto(f"{mock_server_url}/#ui=%%%")
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(brightness).to_have_value("128")


@pytest.mark.parametrize(
    ("width", "height"), [(1440, 900), (1024, 768), (800, 600), (390, 844)]
)
def test_controls_sidebar_resizes_and_collapses(
    fresh_page: Page, mock_server_url: str, width: int, height: int
) -> None:
    page = fresh_page
    page.set_viewport_size({"width": width, "height": height})
    _open_sketch(page, mock_server_url)
    toggle = page.get_by_role("button", name="Controls sidebar")
    controls = page.locator("#ui-controls")
    handle = page.locator(".fl-inspector-resizer")
    stacked = width <= 760

    def check_layout() -> None:
        assert _number(page, _OVERFLOW_X) <= 0, "horizontal overflow"
        if controls.is_visible() and not stacked:
            canvas = _box(page, ".fl-canvas-main")
            side = _box(page, "#ui-controls")
            assert canvas[0] + canvas[2] <= side[0] + 0.5, (
                "canvas overlaps the controls"
            )
            assert side[0] + side[2] <= width + 0.5

    def side_width() -> float:
        return _box(page, "#ui-controls")[2]

    check_layout()
    if stacked:
        expect(handle).to_be_hidden()
    else:
        start = side_width()

        def drag(dx: int) -> None:
            box = handle.bounding_box()
            assert box is not None
            x, y = box["x"] + box["width"] / 2, box["y"] + box["height"] / 2
            page.mouse.move(x, y)
            page.mouse.down()
            page.mouse.move(x + dx / 2, y, steps=3)
            page.mouse.move(x + dx, y, steps=3)
            page.mouse.up()

        # Dragging left widens the sidebar, within 260 to 480 px and the window.
        drag(-3000)
        widest = side_width()
        assert start <= widest <= 480
        check_layout()
        drag(3000)
        assert side_width() == pytest.approx(260, abs=1)
        check_layout()
        stored: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
            f"() => JSON.parse(localStorage.getItem('{CHROME_KEY}')).inspectorWidth"
        )
        assert stored == 260
        if width >= 1440:
            drag(-70)
            assert side_width() == pytest.approx(330, abs=1.5)
            assert widest == pytest.approx(480, abs=1)
        # A click on the handle that does not move it changes nothing.
        box = handle.bounding_box()
        assert box is not None
        kept = side_width()
        page.mouse.click(box["x"] + box["width"] / 2, box["y"] + 40)
        assert side_width() == kept
        # The keyboard works too, and a double-click goes back to the default.
        handle.focus()
        before = side_width()
        page.keyboard.press("ArrowLeft")
        assert side_width() >= before
        handle.dblclick()
        assert side_width() == pytest.approx(start, abs=1)
        check_layout()

    # Collapsing hands the whole width to the canvas, and is remembered.
    canvas_before = _box(page, ".fl-canvas-main")[2]
    toggle.click()
    expect(toggle).to_have_attribute("aria-pressed", "false")
    expect(controls).to_be_hidden()
    check_layout()
    if not stacked:
        assert _box(page, ".fl-canvas-main")[2] == pytest.approx(width, abs=1)
        assert _box(page, ".fl-canvas-main")[2] > canvas_before
    page.reload()
    page.wait_for_selector("#ui-controls", state="attached", timeout=STARTUP_TIMEOUT_MS)
    expect(toggle).to_have_attribute("aria-pressed", "false")
    expect(controls).to_be_hidden()
    toggle.click()
    expect(controls).to_be_visible()
    expect(page.get_by_role("slider", name="Brightness")).to_be_visible()
    check_layout()


def test_control_search_and_collapse_all(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    search = page.get_by_label("Search controls")
    headers = page.locator(".fl-group-header")

    # Six controls: no search box.
    expect(search).to_have_count(0)
    expect(headers).to_have_count(2)

    # The sketch adds more, as a larger sketch would.
    page.evaluate(
        """() => {
            const elements = [];
            for (let i = 0; i < 6; i++) {
              elements.push({ id: 20 + i, name: `Layer ${i} Speed`, type: 'slider', value: i, min: 0, max: 10,
                              step: 1, group: i < 3 ? 'Layers A' : 'Layers B' });
            }
            window.fastLEDRuntime.worker.dispatchEvent(new MessageEvent('message', {
              data: { type: 'ui_elements_add', payload: { elements } },
            }));
        }"""
    )
    expect(search).to_be_visible()
    expect(headers).to_have_count(4)
    sliders = page.locator("#ui-controls .slider-control")
    expect(sliders).to_have_count(8)

    # Collapse all hides every control; a search still finds them.
    page.get_by_role("button", name="Collapse all").click()
    expect(sliders).to_have_count(0)
    for i in range(4):
        expect(headers.nth(i)).to_have_attribute("aria-expanded", "false")
    search.fill("speed")
    expect(sliders).to_have_count(7)
    expect(page.get_by_role("slider", name="Flow Speed")).to_be_visible()
    expect(page.get_by_role("slider", name="Brightness")).to_have_count(0)
    # A group's name matches all of its controls.
    search.fill("layers b")
    expect(headers).to_have_text(["Layers B"])
    expect(sliders).to_have_count(3)
    search.fill("no such control")
    expect(page.locator(".fl-control-empty")).to_contain_text("No control matches")
    expect(headers).to_have_count(0)

    # Clearing the search goes back to the collapsed groups; Expand all opens them.
    search.fill("")
    expect(sliders).to_have_count(0)
    page.get_by_role("button", name="Expand all").click()
    expect(sliders).to_have_count(8)
    headers.nth(1).click()
    expect(headers.nth(1)).to_have_attribute("aria-expanded", "false")
    expect(page.get_by_role("button", name="Collapse all")).to_be_visible()
    assert _number(page, _OVERFLOW_X) <= 0


def test_theme_switch_persists(fresh_page: Page, mock_server_url: str) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    theme = "() => document.documentElement.dataset.theme"
    surface = (
        "() => getComputedStyle(document.querySelector('.fl-toolbar')).backgroundColor"
    )
    text = "() => getComputedStyle(document.querySelector('.fl-sketch-title')).color"

    assert page.evaluate(theme) == "dark"
    dark = (page.evaluate(surface), page.evaluate(text))
    page.get_by_role("button", name="Theme: Dark Studio").click()
    assert page.evaluate(theme) == "contrast"
    assert page.evaluate(text) == "rgb(255, 255, 255)"
    page.get_by_role("button", name="Theme: High-Contrast").click()
    assert page.evaluate(theme) == "light"
    light = (page.evaluate(surface), page.evaluate(text))
    assert light != dark
    assert light[1] == "rgb(20, 23, 28)"
    # The log drawer stays a dark surface, so its level colours stay readable.
    page.locator(DOCK_BUTTON).click()
    drawer: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """() => {
            const d = getComputedStyle(document.querySelector('.fl-drawer'));
            return [d.getPropertyValue('--fl-bg').trim(), d.getPropertyValue('--fl-text').trim()];
        }"""
    )
    assert drawer == ["#0c0d10", "#eef0f4"]
    page.locator(DOCK_BUTTON).click()

    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    assert page.evaluate(theme) == "light"
    expect(page.get_by_role("button", name="Theme: Light")).to_be_visible()
    page.get_by_role("button", name="Theme: Light").click()
    assert page.evaluate(theme) == "dark"
    assert (page.evaluate(surface), page.evaluate(text)) == dark

    # The glyph buttons are icons now, and keep their names.
    for name in ("Keyboard shortcuts", "Controls sidebar"):
        expect(page.get_by_role("button", name=name)).to_be_visible()
    expect(page.locator(".fl-group-header svg.fl-icon")).to_have_count(2)


def test_telemetry_popover_shows_live_metrics(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    pill = page.get_by_role("button", name="Performance telemetry")
    popover = page.get_by_role("dialog", name="Performance telemetry")
    spark = popover.locator("canvas.fl-telemetry-spark")
    expect(pill).to_have_attribute("aria-expanded", "false")
    expect(popover).to_have_count(0)

    pill.click()
    expect(popover).to_be_visible()
    expect(pill).to_have_attribute("aria-expanded", "true")

    # The sparkline has samples and ink, and keeps receiving samples.
    page.wait_for_function(
        "() => Number(document.querySelector('.fl-telemetry-spark')?.dataset.samples) >= 2",
        timeout=STARTUP_TIMEOUT_MS,
    )
    inked = """() => {
        const c = document.querySelector('.fl-telemetry-spark');
        const d = c.getContext('2d').getImageData(0, 0, c.width, c.height).data;
        for (let i = 3; i < d.length; i += 4) { if (d[i] > 0) return true; }
        return false;
    }"""
    assert page.evaluate(inked) is True
    # The count stops at the ring's size; the version goes up with every sample.
    version = _number(
        page,
        "() => Number(document.querySelector('.fl-telemetry-spark').dataset.version)",
    )
    page.wait_for_function(
        "(n) => Number(document.querySelector('.fl-telemetry-spark').dataset.version) > n",
        arg=version,
        timeout=STARTUP_TIMEOUT_MS,
    )

    # Live timing: the sketch is running, so its frame rate is not zero.
    expect(popover.locator(".fl-telemetry-legend .fps")).to_have_text(
        re.compile(r"^[1-9]\d* fps$"), timeout=STARTUP_TIMEOUT_MS
    )
    rows: object = popover.locator(".fl-telemetry-metric").evaluate_all(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "(els) => els.map((el) => [el.querySelector('dt').textContent, el.querySelector('dd').textContent])"
    )
    labels = [cast(list[str], row)[0] for row in cast(list[object], rows)]
    assert labels == [
        "WASM loop()",
        "WebGL render",
        "Main thread / transfer",
        "Dropped frames",
    ]
    for row in cast(list[list[str]], rows)[:3]:
        assert re.fullmatch(r"\d+\.\d+ ms", row[1]), row
    assert re.fullmatch(r"\d+", cast(list[list[str]], rows)[3][1])

    # The badges describe this environment.
    on_main: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "() => window.fastLEDRuntime.renderOnMainThread"
    )
    expect(popover.locator("[data-badge='mode']")).to_have_text(
        "Main-Thread Fallback" if on_main else "OffscreenCanvas Worker"
    )
    expect(popover.locator("[data-badge='webgl']")).to_have_text(
        "No WebGL2" if on_main else "WebGL2"
    )
    expect(popover.locator("[data-badge='renderer']")).to_have_text("Bloom")
    expect(popover.locator("[data-badge='leds']")).to_have_text("4 LEDs")
    expect(popover.locator("[data-badge='current']")).to_have_text(
        re.compile(r"^≈ \d+(\.\d+)? m?A at 5 V$")
    )

    # It stays inside the window and adds no horizontal scroll.
    box = popover.bounding_box()
    assert box is not None
    assert box["x"] >= 0 and box["x"] + box["width"] <= 1280
    assert page.evaluate(_OVERFLOW_X) <= 0

    # Telemetry re-renders the popover's numbers, not the application.
    page.evaluate("() => { window.__fastledRenderCounts = {}; }")
    before = _render_counts(page)
    page.wait_for_function(
        "(n) => (window.__fastledRenderCounts.TelemetryMetrics ?? 0) >= n + 2",
        arg=before.get("TelemetryMetrics", 0),
        timeout=STARTUP_TIMEOUT_MS,
    )
    after = _render_counts(page)
    for name in ("App", "Toolbar", "SketchControls", "CanvasViewport"):
        assert after.get(name, 0) == before.get(name, 0), name

    # Escape closes it and gives the focus back; it does nothing else.
    running = page.get_by_role("button", name="Pause")
    expect(running).to_be_visible()
    page.keyboard.press("Escape")
    expect(popover).to_have_count(0)
    expect(pill).to_be_focused()
    expect(running).to_be_visible()

    # A click anywhere else closes it too, and that click still does its job.
    pill.click()
    expect(popover).to_be_visible()
    page.click("button:has-text('Tile')")
    expect(popover).to_have_count(0)
    pill.click()
    expect(popover.locator("[data-badge='renderer']")).to_have_text("Tile")
    # A click inside leaves it open; the pill toggles it.
    popover.locator(".fl-telemetry-metrics").click()
    expect(popover).to_be_visible()
    pill.click()
    expect(popover).to_have_count(0)

    # Moving the focus to another control with the keyboard closes it, so
    # that control's own keys, Escape included, are never taken from it.
    pill.click()
    expect(popover).to_be_visible()
    page.keyboard.press("Tab")
    expect(pill).not_to_be_focused()
    expect(popover).to_have_count(0)

    # At phone width the pill is hidden, and an open popover goes with it.
    pill.click()
    expect(popover).to_be_visible()
    page.set_viewport_size({"width": 390, "height": 844})
    expect(popover).to_have_count(0)
    assert page.evaluate(_OVERFLOW_X) <= 0
    page.set_viewport_size({"width": 1280, "height": 800})

    # Closed, the sparkline's drawing loop is gone with its canvas.
    assert page.locator(".fl-telemetry-spark").count() == 0


def test_video_settings_keyboard_focus(fresh_page: Page, mock_server_url: str) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    opener = page.get_by_role("button", name="Video", exact=True)
    opener.press("Enter")
    close = page.get_by_role("button", name="Close video settings")
    apply = page.locator("#video-settings-apply")
    expect(close).to_be_focused()
    close.press("Shift+Tab")
    expect(apply).to_be_focused()
    apply.press("Tab")
    expect(close).to_be_focused()
    page.keyboard.press("Escape")
    expect(page.locator("#video-settings-popup")).not_to_be_visible()
    expect(opener).to_be_focused()


def test_video_settings_mark_unsupported_codecs_and_apply_presets(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    # A browser that records WebM, and neither MP4 nor AV1.
    page.add_init_script(
        """
        if (typeof MediaRecorder !== 'undefined') {
          MediaRecorder.isTypeSupported = (mime) => mime.startsWith('video/webm') && !mime.includes('av1');
        }
        """
    )
    _open_sketch(page, mock_server_url)
    saved = (
        "() => JSON.parse(localStorage.getItem('fastled.videoSettings.v1') || 'null')"
    )
    assert page.evaluate(saved) is None

    page.click("button:has-text('Video')")
    page.wait_for_selector("#video-settings-popup[open]")
    codec = page.locator("#video-codec")
    options: object = codec.locator("option").evaluate_all(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "(els) => els.map((el) => [el.value, el.disabled, el.textContent])"
    )
    assert options == [
        [
            "video/mp4;codecs=avc1.42E01E",
            True,
            "H.264 Baseline (MP4) — not supported by this browser",
        ],
        ["video/webm;codecs=vp8", False, "VP8 (WebM — Fast)"],
        ["video/webm;codecs=vp9", False, "VP9 (WebM — Balanced)"],
        ["video/webm", False, "WebM (Auto)"],
        [
            "video/webm;codecs=av1",
            True,
            "AV1 (WebM — High Quality) — not supported by this browser",
        ],
    ]
    # The default is H.264 in MP4; a codec that can be recorded takes its place.
    expect(codec).to_have_value("video/webm;codecs=vp9")
    note = page.locator("#video-codec-note")
    expect(note).to_have_text(
        "H.264 Baseline (MP4) is not supported by this browser. Using VP9 (WebM — Balanced)."
    )
    # Choosing a codec by hand ends the notice.
    codec.select_option("video/webm;codecs=vp8")
    expect(note).to_have_text("")
    # The defaults name H.264 again, and the usable codec replaces it again.
    page.click("#video-settings-reset")
    expect(codec).to_have_value("video/webm;codecs=vp9")
    expect(note).to_have_text(
        "H.264 Baseline (MP4) is not supported by this browser. Using VP9 (WebM — Balanced)."
    )
    codec.select_option("video/webm;codecs=vp8")
    expect(note).to_have_text("")

    # One click sets a bitrate and frame rate.
    lossless = page.get_by_role("button", name="Lossless-like")
    expect(lossless).to_have_attribute("aria-pressed", "false")
    lossless.click()
    expect(lossless).to_have_attribute("aria-pressed", "true")
    expect(page.locator("#video-bitrate")).to_have_value("50")
    expect(page.locator("#video-fps")).to_have_value("60")
    page.get_by_role("button", name="Web 720p").click()
    expect(lossless).to_have_attribute("aria-pressed", "false")
    expect(page.locator("#video-bitrate")).to_have_value("5")
    expect(page.locator("#video-fps")).to_have_value("30")
    # Moving a slider off the preset's value leaves no preset selected.
    page.locator("#video-bitrate").fill("6")
    expect(page.get_by_role("button", name="Web 720p")).to_have_attribute(
        "aria-pressed", "false"
    )
    page.get_by_role("button", name="High 1080p").click()
    page.click("#video-settings-apply")
    assert page.evaluate(saved) == {
        "videoCodec": "video/webm;codecs=vp8",
        "videoBitrate": 12,
        "audioCodec": "aac",
        "audioBitrate": 192,
        "fps": 60,
    }

    # Cancelling keeps what was saved, the replaced codec included.
    page.evaluate(
        """() => {
            const s = JSON.parse(localStorage.getItem('fastled.videoSettings.v1'));
            s.videoCodec = 'video/webm;codecs=av1';
            localStorage.setItem('fastled.videoSettings.v1', JSON.stringify(s));
        }"""
    )
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    page.click("button:has-text('Video')")
    page.wait_for_selector("#video-settings-popup[open]")
    expect(page.locator("#video-codec")).to_have_value("video/webm;codecs=vp9")
    expect(page.locator("#video-codec-note")).to_contain_text(
        "AV1 (WebM — High Quality) is not supported"
    )
    page.click("#video-settings-cancel")
    stored = cast(dict[str, object], page.evaluate(saved))
    assert stored["videoCodec"] == "video/webm;codecs=av1"


def test_recording_shows_an_elapsed_timer(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    _open_sketch(page, mock_server_url)
    timer = page.locator(".fl-rec-timer")
    record = page.locator("#record-btn")
    expect(timer).to_have_count(0)

    record.click()
    expect(record).to_have_attribute("aria-pressed", "true")
    expect(timer).to_have_text(re.compile(r"^REC 00:0[01]$"))
    expect(timer).to_have_attribute("role", "timer")
    # It counts, and it pulses.
    expect(timer).to_have_text(re.compile(r"^REC 00:0[2-9]$"), timeout=20_000)
    animation: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "() => getComputedStyle(document.querySelector('.fl-rec-dot')).animationName"
    )
    assert animation == "fl-rec-pulse"
    # The pill sits inside the canvas frame, so fullscreen shows it too.
    inside: object = page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        "() => !!document.querySelector('.fl-canvas-frame .fl-rec-timer')"
    )
    assert inside is True
    assert page.evaluate(_OVERFLOW_X) <= 0

    record.click()
    expect(record).to_have_attribute("aria-pressed", "false")
    expect(timer).to_have_count(0)

    # A second recording starts its clock again.
    record.click()
    expect(timer).to_have_text(re.compile(r"^REC 00:0[01]$"))
    record.click()
    expect(timer).to_have_count(0)


# --- #5777: FastLED/cli live development ---


def _terminal_inputs(sent: list[str]) -> str:
    messages = [as_object(load_json(m)) for m in sent]
    return "".join(get_str(m, "data") for m in messages if m.get("type") == "input")


@pytest.mark.parametrize(("width", "height"), [(1280, 800), (390, 844)])
def test_terminal_docks_below_the_canvas_and_pops_out(
    fresh_page: Page, mock_server_url: str, width: int, height: int
) -> None:
    page = fresh_page
    page.set_viewport_size({"width": width, "height": height})
    _serve_controls(page, mock_server_url)
    sent: list[str] = []
    shells: list[WebSocketRoute] = []

    def shell(ws: WebSocketRoute) -> None:
        shells.append(ws)
        ws.on_message(lambda message: sent.append(str(message)))
        ws.send(b"prompt$ ")

    page.route_web_socket("**/terminal/ws", shell)
    page.goto(f"{mock_server_url}/?terminal=1")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    dialog_open = "() => document.getElementById('terminal-dialog').open"
    docked = page.locator(".fl-drawer #terminal-container")
    popped = page.locator("#terminal-dialog #terminal-container")

    # The Terminal button opens it in the drawer, with the canvas still in view.
    page.click("#terminal-open")
    expect(docked).to_be_visible()
    expect(page.locator("#terminal-status")).to_contain_text("Connected")
    expect(docked).to_contain_text("prompt$")
    expect(page.locator("#fl-tab-terminal")).to_have_attribute("aria-selected", "true")
    assert page.evaluate(dialog_open) is False
    canvas = page.locator("#myCanvas").bounding_box()
    drawer = page.locator(".fl-drawer").bounding_box()
    assert canvas is not None and drawer is not None
    assert canvas["height"] > 40
    assert canvas["y"] + canvas["height"] <= drawer["y"] + 1
    assert page.evaluate(_OVERFLOW_X) <= 0

    # Keys go to the shell, not to the page's shortcuts.
    page.keyboard.type("ls r")
    expect(page.get_by_role("button", name="Pause")).to_be_visible()
    page.wait_for_timeout(100)
    assert _terminal_inputs(sent) == "ls r"

    # Popped out, it is the same terminal on the same connection.
    page.click("#terminal-popout")
    expect(popped).to_be_visible()
    expect(popped).to_contain_text("prompt$")
    assert page.evaluate(dialog_open) is True
    expect(page.locator(".fl-drawer")).to_have_count(0)
    expect(page.locator("#terminal-popout")).to_have_text("Dock")
    page.keyboard.type("a")
    shells[0].send(b"more output")
    expect(popped).to_contain_text("more output")

    # Docked again, still the same one.
    page.click("#terminal-popout")
    expect(docked).to_be_visible()
    expect(docked).to_contain_text("more output")
    assert page.evaluate(dialog_open) is False
    expect(page.locator("#terminal-popout")).to_have_text("Pop Out")
    page.keyboard.type("b")
    page.wait_for_timeout(100)
    assert _terminal_inputs(sent) == "ls rab"

    # Another tab, then back: the shell kept running and kept its screen.
    page.click("#fl-tab-inspector")
    expect(page.locator("#terminal-container")).not_to_be_visible()
    shells[0].send(b" while away")
    page.click("#fl-tab-terminal")
    expect(docked).to_contain_text("while away")

    # Close hides it and returns the focus; the button brings it back as it was.
    page.click("#terminal-close")
    expect(page.locator(".fl-drawer")).to_have_count(0)
    expect(page.locator("#terminal-open")).to_be_focused()
    page.click("#terminal-open")
    expect(docked).to_contain_text("while away")

    # Popped out and closed, the drawer's Terminal tab docks it again.
    page.click("#terminal-popout")
    expect(popped).to_be_visible()
    page.click("#terminal-close")
    page.locator(DOCK_BUTTON).click()
    page.click("#fl-tab-terminal")
    expect(docked).to_contain_text("while away")
    assert page.evaluate(dialog_open) is False
    assert len(shells) == 1
    assert page.evaluate(_OVERFLOW_X) <= 0


# A stand-in for the browser's EventSource: the test delivers the events.
_FAKE_EVENT_SOURCE = """
window.__buildStreams = [];
window.EventSource = class {
  constructor(url) {
    this.url = String(url);
    this.readyState = 0;
    this.onopen = this.onmessage = this.onerror = null;
    window.__buildStreams.push(this);
    setTimeout(() => { this.readyState = 1; if (this.onopen) this.onopen(new Event('open')); }, 0);
  }
  close() { this.readyState = 2; }
};
window.__build = (event) => {
  const stream = window.__buildStreams[window.__buildStreams.length - 1];
  stream.onmessage(new MessageEvent('message', { data: JSON.stringify(event) }));
};
"""


def _build(page: Page, **event: str) -> None:
    page.evaluate("(event) => window.__build(event)", event)


def test_build_stream_badge_and_compile_error_overlay(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.add_init_script(_FAKE_EVENT_SOURCE)
    page.add_init_script(
        """
        window.__copied = null;
        Object.defineProperty(navigator, 'clipboard', {
          value: { writeText: async (text) => { window.__copied = text; } },
        });
        """
    )
    _serve_controls(page, mock_server_url)
    badge = page.locator(".fl-build-badge")
    overlay = page.get_by_role("alert", name="Build error")

    # Not served by FastLED/cli: no stream is opened and no badge is shown.
    page.goto(f"{mock_server_url}/")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    assert page.evaluate("() => window.__buildStreams.length") == 0
    expect(badge).to_have_count(0)

    page.goto(f"{mock_server_url}/?terminal=1")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    assert page.evaluate("() => window.__buildStreams.map((s) => s.url)") == [
        "/build-stream"
    ]
    expect(badge).to_have_text("Live")
    expect(badge).to_have_attribute("data-status", "live")
    expect(overlay).to_have_count(0)

    _build(page, type="status", status="compiling", message="Building...")
    expect(badge).to_have_text("Compiling…")
    _build(page, type="log", line="Compiling sketch.ino.cpp", stream="stdout")
    _build(
        page,
        type="log",
        line="\x1b[1msrc/sketch.ino.cpp:12:5: \x1b[31merror: \x1b[0m'leds' was not declared in this scope",
        stream="stderr",
    )
    _build(
        page,
        type="log",
        line="src/sketch.ino.cpp:12:5: note: suggested alternative: 'led'",
        stream="stderr",
    )
    _build(
        page,
        type="log",
        line="src/fx.h:40: warning: unused variable 'hue'",
        stream="stderr",
    )
    expect(overlay).to_have_count(0)
    _build(page, type="status", status="error", message="Compilation failed")

    expect(badge).to_have_text("Build Error")
    expect(badge).to_have_attribute("data-status", "error")
    expect(overlay).to_be_visible()
    expect(overlay.locator("strong")).to_have_text("Compilation failed")
    expect(overlay.locator(".fl-build-error-counts")).to_have_text("1 error, 1 warning")
    rows: object = overlay.locator(".fl-build-diagnostic").evaluate_all(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """(els) => els.map((el) => [
            el.dataset.severity,
            el.querySelector('.file').textContent,
            el.querySelector('.line').textContent,
            el.querySelector('.column')?.textContent ?? null,
            el.querySelector('.message').textContent,
        ])"""
    )
    assert rows == [
        [
            "error",
            "src/sketch.ino.cpp",
            "12",
            "5",
            "'leds' was not declared in this scope",
        ],
        ["note", "src/sketch.ino.cpp", "12", "5", "suggested alternative: 'led'"],
        ["warning", "src/fx.h", "40", None, "unused variable 'hue'"],
    ]

    # The overlay is inside the canvas frame, and the last good build keeps running.
    assert page.evaluate(
        "() => !!document.querySelector('.fl-canvas-frame .fl-build-error')"
    )
    frames = _frames(page)
    page.wait_for_function("(n) => globalThis.fastLEDFrameCount > n", arg=frames)
    assert page.evaluate(_OVERFLOW_X) <= 0
    page.set_viewport_size({"width": 390, "height": 844})
    expect(overlay).to_be_visible()
    assert page.evaluate(_OVERFLOW_X) <= 0
    page.set_viewport_size({"width": 1280, "height": 800})

    overlay.get_by_role("button", name="Copy error").click()
    expect(overlay.get_by_role("button", name="Copied")).to_be_visible()
    assert page.evaluate("() => window.__copied") == (
        "Compilation failed\n"
        "src/sketch.ino.cpp:12:5: error: 'leds' was not declared in this scope\n"
        "src/sketch.ino.cpp:12:5: note: suggested alternative: 'led'\n"
        "src/fx.h:40: warning: unused variable 'hue'"
    )

    # Dismissed, the badge brings it back.
    overlay.get_by_role("button", name="Dismiss build error").click()
    expect(overlay).to_have_count(0)
    expect(badge).to_have_text("Build Error")
    badge.get_by_role("button", name="Build Error").click()
    expect(overlay).to_be_visible()

    # The next build clears it; an error with nothing to parse shows the raw output.
    _build(page, type="status", status="compiling", message="Building...")
    expect(overlay).to_have_count(0)
    expect(badge).to_have_text("Compiling…")
    _build(
        page, type="log", line="wasm-ld: error: undefined symbol: loop", stream="stderr"
    )
    _build(page, type="log", line="src/fx.h:40: warning: unused", stream="stderr")
    _build(page, type="status", status="error", message="Link failed")
    expect(overlay.locator(".fl-build-diagnostic")).to_have_count(1)
    expect(overlay.locator(".fl-build-log")).to_have_text(
        "wasm-ld: error: undefined symbol: loop"
    )

    # The wheel scrolls the overlay; it does not zoom the canvas under it.
    overlay.hover()
    page.mouse.wheel(0, -300)
    page.wait_for_timeout(100)
    assert _zoom(page) == 1

    # A good build reloads the page onto it, and the error is gone. The page
    # need not have seen that build start.
    with page.expect_navigation(timeout=NAVIGATION_TIMEOUT_MS):
        _build(page, type="status", status="success", message="Done")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(badge).to_have_text("Live")
    expect(overlay).to_have_count(0)


def _reopen_build_stream(page: Page) -> None:
    """The stream reconnecting after a drop: EventSource opens again."""
    page.evaluate(
        "() => { const s = window.__buildStreams.at(-1); s.onopen(new Event('open')); }"
    )


def test_build_stream_reconnect_catches_up_with_missed_builds(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.add_init_script(_FAKE_EVENT_SOURCE)
    _serve_controls(page, mock_server_url)
    status: dict[str, str] = {"status": "success", "message": ""}
    page.route("**/build-status.json", lambda route: route.fulfill(json=status))
    badge = page.locator(".fl-build-badge")
    page.goto(f"{mock_server_url}/?terminal=1")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(badge).to_have_text("Live")

    # The stream replays nothing. A build that failed while it was down is
    # found by asking for the status when it opens again.
    _build(page, type="status", status="compiling", message="Building...")
    expect(badge).to_have_text("Compiling…")
    status.update(status="error", message="Compilation failed")
    _reopen_build_stream(page)
    expect(badge).to_have_text("Build Error")

    # Reconnecting with nothing missed changes nothing, and does not reload.
    page.evaluate("() => { window.__stayAlive = true; }")
    _reopen_build_stream(page)
    page.wait_for_timeout(400)
    assert page.evaluate("() => window.__stayAlive === true"), "the page reloaded"
    expect(badge).to_have_text("Build Error")

    # So is one that succeeded: the page reloads onto it, once.
    status.update(status="success", message="")
    with page.expect_navigation(timeout=NAVIGATION_TIMEOUT_MS):
        _reopen_build_stream(page)
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(badge).to_have_text("Live")
    page.evaluate("() => { window.__stayAlive = true; }")
    _reopen_build_stream(page)
    page.wait_for_timeout(400)
    assert page.evaluate("() => window.__stayAlive === true"), "the page reloaded again"

    # A whole build can pass while the stream is down: the page is "Live"
    # before and after. A cli that numbers its builds gives that away.
    status.update(build="41")
    _reopen_build_stream(page)
    page.wait_for_timeout(400)
    assert page.evaluate("() => window.__stayAlive === true"), "an unnumbered build"
    _reopen_build_stream(page)
    page.wait_for_timeout(400)
    assert page.evaluate("() => window.__stayAlive === true"), "the same build"
    status.update(build="42")
    with page.expect_navigation(timeout=NAVIGATION_TIMEOUT_MS):
        _reopen_build_stream(page)
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(badge).to_have_text("Live")
    page.evaluate("() => { window.__stayAlive = true; }")
    _reopen_build_stream(page)
    page.wait_for_timeout(400)
    assert page.evaluate("() => window.__stayAlive === true"), (
        "reloaded for build 42 twice"
    )


def test_new_build_saves_recorded_actions_before_reloading(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.add_init_script(_FAKE_EVENT_SOURCE)
    _serve_controls(page, mock_server_url)
    page.goto(f"{mock_server_url}/?terminal=1")
    slider = page.locator("#ui-controls input[type='range']").first
    slider.wait_for(timeout=STARTUP_TIMEOUT_MS)
    page.get_by_role("button", name="Record actions", exact=True).click()
    slider.focus()
    page.keyboard.press("ArrowRight")
    expect(page.locator(".fl-ui-recording")).to_contain_text("1")

    # The actions are only in memory, and Save is disabled while recording:
    # the reload for a new build writes them to a file first.
    with page.expect_navigation(timeout=NAVIGATION_TIMEOUT_MS):
        with page.expect_download(timeout=NAVIGATION_TIMEOUT_MS) as download:
            _build(page, type="status", status="success", message="Done")
    name = download.value.suggested_filename
    assert name.startswith("ui-recording-") and name.endswith(".json"), name


def test_hot_reload_keeps_controls_log_mode_and_terminal(
    fresh_page: Page, mock_server_url: str
) -> None:
    page = fresh_page
    page.add_init_script(_FAKE_EVENT_SOURCE)
    _serve_controls(page, mock_server_url)
    urls: list[str] = []

    def shell(ws: WebSocketRoute) -> None:
        urls.append(ws.url)
        ws.send('{"reattach": "token-1"}')
        ws.send(b"prompt$ ")

    page.route_web_socket("**/terminal/ws**", shell)
    brightness = page.get_by_role("slider", name="Brightness")
    palette = page.get_by_label("Palette")
    output = page.locator(OUTPUT)
    docked = page.locator(".fl-drawer #terminal-container")

    page.goto(f"{mock_server_url}/?terminal=1")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    brightness.fill("77")
    palette.select_option("2")
    page.locator(HUD_BUTTON).click()
    page.click("#terminal-open")
    expect(docked).to_contain_text("prompt$")
    expect(output).to_contain_text('"1":77')

    # Saving the sketch: FastLED/cli rebuilds it and the page reloads.
    _build(page, type="status", status="compiling", message="Building...")
    with page.expect_navigation(timeout=NAVIGATION_TIMEOUT_MS):
        _build(page, type="status", status="success", message="Done")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )

    # The controls are where they were, and the new sketch has been told.
    expect(brightness).to_have_value("77")
    expect(palette).to_have_value("2")
    expect(output).to_contain_text('"1":77')
    expect(page.get_by_role("button", name="Reset Brightness to 128")).to_be_visible()
    # So is the log mode, and the terminal: docked, on the same shell session.
    assert _stored_log_mode(page) == "hud"
    expect(page.locator(HUD)).to_be_visible()
    expect(docked).to_contain_text("prompt$")
    assert len(urls) == 2
    assert "reattach" not in urls[0]
    assert urls[1].endswith("reattach=token-1")
    # This cli printed a plain link: no per-run token is sent.
    assert "token=" not in urls[0]

    # A link with a per-run token: the token goes to the shell's address, and
    # out of the page's, while a share link in the same fragment still applies.
    page.evaluate(
        """() => {
            const ui = btoa(JSON.stringify({ Brightness: 33 }));
            location.hash = `fastled-terminal=run-7&ui=${ui}`;
        }"""
    )
    page.wait_for_function("() => !location.hash.includes('fastled-terminal')")
    expect(brightness).to_have_value("33")
    page.evaluate(
        "() => history.replaceState(null, '', location.pathname + location.search)"
    )
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(docked).to_contain_text("prompt$")
    assert len(urls) == 3
    assert "token=run-7" in urls[2]
    expect(brightness).to_have_value("33")
    assert page.evaluate("() => sessionStorage.getItem('fastled.terminal.run')") == (
        "run-7"
    )

    # A control put back to its default stays there after the next reload.
    page.get_by_role("button", name="Reset Brightness to 128").click()
    expect(brightness).to_have_value("128")
    page.wait_for_timeout(400)
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(brightness).to_have_value("128")
    expect(palette).to_have_value("2")

    # A page that FastLED/cli does not serve starts from the sketch's defaults.
    page.goto(f"{mock_server_url}/")
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    palette.select_option("1")
    page.wait_for_timeout(400)
    page.reload()
    page.wait_for_selector(
        "#ui-controls input[type='range']", timeout=STARTUP_TIMEOUT_MS
    )
    expect(palette).to_have_value("0")
    expect(page.locator(".fl-drawer")).to_have_count(0)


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
