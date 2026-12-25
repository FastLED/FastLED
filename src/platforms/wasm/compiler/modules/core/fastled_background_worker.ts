/**
 * FastLED Background Worker — Strict TypeScript Dedicated WASM Worker.
 *
 * Runs the compiled Emscripten FastLED sketch off the main UI thread, syncs
 * ScreenMaps lazily (#250), renders to OffscreenCanvas (or posts zero-copy
 * frames back to the main thread for WebKit2GTK fallback #247), supports live
 * Tile/Bloom switching without page reload (#5732), and preserves
 * `fastled_test_capture` for `fastled --test`.
 */

import { GraphicsManager2D } from '../../src/engine/graphics2d.ts';
import { GraphicsManagerGfx } from '../../src/engine/graphicsGfx.ts';
import { PixelProbe } from '../../src/engine/ledLayout.ts';
import { findStripsMissingLayout } from '../../src/engine/screenmapSync.ts';
import { estimateMilliamps } from '../../src/engine/telemetry.ts';
import { buildFileManifest, jsAppendFileUint8, type EmscriptenFsModule } from '../../src/engine/vfsBridge.ts';
import type {
  FrameDataWithMap,
  GfxMode,
  RendererBackend,
  ScreenMapDict,
  StripFrameData,
  UIElement,
} from '../../src/engine/types.ts';

interface FastLEDWasmModule extends EmscriptenFsModule {
  cwrap: <T>(
    ident: string,
    returnType: string | null,
    argTypes: string[],
  ) => T;
  UTF8ToString: (ptr: number, maxBytesToRead?: number) => string;
  getValue?: (ptr: number, type: string) => number;
  HEAP32: Int32Array;
}

interface WorkerMessage {
  type?: string;
  id?: string;
  payload?: Record<string, unknown>;
}

interface BufferedAudioPacket {
  samples: Int16Array;
  timestamp: number;
}

interface CapturePngResult {
  bytes: ArrayBuffer;
  stats: { width: number; height: number; nonBlackPixels: number; varied: boolean };
}

const MAX_SCREENMAP_REFRESH_ATTEMPTS = 5;

/** Keeps the latest frame for the pixel inspector, only while that is on. */
const pixelProbe = new PixelProbe();

const state: {
  initialized: boolean;
  running: boolean;
  canvas: OffscreenCanvas | null;
  renderOnMainThread: boolean;
  gfxMode: GfxMode;
  autoBloom: boolean;
  baseUrl: string;
  wasm: FastLEDWasmModule | null;
  renderer: RendererBackend | null;
  frameRate: number;
  frameCount: number;
  loopCount: number;
  renderCount: number;
  extractCount: number;
  /** Time spent in each part of a frame since the last telemetry report. */
  loopMs: number;
  extractMs: number;
  renderMs: number;
  /** loop() ticks that were due and not run, since the sketch started. */
  droppedFrames: number;
  currentMilliamps: number;
  lastStatsAt: number;
  startTime: number;
  frameTimes: number[];
  rafId: number | null;
  setupCalled: boolean;
  screenMaps: ScreenMapDict;
  screenMapsDirty: boolean;
  screenMapRefreshAttempts: Record<string, number>;
  externSetup: (() => number) | null;
  externLoop: (() => number) | null;
  getFrameData: ((sizePtr: number) => number) | null;
  getScreenMapData: ((sizePtr: number) => number) | null;
  freeFrameData: ((ptr: number) => void) | null;
  getStripPixelData: ((stripId: number, sizePtr: number) => number) | null;
  processUiInput: ((json: string) => void) | null;
  audioQueue: BufferedAudioPacket[];
  isCapturingFrames: boolean;
  captureInFlight: boolean;
  pendingCaptures: Array<{
    resolve: (result: CapturePngResult) => void;
    reject: (err: Error) => void;
  }>;
} = {
  initialized: false,
  running: false,
  canvas: null,
  renderOnMainThread: false,
  gfxMode: 'bloom',
  autoBloom: true,
  baseUrl: './',
  wasm: null,
  renderer: null,
  frameRate: 60,
  frameCount: 0,
  loopCount: 0,
  renderCount: 0,
  extractCount: 0,
  loopMs: 0,
  extractMs: 0,
  renderMs: 0,
  droppedFrames: 0,
  currentMilliamps: 0,
  lastStatsAt: performance.now(),
  startTime: performance.now(),
  frameTimes: [],
  rafId: null,
  setupCalled: false,
  screenMaps: {},
  screenMapsDirty: false,
  screenMapRefreshAttempts: {},
  externSetup: null,
  externLoop: null,
  getFrameData: null,
  getScreenMapData: null,
  freeFrameData: null,
  getStripPixelData: null,
  processUiInput: null,
  audioQueue: [],
  isCapturingFrames: false,
  captureInFlight: false,
  pendingCaptures: [],
};

