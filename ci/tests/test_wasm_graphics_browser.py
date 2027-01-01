"""Pixel regressions for the production WASM viewer using real Chromium WebGL."""

import math
import os
from collections.abc import Iterator
from pathlib import Path
from typing import cast
from urllib.parse import urlparse

import pytest
from playwright.sync_api import Page, Route, sync_playwright
from running_process import RunningProcess

from ci.esbuild_frontend import ensure_frontend_dependencies, install_esbuild


COMPILER = Path(__file__).resolve().parents[2] / "src/platforms/wasm/compiler"
pytestmark = pytest.mark.slow


def _pretranspile_compiler_ts(esbuild_bin: Path) -> dict[str, str]:
    """Transpile compiler TypeScript modules before launching Playwright.

    Running a child process inside Playwright's synchronous route handler can
    deadlock its greenlet event loop, so transpile eagerly into memory once.
    """
    transpiled: dict[str, str] = {}
    for rel_dir in ("modules/graphics", "src/engine"):
        base = COMPILER / rel_dir
        if not base.is_dir():
            continue
        for file_path in sorted(base.rglob("*.ts")):
            rel_key = file_path.relative_to(COMPILER).as_posix()
            result = RunningProcess.run(
                [
                    str(esbuild_bin),
                    str(file_path),
                    "--format=esm",
                    "--target=es2022",
                ],
                capture_output=True,
                text=True,
                encoding="utf-8",
                errors="replace",
                check=True,
            )
            transpiled[rel_key] = cast(
                str,
                result.stdout,  # pyright: ignore[reportAny] -- RunningProcess stub types stdout as Any
            )
    return transpiled


@pytest.fixture(scope="module")
def graphics_page() -> Iterator[Page]:
    ensure_frontend_dependencies()
    esbuild_bin = install_esbuild()
    transpiled_ts = _pretranspile_compiler_ts(esbuild_bin)
    with sync_playwright() as playwright:
        browser = playwright.chromium.launch(
            args=["--use-angle=swiftshader", "--enable-unsafe-swiftshader"],
            # Headless SwiftShader needs no display server, and fails if one is unusable.
            env={
                key: value
                for key, value in os.environ.items()
                if key not in ("DISPLAY", "WAYLAND_DISPLAY")
            },
        )
        page = browser.new_page()

        def serve_source(route: Route) -> None:
            path = urlparse(route.request.url).path.lstrip("/")
            if not path:
                route.fulfill(
                    content_type="text/html",
                    body="""<script type="importmap">{"imports": {
                        "@fastled/gfx/core": "/node_modules/@fastled/gfx/dist/core.js",
                        "three": "/node_modules/three/build/three.module.js"
                    }}</script><canvas id='canvas'></canvas>""",
                )
            else:
                body = transpiled_ts.get(path)
                if body is None:
                    body = (COMPILER / path).read_text(encoding="utf-8")
                route.fulfill(
                    content_type="text/javascript",
                    body=body,
                )

        page.route("http://wasm.test/**", serve_source)
        page.goto("http://wasm.test/")
        page.evaluate("""async () => {
            const { GraphicsManager2D } = await import('/src/engine/graphics2d.ts');
            globalThis.GraphicsManager2D = GraphicsManager2D;
        }""")
        yield page
        browser.close()


@pytest.mark.parametrize("diameter", [None, -1, 0, 0.1, 1, 3])
@pytest.mark.parametrize("offscreen", [False, True])
def test_diameter_renders_led(
    graphics_page: Page, diameter: float | None, offscreen: bool
) -> None:
    result = graphics_page.evaluate(
        """({diameter, offscreen}) => {
        const canvas = offscreen ? new OffscreenCanvas(3, 3) : document.createElement('canvas');
        const manager = new GraphicsManager2D(canvas);
        const strip = {map: {x: [1, 0, 2], y: [1, 0, 2]}};
        if (diameter !== null) strip.diameter = diameter;
        manager.updateScreenMap({0: {strips: {0: strip}}});
        manager.updateCanvas([{strip_id: 0, pixel_data: [255,0,0]}]);
        const gl = manager.gl;
        const pixel = new Uint8Array(4);
        gl.readPixels(Math.floor(canvas.width / 2), Math.floor(canvas.height / 2),
                      1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
        const lit = manager.texData.filter((value, index) => index % 4 === 0 && value === 255).length;
        const result = {pixel: Array.from(pixel), lit, error: gl.getError()};
        gl.getExtension('WEBGL_lose_context').loseContext();
        return result;
    }""",
        {"diameter": diameter, "offscreen": offscreen},
    )
    assert result["error"] == 0
    assert result["pixel"] == [255, 0, 0, 255]
    assert result["lit"] == (9 if diameter == 3 else 1)


def test_tile_led_layout_matches_what_is_drawn(graphics_page: Page) -> None:
    """The layout a renderer reports puts each LED on the pixel that shows its colour."""
    result = cast(
        dict[str, object],
        graphics_page.evaluate(
            """() => {
        const canvas = document.createElement('canvas');
        const manager = new GraphicsManager2D(canvas);
        const before = manager.getLedLayout();
        // Two strips, not a square, with a y axis that is easy to get upside down.
        manager.updateScreenMap({
          0: {strips: {0: {map: {x: [0, 1, 2, 3], y: [0, 0, 1, 2]}}}},
          7: {strips: {7: {map: {x: [5, 5], y: [0, 2]}}}},
        });
        const colours = [[255,0,0],[0,255,0],[0,0,255],[255,255,0],[0,255,255],[255,0,255]];
        manager.updateCanvas([
          {strip_id: 0, pixel_data: colours.slice(0, 4).flat()},
          {strip_id: 7, pixel_data: colours.slice(4).flat()},
        ]);
        const layout = manager.getLedLayout();
        const gl = manager.gl;
        const seen = [];
        for (let i = 0; i < layout.u.length; i++) {
          const pixel = new Uint8Array(4);
          gl.readPixels(Math.floor(layout.u[i] * canvas.width),
                        Math.floor((1 - layout.v[i]) * canvas.height),
                        1, 1, gl.RGBA, gl.UNSIGNED_BYTE, pixel);
          seen.push(Array.from(pixel.slice(0, 3)));
        }
        const out = {
          before, seen, colours,
          aspect: layout.aspect, canvasAspect: canvas.width / canvas.height,
          strips: layout.strips,
          xy: [Array.from(layout.x), Array.from(layout.y)],
        };
        gl.getExtension('WEBGL_lose_context').loseContext();
        return out;
    }"""
        ),
    )
    assert result["before"] is None
    assert result["seen"] == result["colours"]
    assert result["aspect"] == result["canvasAspect"] == 2
    assert result["strips"] == [
        {"id": 0, "offset": 0, "count": 4},
        {"id": 7, "offset": 4, "count": 2},
    ]
    assert result["xy"] == [[0, 1, 2, 3, 5, 5], [0, 0, 1, 2, 0, 2]]


def test_control_preset_helpers(graphics_page: Page) -> None:
    result = cast(
        dict[str, object],
        graphics_page.evaluate(
            """async () => {
        const m = await import('/src/engine/controlPresets.ts');
        const elements = [
          {id: 1, name: 'Speed', type: 'slider', value: 5, min: 0, max: 10, group: 'A'},
          {id: 2, name: 'Speed', type: 'slider', value: 5, min: 0, max: 10, group: 'B'},
          {id: 3, name: 'Mode', type: 'dropdown', value: 0, options: ['x', 'y']},
          {id: 4, name: 'Flip', type: 'checkbox', value: false},
          {id: 5, name: 'Count', type: 'number', value: 3, min: 1},
          {id: 6, name: 'Go', type: 'button'},
          {id: 7, name: 'Größe ✓', type: 'slider', value: 1, min: 0, max: 2},
        ];
        const out = {};
        out.keys = Array.from(m.controlKeys(elements).entries());
        // A key made from a group cannot take the name of another control.
        out.uniqueKeys = Array.from(m.controlKeys([
          {id: 1, name: 'Speed', group: 'Motor', type: 'slider', value: 1, min: 0, max: 2},
          {id: 2, name: 'Speed', group: 'Fan', type: 'slider', value: 1, min: 0, max: 2},
          {id: 3, name: 'Motor/Speed', type: 'slider', value: 1, min: 0, max: 2},
        ]).values());
        const current = {1: 7, 2: 5, 3: 1, 4: true, 5: 3, 7: 1.5};
        const defaults = {1: 5, 2: 5, 3: 0, 4: false, 5: 3, 7: 1};
        out.all = m.captureControlValues(elements, (id) => current[id]);
        out.changed = m.captureControlValues(elements, (id) => current[id], (id) => defaults[id]);
        const hash = m.encodeShareHash(out.changed);
        out.hashShape = /^ui=[A-Za-z0-9_-]+$/.test(hash);
        out.roundTrip = m.decodeShareHash('#' + hash);
        out.withOthers = m.decodeShareHash('#gfx=0&' + hash);
        out.junk = [m.decodeShareHash('#ui=!!!'), m.decodeShareHash('#terminal-open'), m.decodeShareHash(''),
                    m.decodeShareHash('#ui=' + btoa('[1,2]'))];
        // Values are checked against the control they land on.
        out.resolved = m.resolveControlValues(elements, {
          'A/Speed': 99, 'B/Speed': 'fast', Mode: 5, Flip: 1, Count: -4, Go: true, Missing: 1, 'Größe ✓': 0.25,
        }).map((r) => [r.id, r.value]);
        out.sameKey = m.presetStorageKey('Sketch', elements) === m.presetStorageKey('Sketch', [...elements].reverse());
        out.otherKey = m.presetStorageKey('Sketch', elements) !== m.presetStorageKey('Sketch', elements.slice(1));
        const key = m.presetStorageKey('Sketch', elements);
        out.saved = m.savePresets(key, {warm: out.all, bad: {x: 'no', y: 2}});
        localStorage.setItem(key + '-broken', '{not json');
        out.loaded = [m.loadPresets(key), m.loadPresets(key + '-broken'), m.loadPresets(key + '-none')];
        m.savePresets(key, {});
        out.removed = localStorage.getItem(key);
        return out;
    }"""
        ),
    )
    changed = {"A/Speed": 7, "Mode": 1, "Flip": True, "Größe ✓": 1.5}
    everything = {**changed, "B/Speed": 5, "Count": 3}
    assert result == {
        "uniqueKeys": ["Motor/Speed#1", "Fan/Speed", "Motor/Speed"],
        "keys": [
            ["1", "A/Speed"],
            ["2", "B/Speed"],
            ["3", "Mode"],
            ["4", "Flip"],
            ["5", "Count"],
            ["7", "Größe ✓"],
        ],
        "all": everything,
        "changed": changed,
        "hashShape": True,
        "roundTrip": changed,
        "withOthers": changed,
        "junk": [None, None, None, None],
        "resolved": [[1, 10], [5, 1], [7, 0.25]],
        "sameKey": True,
        "otherKey": True,
        "saved": True,
        "loaded": [{"warm": everything, "bad": {"y": 2}}, {}, {}],
        "removed": None,
    }


def test_viewport_and_inspector_math(graphics_page: Page) -> None:
    result = cast(
        dict[str, object],
        graphics_page.evaluate(
            """async () => {
        const m = await import('/src/engine/ledLayout.ts');
        const round = (view) => [view.zoom, Math.round(view.panX), Math.round(view.panY)];
        const out = {};
        // Zooming about a point keeps that point of the picture under the cursor.
        const zoomed = m.zoomAbout(m.IDENTITY_VIEW, 2, 300, 100, 400, 400);
        out.zoomed = round(zoomed);
        out.anchor = [(300 - zoomed.panX) / zoomed.zoom, (100 - zoomed.panY) / zoomed.zoom];
        out.max = m.zoomAbout(zoomed, 1000, 200, 200, 400, 400).zoom;
        // Zoomed out, the picture is centred whatever the cursor asked for.
        out.min = round(m.zoomAbout(m.IDENTITY_VIEW, 0.001, 10, 390, 400, 400));
        out.snap = m.zoomAbout(m.IDENTITY_VIEW, 1.02, 50, 50, 400, 400).zoom;
        // A pan cannot pull the picture's edge inside the frame.
        out.clamped = round(m.clampView({zoom: 2, panX: 500, panY: -9000}, 400, 300));
        out.junk = round(m.clampView({zoom: NaN, panX: NaN, panY: Infinity}, 400, 300));
        out.contain = [
          m.containRect({left: 10, top: 20, width: 400, height: 200}, 1),
          m.containRect({left: 0, top: 0, width: 200, height: 400}, 2),
        ];

        const strips = m.collectLayoutStrips({
          3: {strips: {3: {map: {x: [0, 10], y: [0, 0]}}}},
          4: {x: [0, 10, 10], y: [10, 10, 5]},
          9: {strips: {9: {shapes: []}}},
        });
        const layout = m.buildLedLayout(strips, 2, (x, y) => [x / 10, y / 10]);
        out.strips = layout.strips;
        out.empty = m.buildLedLayout([], 1, () => [0, 0]);
        // Distances are in units of the height: u spans twice as far as v.
        out.nearest = [
          m.findNearestLed(layout, 0.98, 0.02, 0.1),
          m.findNearestLed(layout, 0.93, 0.6, 0.2),
          m.findNearestLed(layout, 0.5, 0.5, 0.2),
        ];
        out.located = [m.locateLed(layout, 1), m.locateLed(layout, 4), m.locateLed(layout, 5)];
        out.hex = m.rgbToHex([255, 8, 0]);

        const probe = new m.PixelProbe();
        const frame = [{strip_id: 3, pixel_data: new Uint8Array([1, 2, 3, 4, 5, 6])}];
        probe.retain(frame);
        out.idle = probe.read(3, 0);
        probe.setEnabled(true);
        probe.retain(frame);
        out.read = [probe.read(3, 1), probe.read(3, 2), probe.read(8, 0), probe.read(3, -1)];
        probe.setEnabled(false);
        out.released = probe.read(3, 1);
        return out;
    }"""
        ),
    )
    assert result == {
        "zoomed": [2, -300, -100],
        "anchor": [300, 100],
        "max": 8,
        "min": [0.5, 100, 100],
        "snap": 1,
        "clamped": [2, 0, -300],
        "junk": [1, 0, 0],
        "contain": [
            {"left": 110, "top": 20, "width": 200, "height": 200},
            {"left": 0, "top": 150, "width": 200, "height": 100},
        ],
        "strips": [
            {"id": 3, "offset": 0, "count": 2},
            {"id": 4, "offset": 2, "count": 3},
        ],
        "empty": None,
        "nearest": [1, 4, -1],
        "located": [
            {"stripId": 3, "index": 1},
            {"stripId": 4, "index": 2},
            None,
        ],
        "hex": "#FF0800",
        "idle": None,
        "read": [[4, 5, 6], None, None, None],
        "released": None,
    }


@pytest.mark.parametrize("offscreen", [False, True])
def test_strips_share_coordinates(graphics_page: Page, offscreen: bool) -> None:
    result = cast(
        list[dict[str, object]],
        graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
            """(offscreen) => {
        const canvas = offscreen ? new OffscreenCanvas(1, 1) : document.createElement('canvas');
        const manager = new GraphicsManager2D(canvas);
        const positive = Array.from({length: 256}, (_, i) => i);
        const negative = positive.map(i => -i);
        const frames = [
            {strip_id: 0, pixel_data: positive.flatMap(() => [0, 0, 255])},
            {strip_id: 1, pixel_data: negative.flatMap(() => [255, 0, 0])}
        ];
        const results = [];
        // Repeat with a translated layout to exercise bounds invalidation.
        for (const origin of [0, -300]) {
            manager.updateScreenMap({
                0: {strips: {0: {diameter: 1, map: {
                    x: positive.map(x => x + origin), y: positive.map(y => y + origin)}}}},
                1: {strips: {1: {diameter: 1, map: {
                    x: negative.map(x => x + origin), y: negative.map(y => y + origin)}}}}
            });
            manager.updateCanvas(frames);
            const gl = manager.gl;
            const pixel = new Uint8Array(4);
            gl.readPixels(canvas.width - 1, canvas.height - 1, 1, 1,
                          gl.RGBA, gl.UNSIGNED_BYTE, pixel);
            results.push({width: manager.gridWidth, height: manager.gridHeight,
                red: manager.texData.filter((v, i) => i % 4 === 0 && v === 255).length,
                blue: manager.texData.filter((v, i) => i % 4 === 2 && v === 255).length,
                corner: Array.from(pixel), error: gl.getError()});
        }
        manager.gl.getExtension('WEBGL_lose_context').loseContext();
        return results;
    }""",
            offscreen,
        ),
    )
    for frame in result:
        assert frame == {
            "width": 511,
            "height": 511,
            "red": 256,
            "blue": 255,
            "corner": [0, 0, 255, 255],
            "error": 0,
        }