function workerLog(level: 'LOG' | 'WARN' | 'ERROR', module: string, message: string): void {
  self.postMessage({
    type: 'debug_log',
    payload: { level, module, message, timestamp: performance.now() - state.startTime },
  });
}

function readJsonFromWasm(getter: ((sizePtr: number) => number) | null): unknown {
  const wasm = state.wasm;
  if (!wasm || !getter) {
    return null;
  }
  const sizePtr = wasm._malloc(4);
  try {
    const dataPtr = getter(sizePtr);
    if (!dataPtr) {
      return null;
    }
    const size = wasm.getValue ? wasm.getValue(sizePtr, 'i32') : wasm.HEAP32[sizePtr >> 2];
    const text = size > 0 ? wasm.UTF8ToString(dataPtr, size) : wasm.UTF8ToString(dataPtr);
    if (state.freeFrameData) {
      state.freeFrameData(dataPtr);
    }
    if (!text) {
      return null;
    }
    return JSON.parse(text);
  } catch {
    return null;
  } finally {
    wasm._free(sizePtr);
  }
}

function fetchScreenMapsFromWasm(): ScreenMapDict | null {
  const parsed = readJsonFromWasm(state.getScreenMapData);
  if (parsed && typeof parsed === 'object' && !Array.isArray(parsed)) {
    return parsed as ScreenMapDict;
  }
  return null;
}

function applyScreenMaps(next: ScreenMapDict): void {
  if (!next || Object.keys(next).length === 0) {
    return;
  }
  state.screenMaps = { ...state.screenMaps, ...next };
  state.screenMapsDirty = true;
  state.renderer?.updateScreenMap(state.screenMaps);
}

function refreshScreenMapsIfIncomplete(frameData: StripFrameData[]): void {
  if (frameData.length === 0) {
    return;
  }
  const missing = findStripsMissingLayout(frameData, state.screenMaps);
  if (missing.length === 0) {
    return;
  }
  const retryable = missing.filter(
    (stripId) => (state.screenMapRefreshAttempts[stripId] ?? 0) < MAX_SCREENMAP_REFRESH_ATTEMPTS,
  );
  if (retryable.length === 0) {
    return;
  }
  for (const stripId of retryable) {
    state.screenMapRefreshAttempts[stripId] = (state.screenMapRefreshAttempts[stripId] ?? 0) + 1;
  }
  const fetched = fetchScreenMapsFromWasm();
  if (fetched) {
    applyScreenMaps(fetched);
    const remaining = findStripsMissingLayout(frameData, state.screenMaps);
    if (remaining.length < missing.length) {
      const recovered = missing.filter((id) => !remaining.includes(id));
      workerLog('LOG', 'SCREENMAP', `[fastled] late screenmap recovered: ${recovered.join(', ')}`);
    }
  }
}