@pytest.mark.parametrize("offscreen", [False, True])
@pytest.mark.parametrize("diameter", [-1, 1])
@pytest.mark.parametrize("dimensions", [(3, 48), (48, 3)])
def test_default_renderer_fits_extreme_aspect_ratio(
    graphics_page: Page, offscreen: bool, diameter: float, dimensions: tuple[int, int]
) -> None:
    result = graphics_page.evaluate(
        """async ({offscreen, diameter, dimensions: [width, height]}) => {
        const { GraphicsManagerGfx } = await import('/modules/graphics/graphics_manager_gfx.ts');
        const canvas = offscreen ? new OffscreenCanvas(1, 1) : document.createElement('canvas');
        const manager = new GraphicsManagerGfx({canvas});
        const x = [], y = [];
        for (let row = 0; row < height; row++) {
            for (let col = 0; col < width; col++) { x.push(col); y.push(row); }
        }
        manager.updateScreenMap({0: {strips: {0: {map: {x, y}, diameter}}}});
        manager.updateCanvas([{strip_id: 0, pixel_data: x.flatMap(() => [255, 0, 0])}]);
        const gl = canvas.getContext('webgl2');
        const result = await new Promise((resolve, reject) => {
            let request;
            const timeout = setTimeout(() => {
                cancelAnimationFrame(request);
                manager.dispose();
                gl.getExtension('WEBGL_lose_context').loseContext();
                reject(new Error('Default renderer produced no frame within 5 seconds'));
            }, 5000);
            function sample() {
                if (manager.core.getStats().framesRendered === 0) {
                    request = requestAnimationFrame(sample);
                    return;
                }
                const pixels = new Uint8Array(gl.drawingBufferWidth * gl.drawingBufferHeight * 4);
                gl.readPixels(0, 0, gl.drawingBufferWidth, gl.drawingBufferHeight,
                              gl.RGBA, gl.UNSIGNED_BYTE, pixels);
                let lit = 0;
                for (let i = 0; i < pixels.length; i += 4) { if (pixels[i] > 100) lit++; }
                clearTimeout(timeout);
                resolve({width: canvas.width, height: canvas.height,
                    bufferWidth: gl.drawingBufferWidth, bufferHeight: gl.drawingBufferHeight,
                    maxTexture: gl.getParameter(gl.MAX_TEXTURE_SIZE),
                    maxRenderbuffer: gl.getParameter(gl.MAX_RENDERBUFFER_SIZE),
                    viewport: Array.from(gl.getParameter(gl.MAX_VIEWPORT_DIMS)),
                    lit, error: gl.getError()});
            }
            request = requestAnimationFrame(sample);
        });
        manager.dispose();
        gl.getExtension('WEBGL_lose_context').loseContext();
        return result;
    }""",
        {"offscreen": offscreen, "diameter": diameter, "dimensions": dimensions},
    )
    assert result["error"] == 0
    assert result["lit"] > 0
    assert result["width"] == result["bufferWidth"]
    assert result["height"] == result["bufferHeight"]
    assert result["width"] <= min(
        result["maxTexture"], result["maxRenderbuffer"], result["viewport"][0]
    )
    assert result["height"] <= min(
        result["maxTexture"], result["maxRenderbuffer"], result["viewport"][1]
    )


@pytest.mark.parametrize("led_count", [257, 1025, 4097])
def test_long_strip_keeps_every_led_distinct(
    graphics_page: Page, led_count: int
) -> None:
    result: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """(count) => {
        const canvas = new OffscreenCanvas(1, 1);
        const manager = new GraphicsManager2D(canvas);
        const x = Array.from({length: count}, (_, i) => i);
        // Encode each LED's index in its color so merged texels are countable.
        const color = i => [1 + (i & 127), 1 + (i >> 7), 200];
        manager.updateScreenMap({0: {strips: {0: {map: {x, y: x.map(() => 0)}}}}});
        manager.updateCanvas([{strip_id: 0, pixel_data: x.flatMap(color)}]);
        const gl = manager.gl;
        const row = new Uint8Array(canvas.width * 4);
        gl.readPixels(0, 0, canvas.width, 1, gl.RGBA, gl.UNSIGNED_BYTE, row);
        const seen = new Set();
        for (let i = 0; i < row.length; i += 4) seen.add(row[i] | (row[i + 1] << 8));
        const result = {grid: [manager.gridWidth, manager.gridHeight],
            seen: seen.size, error: gl.getError()};
        gl.getExtension('WEBGL_lose_context').loseContext();
        return result;
    }""",
        led_count,
    )
    assert result == {"grid": [led_count, 1], "seen": led_count, "error": 0}