function extractFrameData(): FrameDataWithMap | null {
  const wasm = state.wasm;
  if (!wasm || !state.getFrameData || !state.getStripPixelData) {
    return null;
  }
  const raw = readJsonFromWasm(state.getFrameData);
  if (!Array.isArray(raw) || raw.length === 0) {
    return null;
  }

  const frame: FrameDataWithMap = [];
  const sizePtr = wasm._malloc(4);
  try {
    for (const item of raw as Array<{ strip_id?: number; type?: string }>) {
      if (!item || typeof item.strip_id !== 'number') {
        continue;
      }
      const pixelPtr = state.getStripPixelData(item.strip_id, sizePtr);
      const byteLen = wasm.getValue ? wasm.getValue(sizePtr, 'i32') : wasm.HEAP32[sizePtr >> 2];
      if (!pixelPtr || byteLen <= 0) {
        continue;
      }
      const copy = new Uint8Array(byteLen);
      copy.set(wasm.HEAPU8.subarray(pixelPtr, pixelPtr + byteLen));
      frame.push({
        strip_id: item.strip_id,
        type: item.type,
        pixel_data: copy,
        length: Math.floor(byteLen / 3),
      });
    }
  } finally {
    wasm._free(sizePtr);
  }

  if (frame.length === 0) {
    return null;
  }
  refreshScreenMapsIfIncomplete(frame);
  frame.screenMap = state.screenMaps;
  return frame;
}

const loggedAudioStages = new Set<string>();

/** Mark each audio pipeline stage once; ci/wasm_audio_drag_drop_test.py waits for these. */
function logAudioOnce(stage: string): void {
  if (!loggedAudioStages.has(stage)) {
    loggedAudioStages.add(stage);
    console.log(stage);
  }
}

function flushAudioSamples(): void {
  const wasm = state.wasm;
  if (!wasm || state.audioQueue.length === 0) {
    return;
  }
  const batch = state.audioQueue.splice(0, state.audioQueue.length);
  if (!('_pushAudioSamples' in wasm)) {
    return; // This sketch was built without audio input.
  }
  for (const packet of batch) {
    const byteLen = packet.samples.byteLength;
    if (byteLen === 0) {
      continue;
    }
    const ptr = wasm._malloc(byteLen);
    try {
      wasm.HEAPU8.set(
        new Uint8Array(packet.samples.buffer, packet.samples.byteOffset, byteLen),
        ptr,
      );
      wasm.ccall('pushAudioSamples', null, ['number', 'number', 'number'], [ptr, packet.samples.length, packet.timestamp]);
      logAudioOnce('First audio sample flushed to WASM');
    } finally {
      wasm._free(ptr);
    }
  }
}

function createWorkerRenderer(mode: GfxMode, autoBloom: boolean): void {
  state.renderer?.dispose();
  state.renderer = null;
  if (state.renderOnMainThread || !state.canvas) {
    return;
  }
  if (mode === 'tile') {
    state.renderer = new GraphicsManager2D(state.canvas);
  } else {
    state.renderer = new GraphicsManagerGfx({
      canvas: state.canvas,
      autoBloom,
    });
  }
  if (Object.keys(state.screenMaps).length > 0) {
    state.renderer.updateScreenMap(state.screenMaps);
  }
}

async function loadFastLEDWasm(baseUrl: string): Promise<FastLEDWasmModule> {
  const scriptUrl = new URL('./fastled.js', self.location.href).href;
  const response = await fetch(scriptUrl);
  if (!response.ok) {
    throw new Error(`Failed to fetch ${scriptUrl} (HTTP ${response.status})`);
  }
  const source = await response.text();
  const factoryLoader = new Function(`${source}\nreturn typeof fastled === 'function' ? fastled : null;`);
  const factory = factoryLoader.call(self) as ((config: Record<string, unknown>) => Promise<FastLEDWasmModule>) | null;
  if (typeof factory !== 'function') {
    throw new Error('fastled.js did not expose a fastled() factory function');
  }

  // Register global hooks that C++ EM_ASM / EM_JS callbacks may invoke directly.
  const g = globalThis as unknown as Record<string, unknown>;
  g.FastLED_onStripAdded = (stripId: number, numLeds: number) => {
    self.postMessage({ type: 'strip_added', payload: { stripId, numLeds } });
  };
  g.FastLED_onStripUpdate = (stripData: { event?: string; strip_id?: number; map?: { x: number[]; y: number[] }; diameter?: number }) => {
    if (stripData?.event === 'set_canvas_map' && stripData.map && stripData.strip_id !== undefined) {
      const sid = String(stripData.strip_id);
      const next: ScreenMapDict = {
        [sid]: {
          strips: {
            [sid]: {
              map: stripData.map,
              diameter: stripData.diameter ?? 0.2,
            },
          },
        },
      };
      applyScreenMaps(next);
    }
  };
  g.FastLED_onUiElementsAdded = (elements: UIElement[]) => {
    if (Array.isArray(elements) && elements.length > 0) {
      self.postMessage({ type: 'ui_elements_add', payload: { elements } });
    }
  };
  g.js_notify_screenmap_update = () => {
    const fetched = fetchScreenMapsFromWasm();
    if (fetched) {
      applyScreenMaps(fetched);
    }
  };

  const wasm = await factory({
    canvas: state.canvas,
    mainScriptUrlOrBlob: scriptUrl,
    locateFile: (path: string) => new URL(path, baseUrl).href,
    print: (text: string) => {
      self.postMessage({ type: 'stdout', payload: { text } });
    },
    printErr: (text: string) => {
      self.postMessage({ type: 'stderr', payload: { text } });
    },
  });

  state.getFrameData = wasm.cwrap('getFrameData', 'number', ['number']);
  state.getScreenMapData = wasm.cwrap('getScreenMapData', 'number', ['number']);
  state.freeFrameData = wasm.cwrap('freeFrameData', null, ['number']);
  state.getStripPixelData = wasm.cwrap('getStripPixelData', 'number', ['number', 'number']);
  state.processUiInput = wasm.cwrap('processUiInput', null, ['string']);
  state.externSetup = wasm.cwrap('extern_setup', 'number', []);
  state.externLoop = wasm.cwrap('extern_loop', 'number', []);

  return wasm;
}

function postFrameToMainThread(frameData: FrameDataWithMap): void {
  const transfer: Transferable[] = [];
  for (const strip of frameData) {
    if (strip.pixel_data?.buffer) {
      transfer.push(strip.pixel_data.buffer);
    }
  }
  // screenMaps below carries layout changes; structured clone would otherwise
  // copy the whole map with every frame and look like a new layout.
  delete frameData.screenMap;
  const payload = {
    frameData,
    frameNumber: state.frameCount,
    screenMaps: state.screenMapsDirty ? state.screenMaps : undefined,
  };
  state.screenMapsDirty = false;
  self.postMessage({ type: 'frame_data', payload }, { transfer });
}

async function captureAndTransferBitmap(): Promise<void> {
  if (!state.canvas || state.captureInFlight) {
    return;
  }
  state.captureInFlight = true;
  try {
    const bitmap = await createImageBitmap(state.canvas);
    self.postMessage(
      {
        type: 'frame_update',
        payload: { bitmap, width: state.canvas.width, height: state.canvas.height },
      },
      { transfer: [bitmap] },
    );
  } catch {
    // Ignore transient frame capture errors.
  } finally {
    state.captureInFlight = false;
  }
}