def test_gfx_screenmap_rebuilds_only_on_layout_change(graphics_page: Page) -> None:
    calls: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
        const { GraphicsManagerGfx } = await import('/modules/graphics/graphics_manager_gfx.ts');
        const manager = new GraphicsManagerGfx({canvas: new OffscreenCanvas(1, 1)});
        const layout = (y, group = '0', strip = '0') =>
            ({[group]: {strips: {[strip]: {map: {x: [0, 1, 2], y}, diameter: 1}}}});
        const frame = (map) => {
            const data = [{strip_id: 0, pixel_data: [255,0,0, 0,255,0, 0,0,255]}];
            data.screenMap = map;
            manager.updateCanvas(data);
        };
        const first = layout([0, 0, 0]);
        frame(first);
        const gl = manager.core;
        const applied = [];
        const original = gl.setScreenmap.bind(gl);
        gl.setScreenmap = (map) => { applied.push(JSON.stringify(map)); original(map); };
        const counts = [];
        const step = (map) => { frame(map); counts.push(applied.length); };
        step(first);                       // same object
        step(layout([0, 0, 0]));           // equal copy
        step(layout([0, 1, 0]));           // interior coordinate only
        step(layout([0, 1, 0], '0', '7')); // nested strip whose id is not the group id
        step(layout([0, 2, 0], '0', '7')); // its interior coordinate
        manager.dispose();
        return counts;
    }"""
    )
    assert calls == [0, 0, 1, 2, 3]


def test_engine_store_state_transitions(graphics_page: Page) -> None:
    """#5731: store round-trips, and per-control updates that skip React."""
    result: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
        const { FastLEDEngineStore } = await import('/src/engine/store.ts');
        const store = new FastLEDEngineStore();
        let notifications = 0;
        const unsubscribe = store.subscribe(() => { notifications += 1; });
        const counted = (fn) => { const before = notifications; fn(); return notifications - before; };
        const slider = (value) => ({id: 1, name: 'Speed', type: 'slider', value, min: 0, max: 9, step: 1});
        const out = {};
        out.status = counted(() => store.setStatus('ready'));
        out.running = counted(() => { store.setRunning(true); store.setRunning(true); });
        store.addUiElements([slider(3), {id: 2, name: 'My Sketch', type: 'title', text: 'My Sketch'}]);
        out.schema = [store.getSnapshot().title, store.getSnapshot().uiElements.length, store.getUiValue(1)];
        let valueCalls = 0;
        store.subscribeUiValue(1, () => { valueCalls += 1; });
        out.dragNotifiesReact = counted(() => { for (let i = 0; i < 60; i++) store.setUiValue(1, i); });
        out.valueCalls = valueCalls;
        store.addUiElements([slider(3)]);       // C++ re-announces an unchanged value
        out.keepsUserValue = store.getUiValue(1);
        store.addUiElements([slider(7)]);       // C++ really changes it
        out.takesSketchValue = store.getUiValue(1);
        // #5772: log lines have their own subscription, one notification per flush.
        let consoleCalls = 0;
        store.subscribeConsole(() => { consoleCalls += 1; });
        out.logNotifiesReact = counted(() => {
          for (let i = 0; i < 2500; i++) store.appendConsole('serial', 'log', `line ${i}`);
          store.appendConsole('debug', 'warn', 'engine');
          store.flushConsole();
        });
        out.consoleCalls = consoleCalls;
        const log = store.getConsoleSnapshot();
        out.ring = [log.entries.length, log.entries.at(-2).text, log.serialCount, log.warnCount, log.unreadWarn];
        // An engine error on every frame cannot push sketch output out of the log.
        for (let i = 0; i < 1200; i++) {
          store.appendConsole('debug', 'error', `engine ${i}`);
          if (i % 100 === 99) store.flushConsole();
        }
        const flooded = store.getConsoleSnapshot();
        out.quota = [flooded.serialCount, flooded.entries.length - flooded.serialCount, flooded.entries[0].text];
        // A repeated line raises a count: within one frame, and across frames.
        store.clearConsole();
        for (let i = 0; i < 3; i++) store.appendConsole('serial', 'log', 'tick');
        store.flushConsole();
        const firstTick = store.getConsoleSnapshot().entries[0];
        for (let i = 0; i < 2; i++) store.appendConsole('serial', 'log', 'tick');
        store.appendConsole('serial', 'error', 'tick');
        store.flushConsole();
        const ticks = store.getConsoleSnapshot().entries;
        out.coalesced = ticks.map((e) => [e.level, e.count, e.id === firstTick.id]);
        out.committedEntryIsImmutable = firstTick.count;
        // Unread warnings and errors accumulate only while no log view shows.
        out.unread = [store.getConsoleSnapshot().unreadError];
        store.setLogView({ mode: 'dock' });
        store.appendConsole('serial', 'error', 'seen');
        store.flushConsole();
        out.unread.push(store.getConsoleSnapshot().unreadError);
        out.perfNotifiesReact = counted(() => store.setPerf({ fps: 60, renderFps: 60, frameTimeMs: 1, frameCount: 1 }));
        store.setLogView({ mode: 'hidden', dockHeight: 5, hudOpacity: 7 });
        out.clamped = [store.getLogView().dockHeight, store.getLogView().hudOpacity];
        unsubscribe();
        out.afterUnsubscribe = counted(() => store.setStatus('error', 'x'));
        return out;
    }"""
    )
    assert result == {
        "status": 1,
        "running": 1,
        "schema": ["My Sketch", 1, 3],
        "dragNotifiesReact": 0,
        "valueCalls": 60,
        "keepsUserValue": 59,
        "takesSketchValue": 7,
        "logNotifiesReact": 0,
        "consoleCalls": 1,
        "ring": [2001, "line 2499", 2000, 1, 1],
        "quota": [2000, 500, "line 500"],
        "coalesced": [["log", 5, True], ["error", 1, False]],
        "committedEntryIsImmutable": 3,
        "unread": [1, 0],
        "perfNotifiesReact": 0,
        "clamped": [120, 0.95],
        "afterUnsubscribe": 0,
    }


def test_log_ansi_and_format_helpers(graphics_page: Page) -> None:
    """#5772: SGR colours become spans, other escapes vanish, search and export are plain text."""
    result: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        r"""async () => {
        const { parseAnsi, stripAnsi } = await import('/src/engine/ansi.ts');
        const fmt = await import('/src/engine/logFormat.ts');
        const E = '\u001b';
        const out = {};
        out.plain = parseAnsi('no escapes');
        out.sgr = parseAnsi(`${E}[1;31mERR${E}[0m ok ${E}[38;5;46mgreen${E}[39m ${E}[48;2;1;2;3mbg`);
        out.stripped = stripAnsi(`${E}[2J${E}[H${E}]0;title\u0007a${E}[32mb${E}[0m${E}(B${E}=<img src=x>`);
        const entry = (id, channel, level, plain, count = 1) =>
          ({ id, channel, level, text: plain, plain, timestamp: 1500 + id, count });
        const entries = [
          entry(1, 'serial', 'log', 'Hello World'),
          entry(2, 'serial', 'error', 'boom [x]', 3),
          entry(3, 'debug', 'warn', 'engine note'),
        ];
        const ids = (filter, query, regex) =>
          fmt.filterLogEntries(entries, filter, fmt.buildLogMatcher(query, regex)).map((e) => e.id);
        out.filters = {
          all: ids('all', '', false), serial: ids('serial', '', false), warn: ids('warn', '', false),
          error: ids('error', '', false), engine: ids('engine', '', false),
          text: ids('all', 'hello', false), regex: ids('all', '^b.*\\]$', true),
          literalBracket: ids('all', '[x', false), badRegex: ids('all', '[x', true),
        };
        out.badRegexReported = fmt.buildLogMatcher('[x', true).error !== null;
        // A pattern that backtracks exponentially is refused, not run on the UI thread.
        const slow = fmt.buildLogMatcher('(a+)+$', true);
        const t0 = performance.now();
        out.slowRegex = [slow.error !== null, slow.test('a'.repeat(40) + '!'), performance.now() - t0 < 200];
        // ^ and $ mean the whole line, however long it is.
        const long = 'a'.repeat(5000);
        out.longLines = [
          fmt.buildLogMatcher('^a{5000}$', true).test(long + '!'),
          fmt.buildLogMatcher('END$', true).test(long + 'END'),
        ];
        out.sameArrayWhenUnfiltered = fmt.filterLogEntries(entries, 'all', fmt.buildLogMatcher('', false)) === entries;
        out.text = fmt.formatLogText(entries, 'relative', 1000);
        out.file = fmt.logFileName('Flow Ring / v2', new Date(2026, 0, 2, 3, 4, 5));
        return out;
    }"""
    )
    assert result == {
        "plain": [{"text": "no escapes"}],
        "sgr": [
            {"text": "ERR", "bold": True, "fg": "#f87171"},
            {"text": " ok "},
            {"text": "green", "fg": "rgb(0, 255, 0)"},
            {"text": " "},
            {"text": "bg", "bg": "rgb(1, 2, 3)"},
        ],
        "stripped": "ab<img src=x>",
        "filters": {
            "all": [1, 2, 3],
            "serial": [1, 2],
            "warn": [3],
            "error": [2],
            "engine": [3],
            "text": [1],
            "regex": [2],
            "literalBracket": [2],
            "badRegex": [2],
        },
        "badRegexReported": True,
        "slowRegex": [True, False, True],
        "longLines": [False, True],
        "sameArrayWhenUnfiltered": True,
        "text": "+0.501s Hello World\n+0.502s [error] boom [x] (x3)\n+0.503s [engine] [warn] engine note",
        "file": "Flow-Ring-v2-20260102-030405.log",
    }


def test_failed_microphone_setup_releases_the_device(graphics_page: Page) -> None:
    result: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
        const { FastLEDAudioEngine } = await import('/src/engine/audioEngine.ts');
        const { engineStore } = await import('/src/engine/store.ts');
        const stopped = [];
        const track = {stop: () => stopped.push('track')};
        Object.defineProperty(navigator, 'mediaDevices', {configurable: true,
            value: {getUserMedia: async () => ({getTracks: () => [track]})}});
        // A stream that is not a real MediaStream makes source creation throw.
        const engine = new FastLEDAudioEngine(() => {});
        Object.defineProperty(engine, 'audioContext', {writable: true, value: {
            state: 'running', close: async () => {},
            createMediaStreamSource: () => { throw new Error('no source'); }}});
        await engine.startMicrophone();
        const { source, error } = engineStore.getSnapshot().audio;
        return {stopped, source, error};
    }"""
    )
    assert result == {
        "stopped": ["track"],
        "source": "none",
        "error": "Microphone unavailable: no source",
    }


def test_superseded_audio_setup_leaves_the_replacement_connected(
    graphics_page: Page,
) -> None:
    result: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
        const { FastLEDAudioEngine } = await import('/src/engine/audioEngine.ts');
        const { engineStore } = await import('/src/engine/store.ts');
        const loads = [];
        const sources = [];
        const track = {stop() {}};
        Object.defineProperty(navigator, 'mediaDevices', {configurable: true,
            value: {getUserMedia: async () => ({getTracks: () => [track]})}});
        const node = () => ({connected: false,
            connect() { this.connected = true; }, disconnect() { this.connected = false; }});
        const engine = new FastLEDAudioEngine(() => {});
        Object.defineProperty(engine, 'audioContext', {writable: true, value: {
            state: 'running', close: async () => {}, destination: {},
            audioWorklet: {addModule: () => new Promise((_, reject) => loads.push(reject))},
            createScriptProcessor: node,
            createMediaStreamSource: () => { const n = node(); sources.push(n); return n; }}});
        const settled = () => new Promise((r) => setTimeout(r, 20));
        const first = engine.startMicrophone(); await settled();
        const second = engine.startMicrophone(); await settled();
        loads[1](new Error('no worklet')); await second;
        loads[0](new Error('no worklet')); await first;
        return {connected: sources.map((s) => s.connected),
            source: engineStore.getSnapshot().audio.source};
    }"""
    )
    assert result == {"connected": [False, True], "source": "mic"}