function maybeReportPerf(frameDurationMs: number): void {
  state.frameTimes.push(frameDurationMs);
  if (state.frameTimes.length > 60) {
    state.frameTimes.shift();
  }
  const now = performance.now();
  const elapsed = now - state.lastStatsAt;
  if (elapsed < 500) {
    return;
  }
  const seconds = elapsed / 1000;
  const loopFps = state.loopCount / seconds;
  const renderFps = state.renderCount / seconds;
  const averageFrameTime =
    state.frameTimes.reduce((acc, v) => acc + v, 0) / Math.max(1, state.frameTimes.length);
  const ticks = Math.max(1, state.loopCount);
  // Frames that were extracted: every drawn one, here or on the main thread.
  const drawn = Math.max(1, state.renderOnMainThread ? state.extractCount : state.renderCount);

  const payload = {
    fps: loopFps,
    loopFps,
    renderFps,
    averageFrameTime,
    frameCount: state.frameCount,
    loopMs: state.loopMs / ticks,
    extractMs: state.extractMs / drawn,
    renderMs: state.renderOnMainThread ? null : state.renderMs / drawn,
    droppedFrames: state.droppedFrames,
    currentMilliamps: state.currentMilliamps,
    // Wall-clock, so the main thread can tell how long the message waited for it.
    sentAt: performance.timeOrigin + performance.now(),
  };

  state.loopCount = 0;
  state.renderCount = 0;
  state.extractCount = 0;
  state.loopMs = 0;
  state.extractMs = 0;
  state.renderMs = 0;
  state.lastStatsAt = now;

  self.postMessage({ type: 'performance_stats', payload });
}

/** Whether the frame being run is the one the next telemetry report follows. */
function telemetryReportIsDue(): boolean {
  return performance.now() - state.lastStatsAt >= 500;
}

/**
 * Runs one loop() tick. With `render` false the tick's frame is not drawn:
 * that is how a target rate above the display's refresh rate is reached.
 */
function stepFrame(now: number, render = true): void {
  const t0 = performance.now();
  state.frameCount += 1;
  state.loopCount += 1;

  try {
    flushAudioSamples();
    state.externLoop?.();
    const loopDone = performance.now();
    state.loopMs += loopDone - t0;
    if (!render) {
      return;
    }

    const frameData = extractFrameData();
    if (frameData) {
      refreshScreenMapsIfIncomplete(frameData);
      if (telemetryReportIsDue()) {
        // Twice a second, and before the pixel buffers are handed away.
        state.currentMilliamps = estimateMilliamps(frameData);
      }
      const extracted = performance.now();
      state.extractMs += extracted - loopDone;
      state.extractCount += 1;
      if (state.renderOnMainThread) {
        postFrameToMainThread(frameData);
      } else if (state.renderer) {
        state.renderer.updateCanvas(frameData);
        state.renderMs += performance.now() - extracted;
        pixelProbe.retain(frameData);
        state.renderCount += 1;
        if (state.pendingCaptures.length > 0) {
          const batch = state.pendingCaptures.splice(0, state.pendingCaptures.length);
          void captureCanvasPngNow()
            .then((res) => {
              // Each reply transfers its bytes, which detaches them for the others.
              for (const req of batch) req.resolve({ ...res, bytes: res.bytes.slice(0) });
            })
            .catch((err: unknown) => {
              const e = err instanceof Error ? err : new Error(String(err));
              for (const req of batch) req.reject(e);
            });
        }
        if (state.isCapturingFrames) {
          void captureAndTransferBitmap();
        }
        self.postMessage({
          type: 'frame_rendered',
          payload: { frameNumber: state.frameCount, timestamp: now, frameTime: performance.now() - t0 },
        });
      }
    }
    maybeReportPerf(performance.now() - t0);
  } catch (error) {
    const message = error instanceof Error ? error.message : String(error);
    workerLog('ERROR', 'FRAME_LOOP', message);
    self.postMessage({ type: 'error', payload: { source: 'frame_loop', message } });
  }
}

/** The refresh rate a display is assumed to have at least. */
const DISPLAY_BASE_RATE = 60;

function startLoop(): void {
  let lastTick = performance.now();
  let pacedRate = state.frameRate;

  const tick = (now: number): void => {
    if (!state.running) {
      return;
    }
    // Read every tick, so a new frame rate applies to a loop that is running.
    const rate = state.frameRate;
    if (rate !== pacedRate) {
      // The time since the last tick was paced by the old rate; measured
      // against the new interval it would look like a run of missed ticks.
      pacedRate = rate;
      lastTick = now;
    }
    if (rate <= 0) {
      // Uncapped: one loop() per animation frame, whatever the display's rate.
      stepFrame(now);
      lastTick = now;
    } else {
      const interval = 1000 / rate;
      // A rate above 60 needs more than one loop() per animation frame on a
      // 60 Hz display; only the last of them is drawn. Rates up to 60 never
      // run extra ticks to catch up after a stall.
      const maxTicks = Math.ceil(rate / DISPLAY_BASE_RATE);
      const due = Math.min(maxTicks, Math.floor((now - lastTick) / interval + 0.1));
      if (due > 0) {
        for (let i = 1; i < due; i += 1) {
          stepFrame(now, false);
        }
        stepFrame(now);
        // Keep the remainder, so the average rate is the target even when
        // the display's rate is not a multiple of it (120 on a 144 Hz
        // panel). After a stall the backlog is dropped, not replayed.
        lastTick += due * interval;
        const behind = now - lastTick;
        if (behind > interval) {
          // Ticks the target rate called for and the sketch could not keep
          // up with. A gap of a second or more is a hidden tab, not a slow
          // frame, and is not counted.
          if (behind < 1000) {
            state.droppedFrames += Math.floor(behind / interval);
          }
          lastTick = now;
        }
      }
    }
    state.rafId = requestAnimationFrame(tick);
  };

  state.rafId = requestAnimationFrame(tick);
}

/** A target frame rate from 1 to 240, or 0 for uncapped. Anything else is 60. */
function normalizeFrameRate(raw: unknown): number {
  const value = Number(raw ?? 60);
  if (!Number.isFinite(value) || value < 0) {
    return 60;
  }
  return value === 0 ? 0 : Math.max(1, Math.min(240, value));
}

function stopLoop(): void {
  state.running = false;
  if (state.rafId !== null) {
    cancelAnimationFrame(state.rafId);
    state.rafId = null;
  }
}

async function captureCanvasPngNow(): Promise<CapturePngResult> {
  if (!state.canvas) {
    throw new Error('Worker has no OffscreenCanvas to capture');
  }
  const width = state.canvas.width;
  const height = state.canvas.height;
  let nonBlackPixels = 0;
  let varied = false;

  try {
    const gl = (state.canvas.getContext('webgl2') ??
      state.canvas.getContext('webgl')) as WebGLRenderingContext | null;
    if (gl && width > 0 && height > 0) {
      const pixels = new Uint8Array(width * height * 4);
      gl.readPixels(0, 0, width, height, gl.RGBA, gl.UNSIGNED_BYTE, pixels);
      let firstKey = -1;
      for (let i = 0; i < pixels.length; i += 4) {
        const r = pixels[i];
        const g = pixels[i + 1];
        const b = pixels[i + 2];
        if (r > 4 || g > 4 || b > 4) {
          nonBlackPixels += 1;
        }
        const key = (r << 16) | (g << 8) | b;
        if (firstKey === -1) {
          firstKey = key;
        } else if (key !== firstKey) {
          varied = true;
        }
      }
    }
  } catch {
    // Fall back to PNG blob stats if readPixels is unavailable.
  }

  const blob = await state.canvas.convertToBlob({ type: 'image/png' });
  const bytes = await blob.arrayBuffer();
  return {
    bytes,
    stats: {
      width,
      height,
      nonBlackPixels,
      varied,
    },
  };
}

function captureCanvasPng(): Promise<CapturePngResult> {
  if (!state.canvas) {
    return Promise.reject(new Error('Worker has no OffscreenCanvas to capture'));
  }
  if (state.running && !state.renderOnMainThread && state.renderer) {
    return new Promise<CapturePngResult>((resolve, reject) => {
      state.pendingCaptures.push({ resolve, reject });
    });
  }
  return captureCanvasPngNow();
}