@pytest.mark.parametrize("span", [2047, 2048, 5000, 2**40])
def test_sparse_layout_stays_within_texture_budget(
    graphics_page: Page, span: int
) -> None:
    result: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """(span) => {
        const manager = new GraphicsManager2D(new OffscreenCanvas(1, 1));
        manager.updateScreenMap({0: {strips: {0: {map: {x: [0, span], y: [0, span]}}}}});
        manager.updateCanvas([{strip_id: 0, pixel_data: [255, 0, 0, 0, 255, 0]}]);
        const last = (2047 * manager.texWidth + 2047) * 4;
        const result = {size: [manager.texWidth, manager.texHeight],
            corners: [manager.texData[0], manager.texData[last + 1]]};
        manager.gl.getExtension('WEBGL_lose_context').loseContext();
        return result;
    }""",
        span,
    )
    assert result == {"size": [2048, 2048], "corners": [255, 255]}


def test_stopped_audio_source_cannot_report_late(graphics_page: Page) -> None:
    result: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
        const { FastLEDAudioEngine } = await import('/src/engine/audioEngine.ts');
        const { engineStore } = await import('/src/engine/store.ts');
        let packets = 0;
        const engine = new FastLEDAudioEngine(() => { packets += 1; });
        const script = {connect() {}, disconnect() {}};
        const ctx = {currentTime: 0, destination: {}, createScriptProcessor: () => script,
            createMediaElementSource: () => ({connect() {}, disconnect() {}})};
        const play = HTMLMediaElement.prototype.play;
        HTMLMediaElement.prototype.play = async () => {};
        await engine.playElement(ctx, 'data:audio/wav,', 'old.wav', engine.opGen);
        let rejectPlay;
        HTMLMediaElement.prototype.play = () => new Promise((_, reject) => { rejectPlay = reject; });
        engine.toggleFilePlayback();
        HTMLMediaElement.prototype.play = play;
        const element = engine.audioElement;
        const loud = {inputBuffer: {getChannelData: () => new Float32Array(8).fill(0.5)},
            outputBuffer: {getChannelData: () => new Float32Array(8)}};
        script.onaudioprocess(loud);
        const live = packets;
        engine.stop();
        script.onaudioprocess(loud);
        element.dispatchEvent(new Event('play'));
        rejectPlay(new Error('stale'));
        await new Promise((resolve) => setTimeout(resolve, 0));
        const {playing, error} = engineStore.getSnapshot().audio;
        return {live, late: packets - live, playing, error};
    }"""
    )
    assert result == {"live": 1, "late": 0, "playing": False, "error": None}


def test_skipped_sketch_track_loads_once_the_player_is_free(
    graphics_page: Page,
) -> None:
    result: object = graphics_page.evaluate(  # pyright: ignore[reportAny] -- Playwright evaluate returns Any
        """async () => {
        const { FastLEDRuntime } = await import('/src/engine/runtime.ts');
        const runtime = new FastLEDRuntime();
        const loaded = [];
        const audio = {inUse: true, loadUrl: async (url) => { loaded.push(url); }};
        Object.defineProperty(runtime, 'audio', {value: audio});
        const elements = [{id: 1, name: 'a', type: 'audio', url: '/a.wav'}];
        runtime.autoLoadAudio(elements);
        const whileBusy = loaded.length;
        audio.inUse = false;
        runtime.autoLoadAudio(elements);
        runtime.autoLoadAudio(elements);
        return {whileBusy, loaded};
    }"""
    )
    assert result == {"whileBusy": 0, "loaded": ["/a.wav"]}


def test_regex_search_runs_in_a_worker_with_a_deadline(graphics_page: Page) -> None:
    result = cast(
        dict[str, object],
        graphics_page.evaluate(
            """async () => {
        const { RegexSearch } = await import('/src/engine/regexSearch.ts');
        const settled = (search, done, what) => new Promise((resolve, reject) => {
          const timer = setTimeout(() => reject(new Error('no verdict: ' + what + ' state=' + search.state)), 20000);
          const check = () => { if (done()) { clearTimeout(timer); resolve(); } };
          search.subscribe(check);
          check();
        });
        const lines = (...texts) => texts.map((plain) => ({ plain }));
        const out = {};
        out.invalid = RegexSearch.create('[x') === null;

        // An ordinary pattern: verdicts arrive, and the same text is asked once.
        let workers = 0;
        let posted = [];
        const counting = () => {
          workers += 1;
          const url = URL.createObjectURL(new Blob([`
            let p; onmessage = (e) => {
              if (typeof e.data.source === 'string') { p = new RegExp(e.data.source, 'i'); return; }
              postMessage({ seq: e.data.seq, hits: e.data.lines.map((l) => p.test(l)) });
            };`], { type: 'text/javascript' }));
          const w = new Worker(url);
          const post = w.postMessage.bind(w);
          w.postMessage = (m) => { if (m.lines) posted.push(m.lines.length); post(m); };
          return w;
        };
        const ok = RegexSearch.create('^set.p \\\\d+$', counting, 20000);
        out.before = ok.matches('Setup 12');
        ok.request(lines('Setup 12', 'setup', 'Setup 12', 'other'));
        await settled(ok, () => ok.getVersion() > 0, 'first');
        out.matches = [ok.matches('Setup 12'), ok.matches('setup'), ok.matches('other'), ok.matches('never asked')];
        ok.request(lines('Setup 12', 'setup', 'new line 7'));
        await settled(ok, () => ok.getVersion() > 1, 'second');
        out.posted = posted.slice();
        out.state = ok.state;
        // Disposed and used again, it starts a new worker and still answers.
        ok.dispose();
        ok.request(lines('SETUP 99'));
        await settled(ok, () => ok.matches('SETUP 99'), 'after dispose');
        out.workers = workers;
        ok.dispose();

        // The real worker, and a pattern that backtracks without end.
        const slow = RegexSearch.create('(a|a)*$', undefined, 400);
        const t0 = performance.now();
        slow.request(lines('fine', 'a'.repeat(40) + '!'));
        out.requestReturnedAtOnce = performance.now() - t0 < 100;
        await settled(slow, () => slow.state !== 'ready', 'slow');
        out.slow = [slow.state, slow.matches('fine')];
        const version = slow.getVersion();
        slow.request(lines('later'));
        out.slowStaysOff = slow.getVersion() === version;

        // A line that is no longer wanted (filtered out, or evicted) is not
        // waited for: it cannot make the pattern give up on the others.
        const drop = RegexSearch.create('(a|a)*$', undefined, 5000);
        drop.request(lines('a'.repeat(40) + '!'));
        drop.request(lines('sensor fault'));
        await settled(drop, () => drop.matches('sensor fault') || drop.state !== 'ready', 'drop');
        out.dropped = [drop.state, drop.matches('sensor fault')];
        drop.dispose();

        // The same when the batch also holds a line that is still wanted: it
        // is stopped, and the wanted line is matched without the other.
        const mixed = RegexSearch.create('(a|a)*$', undefined, 5000);
        const mixedStart = performance.now();
        mixed.request(lines('a'.repeat(40) + '!', 'sensor fault'));
        mixed.request(lines('sensor fault'));
        await settled(mixed, () => mixed.matches('sensor fault') || mixed.state !== 'ready', 'mixed');
        out.mixed = [mixed.state, mixed.matches('sensor fault'), performance.now() - mixedStart < 4000];
        // Only once per answered batch (a stream evicts a line from nearly
        // every batch). The next stale batch runs to its deadline, and is
        // then tried again without the unwanted line instead of giving up.
        const again = RegexSearch.create('(a|a)*$', undefined, 600);
        again.request(lines('b'.repeat(40) + '!', 'one', 'two'));
        again.request(lines('a'.repeat(40) + '!', 'one', 'two'));
        again.request(lines('one', 'two'));
        await settled(again, () => again.matches('two') || again.state !== 'ready', 'again');
        out.again = [again.state, again.matches('one'), again.matches('two')];
        again.dispose();
        mixed.dispose();
        // That second attempt is final and goes alone: a wanted line that is
        // itself the slow one ends the search, whatever else streams by.
        const stuck = RegexSearch.create('(a|a)*$', undefined, 500);
        const slowLine = 'a'.repeat(40) + '!';
        stuck.request(lines('x1', slowLine));
        stuck.request(lines('x2', slowLine));
        stuck.request(lines('x3', slowLine));
        const feeder = setInterval(() => {
          if (stuck.state === 'ready') stuck.request(lines('y' + Math.random(), slowLine));
        }, 100);
        const stuckStart = performance.now();
        await settled(stuck, () => stuck.state !== 'ready', 'stuck');
        clearInterval(feeder);
        out.stuck = [stuck.state, performance.now() - stuckStart < 4000];
        stuck.dispose();

        // A retry whose slow line stops being wanted is not final either:
        // the lines still wanted get their verdict without it.
        const late = RegexSearch.create('(a|a)*$', undefined, 600);
        const slowA = 'a'.repeat(40) + '!';
        const slowB = 'a'.repeat(41) + '!';
        late.request(lines('b'.repeat(40) + '!', 'one'));
        late.request(lines(slowA, slowB, 'one'));
        late.request(lines(slowB, 'one'));
        await new Promise((resolve) => setTimeout(resolve, 800));
        late.request(lines('one'));
        await settled(late, () => late.matches('one') || late.state !== 'ready', 'late');
        out.retryDropped = [late.state, late.matches('one')];
        late.dispose();

        // Lines queued behind a batch and then discarded are never sent, and
        // the batch itself is stopped: its one wanted line goes out again.
        posted = [];
        const many = RegexSearch.create('x', counting, 20000);
        const texts = Array.from({ length: 1200 }, (_, i) => 'line ' + i);
        many.request(lines(...texts));
        many.request(lines('line 0', 'kept x'));
        await settled(many, () => many.matches('kept x'), 'many');
        out.discarded = posted.slice();
        many.dispose();

        // A page that may not start workers.
        const none = RegexSearch.create('a', () => { throw new Error('blocked'); });
        none.request(lines('a'));
        out.unavailable = none.state;
        return out;
    }"""
        ),
    )
    assert result == {
        "invalid": True,
        "before": False,
        "matches": [True, False, False, False],
        "posted": [3, 1],
        "state": "ready",
        "workers": 2,
        "dropped": ["ready", True],
        "mixed": ["ready", True, True],
        "again": ["ready", True, True],
        "stuck": ["timedOut", True],
        "retryDropped": ["ready", True],
        "discarded": [500, 2],
        "requestReturnedAtOnce": True,
        "slow": ["timedOut", False],
        "slowStaysOff": True,
        "unavailable": "unavailable",
    }


def test_telemetry_and_recording_helpers(graphics_page: Page) -> None:
    result = cast(
        dict[str, object],
        graphics_page.evaluate(
            """async () => {
        const t = await import('/src/engine/telemetry.ts');
        const v = await import('/src/engine/videoRecorder.ts');
        const out = {};
        const history = new t.TelemetryHistory();
        const buf = new Float32Array(t.TELEMETRY_SAMPLES);
        out.empty = [history.length, history.read('fps', buf)];
        history.push(60, 2);
        history.push(30, 4);
        history.push(NaN, Infinity);
        out.three = [history.read('fps', buf), Array.from(buf.slice(0, 3)),
                     history.read('frameMs', buf), Array.from(buf.slice(0, 3))];
        for (let i = 0; i < 100; i += 1) history.push(i, i * 2);
        const count = history.read('fps', buf);
        // A full ring holds the newest 60, oldest first.
        out.full = [history.length, count, buf[0], buf[59], history.version];
        const short = new Float32Array(4);
        out.short = [history.read('fps', short), Array.from(short)];
        history.clear();
        out.cleared = [history.length, history.read('fps', buf)];

        const strip = (bytes) => ({strip_id: 0, pixel_data: new Uint8Array(bytes)});
        out.current = [
          t.estimateMilliamps([]),
          t.estimateMilliamps([strip([255, 255, 255])]),
          t.estimateMilliamps([strip([255, 0, 0]), strip([0, 0, 0, 0, 0, 255])]),
        ];
        out.currentText = [t.formatCurrent(0), t.formatCurrent(-3), t.formatCurrent(59.6),
                           t.formatCurrent(999.4), t.formatCurrent(1000), t.formatCurrent(12345)];
        out.elapsed = [t.formatElapsed(-5), t.formatElapsed(0), t.formatElapsed(14999), t.formatElapsed(61000),
                       t.formatElapsed(3599999), t.formatElapsed(3600000), t.formatElapsed(3725000)];

        // The sparkline puts the newest sample at the right edge and fits the tallest value.
        const canvas = document.createElement('canvas');
        canvas.width = 120; canvas.height = 40;
        const ctx = canvas.getContext('2d');
        const inked = () => {
          const d = ctx.getImageData(0, 0, 120, 40).data;
          let minX = 999, maxX = -1, n = 0;
          for (let i = 3; i < d.length; i += 4) {
            if (d[i] > 0) { const x = ((i - 3) / 4) % 120; minX = Math.min(minX, x); maxX = Math.max(maxX, x); n += 1; }
          }
          return [n > 0, minX, maxX];
        };
        t.drawSparkline(ctx, 120, 40, [{values: new Float32Array(60), count: 0, color: '#fff'}]);
        out.sparkEmpty = inked()[0];
        const few = new Float32Array(60); few.set([1, 5, 3]);
        t.drawSparkline(ctx, 120, 40, [{values: few, count: 3, color: '#fff'}]);
        const [any, minX, maxX] = inked();
        out.sparkFew = [any, minX > 100, maxX >= 116];
        const flat = new Float32Array(60);
        t.drawSparkline(ctx, 120, 40, [{values: flat, count: 60, color: '#fff'}]);
        out.sparkFlat = inked()[0];

        const webmOnly = (mime) => mime.startsWith('video/webm') && !mime.includes('av1');
        out.probed = v.probeVideoCodecs(webmOnly).map((c) => [c.mime, c.supported]);
        out.pick = [
          v.pickSupportedMimeType('video/webm;codecs=vp8', webmOnly),
          v.pickSupportedMimeType('video/mp4;codecs=avc1.42E01E', webmOnly),
          v.pickSupportedMimeType('video/mp4;codecs=avc1.42E01E', (m) => m === 'video/webm'),
          v.pickSupportedMimeType('video/webm', () => false),
          v.pickSupportedMimeType('', webmOnly),
        ];
        const base = {videoCodec: 'video/webm', audioCodec: 'opus'};
        out.presets = v.QUALITY_PRESETS.map((p) => [p.id, p.label, v.matchingQualityPreset({...base, ...p})?.id]);
        out.noPreset = v.matchingQualityPreset({...base, videoBitrate: 8, audioBitrate: 128, fps: 60});
        return out;
    }"""
        ),
    )
    assert result == {
        "empty": [0, 0],
        "three": [3, [60, 30, 0], 3, [2, 4, 0]],
        "full": [60, 60, 40, 99, 103],
        "short": [4, [96, 97, 98, 99]],
        "cleared": [0, 0],
        "current": [0, 60, 40],
        "currentText": ["0 mA", "0 mA", "60 mA", "999 mA", "1.00 A", "12.35 A"],
        "elapsed": ["00:00", "00:00", "00:14", "01:01", "59:59", "1:00:00", "1:02:05"],
        "sparkEmpty": False,
        "sparkFew": [True, True, True],
        "sparkFlat": True,
        "probed": [
            ["video/mp4;codecs=avc1.42E01E", False],
            ["video/webm;codecs=vp8", True],
            ["video/webm;codecs=vp9", True],
            ["video/webm", True],
            ["video/webm;codecs=av1", False],
        ],
        "pick": [
            "video/webm;codecs=vp8",
            "video/webm;codecs=vp9",
            "video/webm",
            "",
            "video/webm;codecs=vp9",
        ],
        "presets": [
            ["web-720p", "Web 720p", "web-720p"],
            ["high-1080p", "High 1080p", "high-1080p"],
            ["lossless-like", "Lossless-like", "lossless-like"],
        ],
        "noPreset": None,
    }


def test_build_stream_events_reduce_to_badge_and_diagnostics(
    graphics_page: Page,
) -> None:
    result = cast(
        dict[str, object],
        graphics_page.evaluate(
            """async () => {
        const b = await import('/src/engine/buildStream.ts');
        const s = await import('/src/engine/sessionState.ts');
        const out = {};
        out.parsed = [
          'src/a.cpp:12:5: error: no such thing',
          'C:\\\\proj\\\\a.cpp:7: warning: unused',
          '/x/y.h:3:1: fatal error: missing.h: No such file',
          '\\u001b[1ma.ino:1:2: \\u001b[35mnote: \\u001b[0mhere',
          'In file included from a.cpp:1:',
          'error: linker failed',
          '12:30:01 building: error: not a location',
        ].map((line) => {
          const d = b.parseDiagnostic(line);
          return d && [d.file, d.line, d.column, d.severity, d.message];
        });

        const feed = (state, events) => events.reduce(b.reduceBuildEvent, state);
        const status = (status, message) => ({ type: 'status', status, message });
        const log = (line) => ({ type: 'log', line, stream: 'stderr' });
        let st = b.INITIAL_BUILD_STATE;
        out.ignored = [null, 3, 'x', {}, { type: 'other' }, status('unknown', '')]
          .every((event) => b.reduceBuildEvent(st, event) === st);
        st = feed(st, [status('compiling', 'Building...'), log('one'), log('a.cpp:1:2: error: bad')]);
        out.compiling = [st.status, st.message, st.log.length, st.diagnostics.length];
        // A second `compiling` of the same build keeps what it has collected.
        st = feed(st, [status('compiling', 'Linking...')]);
        out.stillCompiling = [st.message, st.log.length];
        st = feed(st, [status('error', '')]);
        out.error = [st.status, st.message, st.errorDismissed];
        out.copy = b.formatBuildError(st);
        out.copyRaw = b.formatBuildError({ ...st, diagnostics: [] });
        const dismissed = { ...st, errorDismissed: true };
        const next = feed(dismissed, [status('compiling', '')]);
        out.next = [next.status, next.message, next.log.length, next.diagnostics.length, next.errorDismissed];
        const live = feed(next, [status('success', 'Done')]);
        out.live = [live.status, live.log.length];
        out.rebuilt = [status('success', ''), status('ready', ''), status('error', ''), status('compiling', ''), log('success'), null].map(b.isRebuilt);
        const linkFail = feed(b.INITIAL_BUILD_STATE, [status('compiling', ''), log('f.h:4: warning: unused'), log('wasm-ld: error: undefined symbol: loop'), status('error', 'Link failed')]);
        out.linkCopy = b.formatBuildError(linkFail);
        out.located = [b.hasLocatedError(linkFail), b.hasLocatedError(st)];
        out.ready = feed(next, [status('ready', '')]).status;

        let many = feed(b.INITIAL_BUILD_STATE, [status('compiling', '')]);
        for (let i = 0; i < b.BUILD_LOG_LIMIT + 50; i += 1) {
          many = b.reduceBuildEvent(many, log(`f.cpp:${i + 1}: error: e${i}`));
        }
        out.capped = [many.log.length, many.log[0], many.diagnostics.length];
        // The error a build failed on is kept when warnings have filled the list.
        let noisy = feed(b.INITIAL_BUILD_STATE, [status('compiling', '')]);
        for (let i = 0; i < b.BUILD_DIAGNOSTIC_LIMIT + 5; i += 1) {
          noisy = b.reduceBuildEvent(noisy, log(`f.cpp:${i + 1}: warning: w${i}`));
        }
        noisy = feed(noisy, [log('sketch.cpp:7:1: error: broken'), status('error', '')]);
        const lastDiagnostic = noisy.diagnostics[noisy.diagnostics.length - 1];
        out.errorKept = [noisy.diagnostics.length, lastDiagnostic.message, b.hasLocatedError(noisy),
          b.formatBuildError(noisy).includes('sketch.cpp:7:1: error: broken')];

        sessionStorage.clear();
        out.emptySession = s.loadSessionState();
        s.saveSessionState({ controls: { '/': { Speed: 3, On: true } }, panel: 'terminal' });
        s.saveSessionState({ terminalPlacement: 'dialog', terminalDialogOpen: true });
        out.session = s.loadSessionState();
        sessionStorage.setItem('fastled.session.v1', JSON.stringify({
          controls: { '/': { Speed: 'fast', Bad: null, Big: 1e999, Ok: 2 }, '/x': 5 },
          panel: 'nonsense', terminalPlacement: 7, terminalDialogOpen: 'yes',
        }));
        out.sanitized = s.loadSessionState();
        sessionStorage.setItem('fastled.session.v1', '{not json');
        out.corrupt = s.loadSessionState();
        sessionStorage.clear();
        return out;
      }"""
        ),
    )
    empty_session = {
        "controls": {},
        "panel": None,
        "terminalPlacement": "dock",
        "terminalDialogOpen": False,
    }
    assert result == {
        "parsed": [
            ["src/a.cpp", 12, 5, "error", "no such thing"],
            ["C:\\proj\\a.cpp", 7, None, "warning", "unused"],
            ["/x/y.h", 3, 1, "error", "missing.h: No such file"],
            ["a.ino", 1, 2, "note", "here"],
            None,
            None,
            None,
        ],
        "ignored": True,
        "compiling": ["compiling", "Building...", 2, 1],
        "stillCompiling": ["Linking...", 2],
        "error": ["error", "Compilation failed", False],
        "copy": "Compilation failed\na.cpp:1:2: error: bad",
        "copyRaw": "Compilation failed\none",
        "next": ["compiling", "Compiling…", 0, 0, False],
        "live": ["live", 0],
        "rebuilt": [True, True, False, False, False, False],
        "linkCopy": "Link failed\nf.h:4: warning: unused\nwasm-ld: error: undefined symbol: loop",
        "located": [False, True],
        "ready": "live",
        "capped": [400, "f.cpp:51: error: e50", 100],
        "errorKept": [100, "broken", True, True],
        "emptySession": empty_session,
        "session": {
            "controls": {"/": {"Speed": 3, "On": True}},
            "panel": "terminal",
            "terminalPlacement": "dialog",
            "terminalDialogOpen": True,
        },
        "sanitized": {**empty_session, "controls": {"/": {"Ok": 2}}},
        "corrupt": empty_session,
    }


def test_gfx_auto_diameter_fits_spacing(graphics_page: Page) -> None:
    result = cast(
        dict[str, object],
        graphics_page.evaluate(
            """async () => {
        const {
          computeAutoDiameterPx,
          resolveAutoDiameter,
          registerAutoDiameterPolicy,
        } = await import('/src/engine/autoDiameter.ts');
        const { GraphicsManagerGfx } = await import('/src/engine/graphicsGfx.ts');
        const ring = (n, r, diameter) => {
          const x = [];
          const y = [];
          for (let i = 0; i < n; i += 1) {
            const a = (Math.PI * 2 * i) / n;
            x.push(r + Math.cos(a) * r);
            y.push(r + Math.sin(a) * r);
          }
          const strip = { map: { x, y } };
          if (diameter !== undefined) strip.diameter = diameter;
          return { 0: { strips: { 0: strip } } };
        };
        const grid = (w, h) => {
          const x = [];
          const y = [];
          for (let row = 0; row < h; row += 1) {
            for (let col = 0; col < w; col += 1) {
              x.push(col);
              y.push(row);
            }
          }
          return { 0: { strips: { 0: { map: { x, y } } } } };
        };
        // Two parallel horizontal strips closer across Y (0.5) than along X (1.0)
        const parallelStrips = {
          0: { strips: { 0: { map: { x: Array.from({ length: 50 }, (_, i) => i), y: Array(50).fill(0) } } } },
          1: { strips: { 1: { map: { x: Array.from({ length: 50 }, (_, i) => i), y: Array(50).fill(0.5) } } } },
        };

        const denseRing300 = ring(300, 80, -1);
        const denseRingOverlapping = ring(300, 80, 1.9);
        const denseRingRealPackage = ring(300, 80, 0.5);
        const matrix16x16 = grid(16, 16);

        const resDenseAuto = resolveAutoDiameter(denseRing300, 800);
        const resDenseOverlap = resolveAutoDiameter(denseRingOverlapping, 800);
        const resDenseRealPkg = resolveAutoDiameter(denseRingRealPackage, 800);
        const resMatrix = resolveAutoDiameter(matrix16x16, 800);
        const dParallel = computeAutoDiameterPx(parallelStrips, 800);

        // Verify custom policy extensibility
        registerAutoDiameterPolicy({
          id: 'test-half-pitch',
          resolve: (m) => ({
            policyId: 'test-half-pitch',
            diameterPx: m.nearestNeighborPx * 0.5,
            reason: 'auto-touching-neighbor',
            warning: null,
            metrics: m,
          }),
        });
        const dCustomHalf = computeAutoDiameterPx(denseRing300, 800, 'test-half-pitch');

        // Verify web-view console.warn fires once per overlapping/auto layout (deduplicated)
        const warnings = [];
        const origWarn = console.warn;
        console.warn = (...args) => warnings.push(args.join(' '));
        let captureSize;
        let appliedDense = -1;
        let appliedMatrix = -1;
        try {
          const canvas = document.createElement('canvas');
          const mgr = new GraphicsManagerGfx({ canvas, paneSize: 800, autoBloom: true });
          mgr.updateScreenMap(denseRingOverlapping);
          mgr.updateCanvas([{ strip_id: 0, pixel_data: new Uint8Array(300 * 3) }]);
          mgr.updateCanvas([{ strip_id: 0, pixel_data: new Uint8Array(300 * 3) }]);
          captureSize = [canvas.width, canvas.height];
          appliedDense = mgr.core ? mgr.core.getDiameter() : -1;
          mgr.updateScreenMap(matrix16x16);
          appliedMatrix = mgr.core ? mgr.core.getDiameter() : -1;
          mgr.dispose();
        } finally {
          console.warn = origWarn;
        }

        return {
          dDenseAuto: resDenseAuto.diameterPx,
          reasonDenseAuto: resDenseAuto.reason,
          warnDenseAuto: resDenseAuto.warning,
          dDenseOverlap: resDenseOverlap.diameterPx,
          reasonDenseOverlap: resDenseOverlap.reason,
          warnDenseOverlap: resDenseOverlap.warning,
          dDenseRealPkg: resDenseRealPkg.diameterPx,
          reasonDenseRealPkg: resDenseRealPkg.reason,
          warnDenseRealPkg: resDenseRealPkg.warning,
          dMatrix: resMatrix.diameterPx,
          dParallel,
          dCustomHalf,
          captureSize,
          appliedDense,
          appliedMatrix,
          warningCount: warnings.length,
          warnings,
        };
      }"""
        ),
    )
    # 300-LED ring fitted in 800px pane (margin 0.95 -> R=380px -> chord = 2*380*sin(pi/300) = 7.9585px):
    # Exact 1.0x touching width with zero gap and zero overlap!
    expected_ring_300 = 2.0 * 380.0 * math.sin(math.pi / 300.0)
    assert float(result["dDenseAuto"]) == pytest.approx(expected_ring_300, rel=1e-3)
    assert result["reasonDenseAuto"] == "auto-touching-neighbor"
    assert "AutoDiameter:touching-neighbor-v1" in str(result["warnDenseAuto"])
    assert "legacy 16px default would overlap" in str(result["warnDenseAuto"])

    # Overlapping declared diameter clamped to exact touching width with warning
    assert float(result["dDenseOverlap"]) == pytest.approx(expected_ring_300, rel=1e-3)
    assert result["reasonDenseOverlap"] == "declared-overlap-clamped"
    assert "Overlapping LED diameter detected" in str(result["warnDenseOverlap"])

    # Real 0.5cm package on 160cm ring (~2.375px < 7.96px) fits cleanly without warning
    assert float(result["dDenseRealPkg"]) == pytest.approx(
        0.5 * (760.0 / 160.0), rel=1e-3
    )
    assert result["reasonDenseRealPkg"] == "declared-fit"
    assert result["warnDenseRealPkg"] is None

    # 16x16 matrix (0..15 in 760px -> exact 1.0x touching pitch = 760 / 15 = 50.667px, zero gaps!)
    expected_matrix_16 = 760.0 / 15.0
    assert float(result["dMatrix"]) == pytest.approx(expected_matrix_16, rel=1e-3)

    # Parallel strips closer in Y (0.5) than X (1.0) resolve to exact cross-strip Y spacing
    expected_parallel = 0.5 * (760.0 / 49.0)
    assert float(result["dParallel"]) == pytest.approx(expected_parallel, rel=1e-3)

    # Custom registered policy works cleanly
    assert float(result["dCustomHalf"]) == pytest.approx(
        expected_ring_300 * 0.5, rel=1e-3
    )

    # GraphicsManagerGfx applies exact touching width on init + updateScreenMap and deduplicates warnings
    assert result["captureSize"] == [2048, 2048]
    assert float(result["appliedDense"]) == pytest.approx(expected_ring_300, rel=1e-3)
    assert float(result["appliedMatrix"]) == pytest.approx(expected_matrix_16, rel=1e-3)
    assert int(result["warningCount"]) == 2


def test_auto_diameter_uses_closest_distinct_pair(graphics_page: Page) -> None:
    result = cast(
        dict[str, object],
        graphics_page.evaluate(
            """async () => {
          const { resolveAutoDiameter } = await import('/src/engine/autoDiameter.ts');
          const line = (x, diameter, explicitDiameterPx) => resolveAutoDiameter(
            {0: {strips: {0: {map: {x, y: x.map(() => 0)}, diameter}}}},
            800, {explicitDiameterPx}
          );
          // One tight pair among many regular points, in scrambled strip order.
          const shape = {
            x: [0, 0.001], y: [0, 0], diameter: 100,
            shapes: [{type: 'el_panel', x: [0, 1, 1], y: [0, 0, 1]}],
          };
          const leds = {x: [0, 1, 2], y: [0, 0, 0], diameter: 0.25};
          const combined = resolveAutoDiameter({0: {strips: {0: shape, 1: leds}}}, 800);
          const mixed = n => [...Array.from({length: n}, (_, i) => i * 37 % n), 1.25];
          const dense = Array.from({length: 1521}, (_, i) => i);
          return {
            shapeOnly: resolveAutoDiameter({0: shape}, 800).metrics.totalPoints,
            combined: [combined.metrics.totalPoints, combined.metrics.stripCount, combined.diameterPx],
            named: resolveAutoDiameter({strip: leds}, 800).diameterPx,
            wrapped: resolveAutoDiameter({map: {strip: leds}}, 800).diameterPx,
            mixed: [100, 1024].map(n => line(mixed(n)).diameterPx),
            sparse: line([0, 1]).diameterPx,
            declared: line([0, 1], 0.75).diameterPx,
            dense: line(dense).diameterPx,
            smallPackage: line(dense, 0.5).diameterPx,
            overlap: line(dense, 1.5).reason,
            override: line(dense, 0, 0.75).warning,
            duplicates: line([...Array(1000).fill(0), 1]).diameterPx,
            coincident: line([0, 0]).reason,
          };
        }"""
        ),
    )
    assert result["shapeOnly"] == 0
    assert result["combined"] == [3, 1, 95]
    assert result["named"] == result["wrapped"] == 95
    assert result["mixed"] == pytest.approx([190 / 99, 190 / 1023])
    assert result["sparse"] == pytest.approx(760)
    assert result["declared"] == pytest.approx(570)
    assert result["dense"] == pytest.approx(0.5)
    assert result["smallPackage"] == pytest.approx(0.25)
    assert result["overlap"] == "declared-overlap-clamped"
    assert "will overlap" in str(result["override"])
    assert result["duplicates"] == pytest.approx(760)
    assert result["coincident"] == "fallback-single-led"


def test_bright_auto_bloom_keeps_touching_point_size(graphics_page: Page) -> None:
    sizes = cast(
        list[float],
        graphics_page.evaluate(
            """async () => {
          const { GraphicsManagerGfx } = await import('/src/engine/graphicsGfx.ts');
          const canvas = document.createElement('canvas');
          const gl = canvas.getContext('webgl2', {preserveDrawingBuffer: true});
          // Observe the point-size uniform after the renderer's iris adjustment.
          const sizeLocations = new Set();
          const sizes = [];
          const locate = gl.getUniformLocation.bind(gl);
          gl.getUniformLocation = (program, name) => {
            const location = locate(program, name);
            if (name === 'size') sizeLocations.add(location);
            return location;
          };
          const write = gl.uniform1f.bind(gl);
          gl.uniform1f = (location, value) => {
            if (sizeLocations.has(location)) sizes.push(value * 800 / canvas.width);
            write(location, value);
          };
          const mgr = new GraphicsManagerGfx({canvas, paneSize: 800, autoBloom: true});
          try {
            const x = Array.from({length: 50}, (_, i) => i);
            mgr.updateScreenMap({0: {x, y: x.map(() => 0)}});
            mgr.updateCanvas([{strip_id: 0, pixel_data: new Uint8Array(150).fill(255)}]);
            const deadline = performance.now() + 10000;
            while (mgr.core.getStats().framesRendered < 3 && performance.now() < deadline) {
              await new Promise(requestAnimationFrame);
            }
            if (mgr.core.getStats().framesRendered < 3) throw new Error('No bright frames');
            const changes = [];
            const setBloom = mgr.core.setBloom.bind(mgr.core);
            mgr.core.setBloom = config => {
              changes.push(config);
              setBloom(config);
            };
            // Re-enabling while paused must use the last submitted brightness.
            mgr.auto_bloom_enabled = false;
            mgr.auto_bloom_enabled = true;
            if (changes.at(-1)?.strength !== 0.5) throw new Error('Lost bright frame');
            mgr.auto_bloom_enabled = false;
            mgr.updateCanvas([{strip_id: 0, pixel_data: new Uint8Array(150).fill(85)}]);
            mgr.auto_bloom_enabled = true;
            if (changes.at(-1)?.strength !== 1.5) throw new Error('Lost muted frame');
            return sizes;
          } finally {
            mgr.dispose();
          }
        }"""
        ),
    )
    assert sizes
    assert max(sizes) == pytest.approx(760 / 49, rel=1e-4)