self.onmessage = async (event: MessageEvent<WorkerMessage>) => {
  const { type, id, payload } = event.data ?? {};
  if (!type) {
    return;
  }

  try {
    switch (type) {
      case 'initialize': {
        state.canvas = (payload?.canvas as OffscreenCanvas | null) ?? null;
        state.renderOnMainThread = Boolean(payload?.renderOnMainThread) || !state.canvas;
        state.frameRate = normalizeFrameRate(payload?.frameRate);
        state.gfxMode = payload?.gfxMode === 'tile' ? 'tile' : 'bloom';
        state.autoBloom = payload?.autoBloom !== false;
        state.baseUrl = String(payload?.baseUrl ?? './');

        state.wasm = await loadFastLEDWasm(state.baseUrl);
        createWorkerRenderer(state.gfxMode, state.autoBloom);
        state.initialized = true;

        self.postMessage({
          id,
          type: 'initialize_response',
          payload: {
            success: true,
            contextType: state.renderOnMainThread ? 'main_thread' : 'offscreen',
          },
        });
        break;
      }

      case 'load_files': {
        const files = (payload?.files as Array<{ path: string; size?: number; data?: Uint8Array }>) ?? [];
        if (state.wasm && files.length > 0) {
          try {
            const declareFiles = state.wasm.cwrap<(manifestJson: string) => void>(
              'fastled_declare_files',
              null,
              ['string'],
            );
            const manifest = buildFileManifest(
              files.map((f) => ({ path: f.path, size: f.size ?? f.data?.byteLength ?? 0 })),
              state.frameRate,
            );
            declareFiles(JSON.stringify(manifest));
          } catch {
            // Sketches without VFS support may not export fastled_declare_files.
          }
          for (const file of files) {
            if (file?.path && file.data instanceof Uint8Array) {
              jsAppendFileUint8(state.wasm, file.path, file.data);
            }
          }
        }
        self.postMessage({ id, type: 'load_files_response', payload: { success: true, count: files.length } });
        break;
      }

      case 'start': {
        if (!state.initialized) {
          throw new Error('Worker not initialized');
        }
        if (!state.setupCalled) {
          state.externSetup?.();
          state.setupCalled = true;
          const initialMaps = fetchScreenMapsFromWasm();
          if (initialMaps) {
            applyScreenMaps(initialMaps);
          }
        }
        if (!state.running) {
          state.running = true;
          startLoop();
          self.postMessage({ type: 'animation_started', payload: {} });
        }
        self.postMessage({ id, type: 'start_response', payload: { success: true } });
        break;
      }

      case 'stop': {
        stopLoop();
        self.postMessage({ type: 'animation_stopped', payload: { frameCount: state.frameCount } });
        self.postMessage({ id, type: 'stop_response', payload: { success: true, frameCount: state.frameCount } });
        break;
      }

      case 'ping': {
        self.postMessage({ id, type: 'pong', payload: { success: true, ready: state.initialized } });
        break;
      }

      case 'update_frame_rate': {
        state.frameRate = normalizeFrameRate(payload?.frameRate);
        self.postMessage({
          id,
          type: 'update_frame_rate_response',
          payload: { success: true, frameRate: state.frameRate },
        });
        break;
      }

      case 'step_frame': {
        // One loop() tick and one render, for inspecting a paused sketch.
        if (!state.setupCalled) {
          throw new Error('Sketch has not started');
        }
        if (state.running) {
          throw new Error('Pause the sketch before stepping a frame');
        }
        stepFrame(performance.now());
        self.postMessage({
          id,
          type: 'step_frame_response',
          payload: { success: true, frameCount: state.frameCount },
        });
        break;
      }

      case 'ui_changes': {
        const changes = payload?.changes ?? payload;
        if (state.processUiInput && changes) {
          state.processUiInput(JSON.stringify(changes));
        }
        if (id) {
          self.postMessage({ id, type: 'ui_changes_response', payload: { success: true } });
        }
        break;
      }

      case 'set_gfx_mode': {
        const nextMode: GfxMode = payload?.mode === 'tile' ? 'tile' : 'bloom';
        const nextBloom = payload?.autoBloom !== false;
        state.gfxMode = nextMode;
        state.autoBloom = nextBloom;
        createWorkerRenderer(nextMode, nextBloom);
        self.postMessage({ id, type: 'set_gfx_mode_response', payload: { success: true } });
        break;
      }

      case 'set_auto_bloom': {
        const enabled = payload?.enabled !== false;
        state.autoBloom = enabled;
        if (state.renderer && 'auto_bloom_enabled' in state.renderer) {
          state.renderer.auto_bloom_enabled = enabled;
        }
        self.postMessage({ id, type: 'set_auto_bloom_response', payload: { success: true } });
        break;
      }

      case 'screenmap_update': {
        const maps = payload?.screenMaps as ScreenMapDict | undefined;
        if (maps) {
          applyScreenMaps(maps);
        }
        if (id) {
          self.postMessage({ id, type: 'screenmap_update_response', payload: { success: true } });
        }
        break;
      }

      case 'audio_samples': {
        const buf = payload?.samples as ArrayBuffer | undefined;
        const count = Number(payload?.count ?? 0);
        const timestamp = Number(payload?.timestamp ?? Date.now());
        if (buf && count > 0) {
          if (state.audioQueue.length > 16) {
            state.audioQueue.shift();
          }
          state.audioQueue.push({ samples: new Int16Array(buf, 0, count), timestamp });
          logAudioOnce('First audio sample buffered');
        }
        break;
      }

      case 'start_recording': {
        state.isCapturingFrames = true;
        self.postMessage({ id, type: 'start_recording_response', payload: { success: true } });
        break;
      }

      case 'stop_recording': {
        state.isCapturingFrames = false;
        self.postMessage({ id, type: 'stop_recording_response', payload: { success: true } });
        break;
      }

      case 'fastled_test_capture': {
        const result = await captureCanvasPng();
        self.postMessage(
          {
            id,
            type: 'fastled_test_capture_response',
            bytes: result.bytes,
            stats: result.stats,
          },
          { transfer: [result.bytes] },
        );
        break;
      }

      case 'get_led_layout': {
        const layout = state.renderer?.getLedLayout?.() ?? null;
        self.postMessage({ id, type: 'get_led_layout_response', payload: { layout } });
        break;
      }

      case 'set_pixel_probe': {
        pixelProbe.setEnabled(payload?.enabled === true);
        if (pixelProbe.enabled && !state.running && state.setupCalled) {
          // A paused sketch draws no new frame; read back the one on screen.
          const current = extractFrameData();
          if (current) {
            pixelProbe.retain(current);
          }
        }
        if (id) {
          self.postMessage({ id, type: 'set_pixel_probe_response', payload: { enabled: pixelProbe.enabled } });
        }
        break;
      }

      case 'read_pixel': {
        const rgb = pixelProbe.read(Number(payload?.stripId), Number(payload?.index));
        self.postMessage({ id, type: 'read_pixel_response', payload: { rgb, frameCount: state.frameCount } });
        break;
      }

      case 'get_performance_stats': {
        self.postMessage({
          id,
          type: 'get_performance_stats_response',
          payload: { frameCount: state.frameCount, running: state.running, frameRate: state.frameRate },
        });
        break;
      }

      default:
        if (id) {
          self.postMessage({ id, type: 'error', error: `Unknown worker message type: ${type}` });
        }
        break;
    }
  } catch (error) {
    const message = error instanceof Error ? error.message : String(error);
    workerLog('ERROR', 'WORKER_DISPATCH', `${type}: ${message}`);
    if (id) {
      self.postMessage({ id, type: `${type}_response`, error: message });
    }
  }
};
