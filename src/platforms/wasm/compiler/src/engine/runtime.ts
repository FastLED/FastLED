/**
 * Strict TypeScript FastLED WASM runtime orchestrator.
 *
 * Bridges the background Web Worker, main-thread fallback renderer (WebKit2GTK),
 * WebAudio engine, MediaRecorder, and reactive engineStore while maintaining
 * compatibility with FastLED/cli's `--test` / `--check` hooks
 * (`window.fastLEDWorkerManager` and `window.fastLEDEvents`).
 */

import { isRebuilt, openBuildStream, reduceBuildEvent } from './buildStream.ts';
import {
  captureControlValues,
  decodeShareHash,
  isValueControl,
  resolveControlValues,
  type ControlValues,
} from './controlPresets.ts';
import { loadSessionState, saveSessionState } from './sessionState.ts';
import { PixelProbe, type LedLayout, type Rgb } from './ledLayout.ts';
import { FastLEDAudioEngine } from './audioEngine.ts';
import { fastLEDEvents } from './events.ts';
import { GraphicsManager2D } from './graphics2d.ts';
import { GraphicsManagerGfx } from './graphicsGfx.ts';
import { engineStore } from './store.ts';
import type {
  AssetManifestEntry,
  FrameDataWithMap,
  GfxMode,
  RendererBackend,
  ScreenMapDict,
  UIElement,
  UIValue,
  VideoSettings,
  WorkerCapabilities,
} from './types.ts';
import { TelemetryHistory } from './telemetry.ts';
import { VideoRecorderController } from './videoRecorder.ts';

interface PendingMessage {
  resolve: (value: unknown) => void;
  reject: (reason: Error) => void;
  timer: ReturnType<typeof setTimeout>;
}

interface WorkerResponseMessage {
  id?: string;
  type?: string;
  payload?: Record<string, unknown>;
  error?: string;
  bytes?: ArrayBuffer;
  stats?: Record<string, unknown>;
}

function detectCapabilities(): WorkerCapabilities {
  const offscreenCanvas = typeof OffscreenCanvas !== 'undefined';
  const sharedArrayBuffer = typeof SharedArrayBuffer !== 'undefined';
  const transferableObjects = typeof window !== 'undefined' && 'postMessage' in window;
  let webgl2 = false;

  if (offscreenCanvas) {
    try {
      const testCanvas = new OffscreenCanvas(1, 1);
      webgl2 = Boolean(testCanvas.getContext('webgl2'));
    } catch {
      webgl2 = false;
    }
  }

  return { offscreenCanvas, sharedArrayBuffer, transferableObjects, webgl2 };
}

/** stderr carries warnings as well as errors; a line that says which it is gets that level. */
function classifyStderr(text: string): 'warn' | 'error' {
  return !/\berror\b/i.test(text) && /\bwarn(?:ing)?\b/i.test(text) ? 'warn' : 'error';
}

/** Deadline for one asset candidate, covering the response body as well as headers. */
const ASSET_FETCH_TIMEOUT_MS = 30_000;

interface AssetSource {
  candidates: string[];
  sha256?: string;
  size?: number;
}

async function fetchWithDeadline<T>(
  url: string,
  init: RequestInit,
  read: (resp: Response) => Promise<T>,
): Promise<T | null> {
  const controller = new AbortController();
  const timer = setTimeout(() => controller.abort(), ASSET_FETCH_TIMEOUT_MS);
  try {
    const resp = await fetch(url, { ...init, signal: controller.signal });
    return resp.ok ? await read(resp) : null;
  } catch {
    return null;
  } finally {
    clearTimeout(timer);
  }
}

function fetchJsonOptional<T>(url: string): Promise<T | null> {
  return fetchWithDeadline(url, { cache: 'no-store' }, async (resp) => (await resp.json()) as T);
}

function reportAsset(level: 'log' | 'warn', message: string): void {
  console[level](message);
  engineStore.appendConsole('debug', level, message);
}

/** Returns why the bytes do not match the manifest's declaration, or null if they do. */
async function findAssetMismatch(bytes: Uint8Array<ArrayBuffer>, source: AssetSource): Promise<string | null> {
  if (source.size !== undefined && source.size !== bytes.byteLength) {
    return `is incomplete: declared ${source.size} bytes, got ${bytes.byteLength}`;
  }
  if (source.sha256 === undefined) {
    return null;
  }
  // Fail closed: a pinned asset that cannot be checked (insecure origins have
  // no SubtleCrypto) must not reach the sketch.
  if (!globalThis.crypto?.subtle) {
    return 'declares a sha256 but SubtleCrypto is unavailable';
  }
  const digest = new Uint8Array(await globalThis.crypto.subtle.digest('SHA-256', bytes));
  const actual = Array.from(digest, (b) => b.toString(16).padStart(2, '0')).join('');
  return actual === source.sha256.toLowerCase()
    ? null
    : `failed integrity check: declared ${source.sha256}, got ${actual}`;
}

async function fetchAsset(path: string, source: AssetSource): Promise<AssetManifestEntry | null> {
  for (const url of source.candidates) {
    const bytes = await fetchWithDeadline(url, {}, async (resp) => new Uint8Array(await resp.arrayBuffer()));
    if (!bytes) {
      reportAsset('warn', `Asset '${path}' could not be fetched from ${url}`);
      continue;
    }
    const mismatch = await findAssetMismatch(bytes, source);
    if (mismatch) {
      reportAsset('warn', `Asset '${path}' from ${url} ${mismatch}`);
      continue;
    }
    if (source.sha256 !== undefined) {
      reportAsset('log', `Asset '${path}' sha256 verified`);
    }
    reportAsset('log', `File fetched: ${path}, size: ${bytes.byteLength}`);
    return { path, size: bytes.byteLength, data: bytes };
  }
  const missing = `Asset '${path}' is unavailable; the sketch will see no such file`;
  console.error(missing);
  engineStore.appendConsole('serial', 'error', missing);
  return null;
}

async function loadAssetEntries(): Promise<AssetManifestEntry[]> {
  // ci/wasm_build.py emits files.json + asset_manifest.json, while FastLED/cli
  // emits sketch_assets.json + asset_manifest.json (removing legacy files.json).
  // Pick the host's local manifest filename so neither host logs a spurious 404.
  const isCliHosted =
    typeof window !== 'undefined' &&
    typeof (window as Window & { __fastled_create_xterm?: unknown }).__fastled_create_xterm === 'function';
  const localManifestUrl = isCliHosted ? './sketch_assets.json' : './files.json';
  const [filesJson, assetManifest] = await Promise.all([
    fetchJsonOptional<Array<{ path: string; size?: number }> | { files?: Array<{ path: string; size?: number }> }>(
      localManifestUrl,
    ),
    fetchJsonOptional<
      | Array<{ path: string; size?: number }>
      | { files?: Array<{ path: string; size?: number }> }
      | Record<string, { url?: string; fallback?: string; sha256?: string; size?: number }>
    >('./asset_manifest.json'),
  ]);

  const byPath = new Map<string, AssetSource>();
  const addLocalList = (list: Array<{ path: string; size?: number }>): void => {
    for (const item of list) {
      if (!item || typeof item.path !== 'string') continue;
      const cleanPath = item.path.replace(/^\/+/, '');
      if (!cleanPath) continue;
      if (!byPath.has(item.path)) {
        const source: AssetSource = { candidates: [`./${cleanPath}`] };
        if (typeof item.size === 'number') {
          source.size = item.size;
        }
        byPath.set(item.path, source);
      }
    }
  };

  if (Array.isArray(filesJson)) {
    addLocalList(filesJson);
  } else if (filesJson && typeof filesJson === 'object' && Array.isArray(filesJson.files)) {
    addLocalList(filesJson.files);
  }

  if (Array.isArray(assetManifest)) {
    addLocalList(assetManifest);
  } else if (assetManifest && typeof assetManifest === 'object') {
    if (Array.isArray((assetManifest as { files?: unknown }).files)) {
      addLocalList((assetManifest as { files: Array<{ path: string; size?: number }> }).files);
    } else {
      for (const [assetPath, meta] of Object.entries(assetManifest)) {
        if (!assetPath || !meta || typeof meta !== 'object') continue;
        const entry = meta as { url?: unknown; fallback?: unknown; sha256?: unknown; size?: unknown };
        const candidates: string[] = [];
        if (typeof entry.url === 'string' && entry.url.trim()) {
          candidates.push(entry.url.trim());
        }
        if (typeof entry.fallback === 'string' && entry.fallback.trim()) {
          candidates.push(entry.fallback.trim());
        }
        const cleanPath = assetPath.replace(/^\/+/, '');
        if (cleanPath) {
          candidates.push(`./${cleanPath}`);
        }
        if (candidates.length > 0) {
          const source: AssetSource = { candidates };
          if (typeof entry.sha256 === 'string' && entry.sha256.trim()) {
            source.sha256 = entry.sha256.trim();
          }
          if (typeof entry.size === 'number') {
            source.size = entry.size;
          }
          byPath.set(assetPath, source);
        }
      }
    }
  }

  if (byPath.size === 0) {
    return [];
  }

  const loaded = await Promise.all(Array.from(byPath, ([path, source]) => fetchAsset(path, source)));
  return loaded.filter((entry): entry is AssetManifestEntry => entry !== null);
}

export class FastLEDRuntime {
  public worker: Worker | null = null;
  public isWorkerActive = false;
  /** True from the end of the sketch's setup() until its worker is gone. */
  public isSketchReady = false;
  public renderOnMainThread = false;
  public readonly capabilities: WorkerCapabilities;
  public readonly audio: FastLEDAudioEngine;

  private canvas: HTMLCanvasElement | null = null;
  private mainRenderer: RendererBackend | null = null;
  /** Control values from a `#ui=...` share link, until their controls exist. */
  private sharedControlValues: ControlValues | null =
    typeof window === 'undefined' ? null : decodeShareHash(window.location.hash);
  /** The shared values already given to this run of the sketch. */
  private sharedApplied = new Set<string>();
  /** The values a hot reload brought back; given once per page load. */
  private sessionApplied = new Set<string>();
  private sessionControls: ControlValues | null = null;
  private sessionSaveTimer: ReturnType<typeof setTimeout> | null = null;
  private closeBuildStream: (() => void) | null = null;
  private buildEvents = 0;
  /** Which build the status file described when this page last asked; null when it does not say. */
  private buildId: string | null = null;
  private reloadAfterRecording = false;
  /**
   * Run before the page reloads for a new build. Each saves what a reload
   * would lose, and returns true when it started a download.
   */
  readonly beforeBuildReload: Array<() => boolean> = [];
  /** The pixel inspector's frame source when this thread does the drawing. */
  private readonly pixelProbe = new PixelProbe();
  private lastMainFrame: FrameDataWithMap | null = null;
  private lastScreenMaps: ScreenMapDict = {};
  private readonly pending = new Map<string, PendingMessage>();
  private messageCounter = 0;
  private readonly recorder = new VideoRecorderController();
  private mainRenderTimes: number[] = [];
  /** Time and frames drawn on the main thread since the last telemetry report. */
  private mainRenderMs = 0;
  private mainRenderFrames = 0;
  private reportDelayBase = Number.POSITIVE_INFINITY;
  /** The last 60 telemetry samples, for the popover's sparkline. */
  readonly telemetry = new TelemetryHistory();
  private lastPerfEmit = 0;
  private disposed = false;
  private attaching = false;
  /** Number of the latest start; an earlier one that is still under way must stop. */
  private startId = 0;
  /** True once every sketch file is in the WASM filesystem, so setup() may run. */
  private assetsInstalled = false;
  private lastWorkerError = '';
  private lastDebugLine = '';
  private readonly autoLoadedAudioUrls = new Map<string, string>();
  /** True once the sketch's own `fl::UIAudio(name, url)` track has been started. */
  private queuedUiChanges: Record<string, UIValue> = {};
  private uiFlushRafId: number | null = null;
  private pendingMainFrame: Record<string, unknown> | null = null;
  private mainFrameRafId: number | null = null;
  private readonly onPageHide = (event: PageTransitionEvent): void => {
    // A reload right after a control was moved must not lose that value.
    if (this.sessionSaveTimer !== null) {
      clearTimeout(this.sessionSaveTimer);
      this.saveSessionControls();
    }
    // A persisted page is frozen for back/forward restoration, worker included.
    if (!event.persisted) {
      this.dispose();
    }
  };

  constructor() {
    this.capabilities = detectCapabilities();
    this.renderOnMainThread = !this.capabilities.webgl2;
    engineStore.setCapabilities(this.capabilities, this.renderOnMainThread);

    this.audio = new FastLEDAudioEngine((samples, timestamp) => {
      this.postAudioSamples(samples, timestamp);
    });

    if (typeof window !== 'undefined') {
      const win = window as unknown as Record<string, unknown>;
      win.fastLEDWorkerManager = this;
      win.fastLEDRuntime = this;
      window.addEventListener('pagehide', this.onPageHide);
      window.addEventListener('hashchange', this.onHashChange);
    }
  }

  async attachCanvas(canvas: HTMLCanvasElement): Promise<void> {
    if (this.attaching || (this.canvas === canvas && this.isWorkerActive)) {
      return;
    }
    this.attaching = true;
    this.startId += 1;
    const startId = this.startId;
    this.canvas = canvas;
    this.disposed = false;
    this.startBuildStream();
    if (this.worker) {
      this.releaseWorker('Sketch replaced');
    }

    try {
      engineStore.setStatus('booting', null);
      engineStore.appendConsole(
        'debug',
        'log',
        `Capabilities: offscreenCanvas=${this.capabilities.offscreenCanvas} sab=${this.capabilities.sharedArrayBuffer} webgl2=${this.capabilities.webgl2} mainThread=${this.renderOnMainThread}`,
      );

      this.worker = new Worker(new URL('./fastled_background_worker.js', window.location.href), {
        type: 'module',
        name: 'fastled-background-worker',
      });
      this.worker.onmessage = (event: MessageEvent<WorkerResponseMessage>) => this.handleWorkerMessage(event);
      this.worker.onerror = (event: ErrorEvent) => {
        const msg = event.message || 'FastLED worker error';
        console.error(msg);
        engineStore.appendConsole('debug', 'error', msg);
        engineStore.setStatus('error', msg);
      };

      const state = engineStore.getSnapshot();
      const urlParams: Record<string, string> = {};
      for (const [k, v] of new URLSearchParams(window.location.search).entries()) {
        urlParams[k] = v;
      }
      urlParams.gfx = state.gfxMode === 'tile' ? '0' : '1';

      let offscreen: OffscreenCanvas | null = null;
      const transfer: Transferable[] = [];
      if (!this.renderOnMainThread) {
        offscreen = canvas.transferControlToOffscreen();
        transfer.push(offscreen);
      }

      const initResp = (await this.sendMessageWithResponse(
        {
          type: 'initialize',
          payload: {
            canvas: offscreen,
            renderOnMainThread: this.renderOnMainThread,
            frameRate: state.frameRate,
            urlParams,
            gfxMode: state.gfxMode,
            autoBloom: state.autoBloom,
            baseUrl: new URL('./', window.location.href).href,
          },
        },
        transfer,
        30_000,
      )) as { success?: boolean };

      if (startId !== this.startId) return;
      if (!initResp?.success) {
        throw new Error('Worker initialization did not succeed.');
      }

      await this.sendMessageWithResponse({ type: 'ping', payload: {} }, [], 10_000);
      if (startId !== this.startId) return;
      this.isWorkerActive = true;

      fastLEDEvents.emit('worker:initialized', {
        mode: 'background_worker',
        capabilities: this.capabilities,
        renderOnMainThread: this.renderOnMainThread,
      });

      const assets = await loadAssetEntries();
      if (startId !== this.startId) return;
      if (assets.length > 0) {
        const fileTransfer: Transferable[] = [];
        const payloadFiles = assets.map((entry) => {
          if (entry.data) {
            fileTransfer.push(entry.data.buffer);
          }
          return { path: entry.path, size: entry.size ?? entry.data?.byteLength ?? 0, data: entry.data };
        });
        await this.sendMessageWithResponse({ type: 'load_files', payload: { files: payloadFiles } }, fileTransfer, 20_000);
        if (startId !== this.startId) return;
        reportAsset('log', `${assets.length} embedded asset(s) loaded completely before setup()`);
      }

      const currentState = engineStore.getSnapshot();
      if (this.renderOnMainThread) {
        this.rebuildMainRenderer(currentState.gfxMode, currentState.autoBloom);
      } else if (currentState.gfxMode !== state.gfxMode || currentState.autoBloom !== state.autoBloom) {
        // Apply renderer or auto-bloom toggles made while worker startup was pending.
        await this.sendMessageWithResponse({
          type: 'set_gfx_mode',
          payload: { mode: currentState.gfxMode, autoBloom: currentState.autoBloom },
        });
        if (startId !== this.startId) return;
      }

      if (this.pixelProbe.enabled && !this.renderOnMainThread) {
        // A pixel inspector left on across a sketch reset keeps working.
        this.worker?.postMessage({ type: 'set_pixel_probe', payload: { enabled: true } });
      }

      // Read now, not with `currentState`: the renderer change above waits,
      // and a speed picked during that wait has already gone to the worker.
      const frameRate = engineStore.getSnapshot().frameRate;
      if (frameRate !== state.frameRate) {
        // Likewise for a playback speed picked while the worker was starting.
        await this.sendMessageWithResponse({
          type: 'update_frame_rate',
          payload: { frameRate },
        });
        if (startId !== this.startId) return;
      }

      this.assetsInstalled = true;
      await this.sendMessageWithResponse({ type: 'start', payload: {} }, [], 20_000);
      if (startId !== this.startId) return;
      reportAsset('log', 'Sketch setup() completed');
      this.setSketchReady(true);
      engineStore.setStatus('ready', null);
      engineStore.setRunning(true);
    } catch (error) {
      if (startId !== this.startId) return;
      const message = error instanceof Error ? error.message : String(error);
      console.error(`Startup failed: ${message}`);
      engineStore.appendConsole('debug', 'error', `Startup failed: ${message}`);
      engineStore.setStatus('error', message);
      // A worker left alive would keep the transferred canvas, and could still
      // finish setup() behind the error message.
      this.releaseWorker('Startup failed');
    } finally {
      if (startId === this.startId) this.attaching = false;
    }
  }

  sendMessageWithResponse(
    message: { type: string; payload?: Record<string, unknown> },
    transfer: Transferable[] = [],
    timeoutMs = 15_000,
  ): Promise<unknown> {
    if (!this.worker) {
      return Promise.reject(new Error(`Worker not initialized for message ${message.type}`));
    }
    const id = `msg_${Date.now()}_${++this.messageCounter}`;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        this.pending.delete(id);
        reject(new Error(`Worker message "${message.type}" timed out after ${timeoutMs}ms`));
      }, timeoutMs);
      this.pending.set(id, { resolve, reject, timer });
      this.worker!.postMessage({ ...message, id }, transfer);
    });
  }

  private handleWorkerMessage(event: MessageEvent<WorkerResponseMessage>): void {
    const data = event.data;
    if (!data || typeof data !== 'object') {
      return;
    }

    // Resolve pending request/response pairs first.
    if (data.id && this.pending.has(data.id)) {
      const entry = this.pending.get(data.id)!;
      this.pending.delete(data.id);
      clearTimeout(entry.timer);
      if (data.error) {
        entry.reject(new Error(data.error));
      } else {
        entry.resolve(data.payload ?? data);
      }
      return;
    }

    switch (data.type) {
      case 'stdout': {
        const text = String(data.payload?.text ?? '');
        if (text) {
          engineStore.appendConsole('serial', 'log', text);
          console.log(text);
        }
        break;
      }
      case 'stderr': {
        const text = String(data.payload?.text ?? '');
        if (text) {
          engineStore.appendConsole('serial', classifyStderr(text), text);
          console.warn(text);
        }
        break;
      }
      case 'debug_log': {
        const levelRaw = String(data.payload?.level ?? 'LOG').toLowerCase();
        const level = levelRaw === 'error' ? 'error' : levelRaw === 'warn' ? 'warn' : 'log';
        const mod = String(data.payload?.module ?? 'WORKER');
        const msg = String(data.payload?.message ?? '');
        const line = `[${mod}] ${msg}`;
        engineStore.appendConsole('debug', level, line);
        // Frame loop failures also arrive as 'error', which reports them. Others
        // may repeat for every message the worker handles.
        if (mod !== 'FRAME_LOOP' && line !== this.lastDebugLine) {
          this.lastDebugLine = line;
          console[level](line);
        }
        break;
      }
      case 'strip_added': {
        const stripId = Number(data.payload?.stripId ?? 0);
        const numLeds = Number(data.payload?.numLeds ?? 0);
        engineStore.addStrip({ id: stripId, numLeds });
        engineStore.appendConsole('serial', 'log', `Strip added: ID ${stripId}, LEDs ${numLeds}`);
        break;
      }
      case 'ui_elements_add':
      case 'ui_elements_added': {
        const elements = data.payload?.elements as UIElement[] | undefined;
        if (Array.isArray(elements)) {
          engineStore.addUiElements(elements);
          this.autoLoadAudio(elements);
          this.applySharedControlValues();
          this.applySessionControlValues();
        }
        break;
      }
      case 'frame_data': {
        this.renderMainThreadFrame(data.payload);
        break;
      }
      case 'frame_rendered': {
        this.handleFrameRendered(data.payload);
        break;
      }
      case 'performance_stats': {
        const now = performance.now();
        if (now - this.lastPerfEmit < 250) {
          return;
        }
        this.lastPerfEmit = now;
        const loopFps = Number(data.payload?.loopFps ?? data.payload?.fps ?? 0);
        const workerRenderFps = Number(data.payload?.renderFps ?? loopFps);
        const renderFps = this.renderOnMainThread ? this.computeMainThreadFps(now) : workerRenderFps;
        const frameTimeMs = Number(data.payload?.averageFrameTime ?? 0);
        const frameCount = Number(data.payload?.frameCount ?? 0);
        const number = (value: unknown): number => {
          const n = Number(value ?? 0);
          return Number.isFinite(n) ? Math.max(0, n) : 0;
        };
        // Sent and received on two clocks whose zero points can differ by a
        // constant. The quickest report seen from this worker stands for
        // "no wait"; the rest is how much longer this one sat in the queue.
        const sentAt = Number(data.payload?.sentAt);
        let waited = 0;
        if (Number.isFinite(sentAt)) {
          const delay = performance.timeOrigin + now - sentAt;
          this.reportDelayBase = Math.min(this.reportDelayBase, delay);
          waited = delay - this.reportDelayBase;
        }
        const renderMs = this.renderOnMainThread
          ? this.mainRenderMs / Math.max(1, this.mainRenderFrames)
          : number(data.payload?.renderMs);
        this.mainRenderMs = 0;
        this.mainRenderFrames = 0;
        this.telemetry.push(loopFps, frameTimeMs);
        engineStore.setPerf({
          fps: loopFps,
          renderFps,
          frameTimeMs,
          frameCount,
          loopMs: number(data.payload?.loopMs),
          renderMs,
          transferMs: number(data.payload?.extractMs) + waited,
          droppedFrames: number(data.payload?.droppedFrames),
          currentMilliamps: number(data.payload?.currentMilliamps),
        });
        break;
      }
      case 'animation_started': {
        engineStore.setRunning(true);
        break;
      }
      case 'animation_stopped': {
        // The exact frame the sketch stopped on; telemetry is up to 500 ms old.
        const frameCount = data.payload?.frameCount;
        if (typeof frameCount === 'number') {
          engineStore.setPerf({ ...engineStore.getPerf(), frameCount });
        }
        engineStore.setRunning(false);
        break;
      }
      case 'error': {
        const msg = String(data.payload?.message ?? data.error ?? 'Worker error');
        // A crashed sketch fails the same way on every frame; say so once. The
        // worker's own FRAME_LOOP debug line still arrives per frame, and with
        // nothing between its repeats the log folds them into one counted row.
        if (msg !== this.lastWorkerError) {
          this.lastWorkerError = msg;
          engineStore.appendConsole('debug', 'error', msg);
          console.error(`Worker error: ${msg}`);
        }
        break;
      }
      default:
        break;
    }
  }

  /** Start audio that the sketch itself supplied through `fl::UIAudio(name, url)`. */
  private autoLoadAudio(elements: UIElement[]): void {
    for (const element of elements) {
      if (element?.type !== 'audio' || !element.url) continue;
      const key = String(element.id);
      if (this.autoLoadedAudioUrls.get(key) === element.url) continue;
      // C++ takes one PCM stream for the whole sketch, so only one source can
      // play. The first track, or whatever the user picked, keeps it.
      if (this.audio.inUse) {
        engineStore.appendConsole('debug', 'warn', `Audio is already in use; not loading ${element.url}`);
        continue;
      }
      this.autoLoadedAudioUrls.set(key, element.url);
      void this.audio.loadUrl(element.url);
    }
  }

  private computeMainThreadFps(now: number): number {
    const cutoff = now - 1000;
    while (this.mainRenderTimes.length > 0 && this.mainRenderTimes[0] < cutoff) {
      this.mainRenderTimes.shift();
    }
    return this.mainRenderTimes.length;
  }

  private rebuildMainRenderer(mode: GfxMode, autoBloom: boolean): void {
    if (!this.canvas || !this.renderOnMainThread) {
      return;
    }
    this.mainRenderer?.dispose();
    if (mode === 'tile') {
      this.mainRenderer = new GraphicsManager2D(this.canvas);
    } else {
      this.mainRenderer = new GraphicsManagerGfx({
        canvas: this.canvas,
        autoBloom,
      });
    }
    if (Object.keys(this.lastScreenMaps).length > 0) {
      this.mainRenderer.updateScreenMap(this.lastScreenMaps);
    }
  }

  private handleFrameRendered(payload: Record<string, unknown> | undefined): void {
    const g = globalThis as unknown as { fastLEDFrameCount?: number };
    g.fastLEDFrameCount = (g.fastLEDFrameCount ?? 0) + 1;
    fastLEDEvents.emit('frame:rendered', payload ?? {});
  }

  private renderMainThreadFrame(payload: Record<string, unknown> | undefined): void {
    if (!payload || !this.canvas) {
      return;
    }
    const screenMaps = payload.screenMaps as ScreenMapDict | undefined;
    if (screenMaps && Object.keys(screenMaps).length > 0) {
      this.lastScreenMaps = screenMaps;
      this.mainRenderer?.updateScreenMap(screenMaps);
    }
    // Coalesce incoming worker frames to browser vsync (requestAnimationFrame)
    // so main-thread WebKit2GTK rendering never starves 60/120 FPS pointer and
    // slider input events.
    this.pendingMainFrame = payload;
    if (this.mainFrameRafId === null) {
      this.mainFrameRafId = window.requestAnimationFrame(() => {
        this.mainFrameRafId = null;
        const latest = this.pendingMainFrame;
        this.pendingMainFrame = null;
        if (!latest || !this.canvas || this.disposed) {
          return;
        }
        const frameData = latest.frameData as FrameDataWithMap | undefined;
        if (!frameData) {
          return;
        }
        if (!this.mainRenderer) {
          const st = engineStore.getSnapshot();
          this.rebuildMainRenderer(st.gfxMode, st.autoBloom);
        }
        const drawStart = performance.now();
        this.mainRenderer?.updateCanvas(frameData);
        this.mainRenderMs += performance.now() - drawStart;
        this.mainRenderFrames += 1;
        // A reference to the frame just drawn, not a copy: the inspector may
        // be turned on while the sketch is paused and no further frame comes.
        this.lastMainFrame = frameData;
        this.pixelProbe.retain(frameData);
        this.mainRenderTimes.push(performance.now());
        this.handleFrameRendered({ frameNumber: latest.frameNumber ?? 0 });
      });
    }
  }

  private flushQueuedUiChanges = (): void => {
    this.uiFlushRafId = null;
    const keys = Object.keys(this.queuedUiChanges);
    if (keys.length === 0) {
      return;
    }
    const batch = this.queuedUiChanges;
    this.queuedUiChanges = {};
    engineStore.recordInspectorEvent('out', batch);
    if (this.worker && this.isWorkerActive) {
      this.worker.postMessage({
        type: 'ui_changes',
        payload: { changes: batch },
      });
    }
  };

  async setRunning(running: boolean): Promise<void> {
    // The first `start` runs setup(), once. Play must not get ahead of the files
    // that setup() reads.
    if (!this.worker || !this.assetsInstalled) {
      return;
    }
    try {
      await this.sendMessageWithResponse({ type: running ? 'start' : 'stop', payload: {} });
      engineStore.setRunning(running);
    } catch (error) {
      const msg = error instanceof Error ? error.message : String(error);
      engineStore.appendConsole('debug', 'error', `Failed to toggle playback: ${msg}`);
    }
  }

  /** Advances a paused sketch by exactly one loop() tick and one render. */
  async stepFrame(): Promise<void> {
    if (!this.worker || !this.assetsInstalled || engineStore.getSnapshot().running) {
      return;
    }
    try {
      const resp = (await this.sendMessageWithResponse({ type: 'step_frame', payload: {} })) as {
        frameCount?: number;
      };
      if (typeof resp?.frameCount === 'number') {
        engineStore.setPerf({ ...engineStore.getPerf(), frameCount: resp.frameCount });
      }
    } catch (error) {
      const msg = error instanceof Error ? error.message : String(error);
      engineStore.appendConsole('debug', 'error', `Frame step failed: ${msg}`);
    }
  }

  /** Where each LED is drawn on the canvas, or null until a layout has been drawn. */
  async getLedLayout(): Promise<LedLayout | null> {
    if (this.renderOnMainThread) {
      return this.mainRenderer?.getLedLayout?.() ?? null;
    }
    if (!this.worker || !this.isWorkerActive) {
      return null;
    }
    try {
      const resp = (await this.sendMessageWithResponse({ type: 'get_led_layout', payload: {} })) as {
        layout?: LedLayout | null;
      };
      return resp?.layout ?? null;
    } catch {
      return null;
    }
  }

  /** Turns on keeping the latest frame so `readPixel` has colours to return. */
  setPixelProbe(enabled: boolean): void {
    this.pixelProbe.setEnabled(enabled);
    if (enabled && this.renderOnMainThread && this.lastMainFrame) {
      this.pixelProbe.retain(this.lastMainFrame);
    }
    if (!this.renderOnMainThread && this.worker && this.isWorkerActive) {
      this.worker.postMessage({ type: 'set_pixel_probe', payload: { enabled } });
    }
  }

  /** The colour LED `index` of strip `stripId` had in the latest frame. */
  async readPixel(stripId: number, index: number): Promise<Rgb | null> {
    if (this.renderOnMainThread) {
      return this.pixelProbe.read(stripId, index);
    }
    if (!this.worker || !this.isWorkerActive) {
      return null;
    }
    try {
      const resp = (await this.sendMessageWithResponse({ type: 'read_pixel', payload: { stripId, index } })) as {
        rgb?: Rgb | null;
      };
      return resp?.rgb ?? null;
    } catch {
      return null;
    }
  }

  /** Sets the target loop() rate; 0 is uncapped. Kept for the browser session. */
  async setFrameRate(frameRate: number): Promise<void> {
    engineStore.setFrameRate(frameRate);
    const applied = engineStore.getSnapshot().frameRate;
    if (!this.worker || !this.isWorkerActive) {
      return; // The next worker start picks it up from the store.
    }
    try {
      await this.sendMessageWithResponse({ type: 'update_frame_rate', payload: { frameRate: applied } });
    } catch (error) {
      const msg = error instanceof Error ? error.message : String(error);
      engineStore.appendConsole('debug', 'error', `Frame rate update failed: ${msg}`);
    }
  }

  /**
   * Restarts the sketch from setup() without reloading the page.
   *
   * The WASM module keeps its C++ globals for as long as it lives, so a clean
   * restart needs a new worker. The old worker owns the canvas it was given,
   * so the store also asks React for a new canvas element; mounting it calls
   * attachCanvas() again.
   */
  resetSketch(): void {
    if (this.attaching || this.disposed) {
      return;
    }
    // The restarted sketch gets a share link's values again, as on page load.
    this.sharedApplied.clear();
    // Its other controls start from their defaults, and a hot reload keeps that.
    if (this.cliHosted) {
      if (this.sessionSaveTimer !== null) {
        clearTimeout(this.sessionSaveTimer);
        this.sessionSaveTimer = null;
      }
      this.sessionControls = {};
      saveSessionState({ controls: { ...loadSessionState().controls, [window.location.pathname]: {} } });
    }
    if (this.recorder.isRecording()) {
      this.recorder.stop();
      engineStore.setRecording(false);
    }
    if (this.uiFlushRafId !== null) {
      window.cancelAnimationFrame(this.uiFlushRafId);
      this.uiFlushRafId = null;
    }
    if (this.mainFrameRafId !== null) {
      window.cancelAnimationFrame(this.mainFrameRafId);
      this.mainFrameRafId = null;
    }
    this.queuedUiChanges = {};
    this.pendingMainFrame = null;
    this.mainRenderer?.dispose();
    this.mainRenderer = null;
    this.mainRenderTimes = [];
    this.mainRenderMs = 0;
    this.mainRenderFrames = 0;
    this.reportDelayBase = Number.POSITIVE_INFINITY;
    this.telemetry.clear();
    this.lastScreenMaps = {};
    this.lastMainFrame = null;
    this.lastWorkerError = '';
    // setup() will announce the sketch's own audio track again; forget the
    // old one so it reloads and plays from the start, in step with frame 0.
    // A microphone the user turned on is theirs and keeps running.
    this.autoLoadedAudioUrls.clear();
    // So is a file they picked after the sketch's track.
    if (this.audio.sourceOwner === 'sketch') {
      this.audio.stop();
    }
    this.releaseWorker('Sketch reset');
    this.canvas = null;
    (globalThis as unknown as { fastLEDFrameCount?: number }).fastLEDFrameCount = 0;
    engineStore.appendConsole('debug', 'log', 'Sketch reset: restarting from setup()');
    engineStore.resetSketch();
  }

  setUiValue(id: string | number, value: UIValue, immediate = false): void {
    const key = String(id);
    const previousValue = engineStore.getUiValue(key);
    engineStore.setUiValue(id, value);
    this.scheduleSessionSave();
    this.queuedUiChanges[key] = value;
    if (immediate) {
      if (this.uiFlushRafId !== null) {
        window.cancelAnimationFrame(this.uiFlushRafId);
        this.uiFlushRafId = null;
      }
      this.flushQueuedUiChanges();
    } else if (this.uiFlushRafId === null) {
      this.uiFlushRafId = window.requestAnimationFrame(this.flushQueuedUiChanges);
    }
    // Last, because a listener may change this control again.
    fastLEDEvents.emit('ui:changed', { elementId: key, value, previousValue });
  }

  /** Sets every control that `values` names; unknown names are ignored. Returns how many were set. */
  applyControlValues(values: ControlValues): number {
    // Only what changes is sent to the sketch.
    const resolved = resolveControlValues(engineStore.getSnapshot().uiElements, values).filter(
      ({ id, value }) => engineStore.getUiValue(id) !== value,
    );
    for (const { id, value } of resolved) {
      this.setUiValue(id, value);
    }
    if (resolved.length > 0) {
      this.setUiValue(resolved[0].id, resolved[0].value, true); // Send them now, as one batch.
    }
    return resolved.length;
  }

  /** Puts controls back to the values the sketch created them with: all of them, or the given ids. */
  resetControls(ids?: ReadonlyArray<string | number>): number {
    const wanted = ids ? new Set(ids.map(String)) : null;
    let last: { id: string | number; value: UIValue } | null = null;
    let count = 0;
    for (const element of engineStore.getSnapshot().uiElements) {
      if (!isValueControl(element) || (wanted && !wanted.has(String(element.id)))) {
        continue;
      }
      const value = engineStore.getUiDefault(element.id);
      if (value === undefined || engineStore.getUiValue(element.id) === value) {
        continue;
      }
      this.setUiValue(element.id, value);
      last = { id: element.id, value };
      count += 1;
    }
    if (last) {
      this.setUiValue(last.id, last.value, true);
    }
    return count;
  }

  /** A share link's values are applied once, as the controls they name arrive. */
  private applySharedControlValues(): void {
    const shared = this.sharedControlValues;
    if (!shared) {
      return;
    }
    for (const { id, key, value } of resolveControlValues(engineStore.getSnapshot().uiElements, shared)) {
      if (!this.sharedApplied.has(key)) {
        this.sharedApplied.add(key);
        this.setUiValue(id, value);
      }
    }
  }

  /**
   * Whether FastLED/cli serves this page. Only then does a reload mean "the
   * sketch was rebuilt"; elsewhere a reload starts from the sketch's defaults.
   */
  private get cliHosted(): boolean {
    return engineStore.getSnapshot().terminalAvailable;
  }

  /** After a hot reload, puts the controls back where the developer left them. */
  private applySessionControlValues(): void {
    if (!this.cliHosted) {
      return;
    }
    // Read once: controls can arrive in several batches, and a save made
    // after the first must not lose what the later ones are still owed.
    this.sessionControls ??= loadSessionState().controls[window.location.pathname] ?? {};
    const state = engineStore.getSnapshot();
    const shared = this.sharedControlValues ?? {};
    for (const { id, key, value } of resolveControlValues(state.uiElements, this.sessionControls)) {
      if (!this.sessionApplied.has(key)) {
        this.sessionApplied.add(key);
        // A share link opened in this tab says what its controls are to be.
        if (!(key in shared) && engineStore.getUiValue(id) !== value) {
          this.setUiValue(id, value);
        }
      }
    }
  }

  private scheduleSessionSave(): void {
    if (!this.cliHosted || this.sessionSaveTimer !== null) {
      return;
    }
    // A slider drag changes a value on every frame; one write follows it.
    this.sessionSaveTimer = setTimeout(this.saveSessionControls, 150);
  }

  private saveSessionControls = (): void => {
    this.sessionSaveTimer = null;
    const state = engineStore.getSnapshot();
    if (state.uiElements.length === 0) {
      return;
    }
    const changed = captureControlValues(
      state.uiElements,
      (id) => engineStore.getUiValue(id),
      (id) => engineStore.getUiDefault(id),
    );
    // Values kept for controls that have not arrived yet stay kept.
    const owed = Object.entries(this.sessionControls ?? {}).filter(([key]) => !this.sessionApplied.has(key));
    saveSessionState({
      controls: {
        ...loadSessionState().controls,
        [window.location.pathname]: { ...Object.fromEntries(owed), ...changed },
      },
    });
  };

  /** Follows FastLED/cli's build stream: the toolbar badge, the error overlay, the hot reload. */
  private startBuildStream(): void {
    if (!this.cliHosted || this.closeBuildStream) {
      return;
    }
    this.closeBuildStream = openBuildStream({
      onOpen: () => {
        const first = engineStore.getBuild().status === 'idle';
        if (first) {
          engineStore.setBuild({ ...engineStore.getBuild(), status: 'live' });
        }
        // Also after a reconnect: events sent while the stream was down are gone.
        void this.seedBuildStatus(first);
      },
      onEvent: (event) => this.handleBuildEvent(event),
      onUnavailable: () => {
        this.closeBuildStream = null;
      },
    });
  }

  /**
   * The stream replays nothing, so a page that loads while a build runs, or
   * after one failed, asks once what the state is.
   */
  private async seedBuildStatus(first: boolean): Promise<void> {
    const eventsBefore = this.buildEvents;
    try {
      const response = await fetch('/build-status.json', { cache: 'no-store' });
      if (!response.ok) {
        return;
      }
      const body: unknown = await response.json();
      const status = typeof body === 'object' && body !== null ? (body as Record<string, unknown>).status : null;
      if (this.buildEvents !== eventsBefore) {
        return; // The stream has said something newer than this answer.
      }
      const build = engineStore.getBuild();
      const event = { ...(body as object), type: 'status' };
      // A cli that numbers its builds lets the page tell one success from the next.
      const rawId = (body as Record<string, unknown> | null)?.build;
      const id = typeof rawId === 'number' || typeof rawId === 'string' ? String(rawId) : null;
      const known = this.buildId;
      this.buildId = id;
      if (first) {
        // "success" is the build this page loaded.
        if ((status === 'compiling' || status === 'error') && build.status === 'live') {
          engineStore.setBuild(reduceBuildEvent(build, event));
        }
      } else if ((status === 'error' || status === 'compiling') && build.status !== status) {
        // A build started, or the one this page saw start failed, while the stream was down.
        engineStore.setBuild(reduceBuildEvent(build, event));
      } else if (status === 'success' && (build.status !== 'live' || (known !== null && id !== null && id !== known))) {
        // A build finished while the stream was down: the one this page saw
        // start, the retry of a failed one, or one it saw nothing of at all.
        this.handleBuildEvent(event);
      }
    } catch {
      // No status file: the stream alone will do.
    }
  }

  /** One event of the build stream. */
  handleBuildEvent(event: unknown): void {
    this.buildEvents += 1;
    engineStore.setBuild(reduceBuildEvent(engineStore.getBuild(), event));
    if (isRebuilt(event)) {
      this.requestBuildReload();
    }
  }

  /** The new build is on the server and this page still runs the old one: reload, losing nothing. */
  private requestBuildReload(): void {
    if (this.recorder.isRecording()) {
      // Reloading now would throw the footage away.
      this.reloadAfterRecording = true;
      engineStore.showToast('New build ready; the page reloads when the recording stops', 4000);
      return;
    }
    let saving = false;
    for (const save of this.beforeBuildReload) {
      saving = save() || saving;
    }
    if (saving) {
      // Recorded actions exist only in memory. Give their download a moment
      // to start, then look again: nothing is left to save the second time.
      engineStore.showToast('New build ready; recorded actions were saved to a file', 4000);
      setTimeout(() => this.requestBuildReload(), 500);
      return;
    }
    this.reloadForNewBuild();
  }

  private reloadForNewBuild(): void {
    if (this.sessionSaveTimer !== null) {
      clearTimeout(this.sessionSaveTimer);
      this.saveSessionControls();
    }
    window.location.reload();
  }

  /** A share link opened in a tab already showing the sketch changes only the fragment. */
  private onHashChange = (): void => {
    const shared = decodeShareHash(window.location.hash);
    if (!shared) {
      return;
    }
    this.sharedControlValues = shared;
    // Controls that have not arrived yet get their value when they do.
    this.sharedApplied = new Set();
    this.applySharedControlValues();
  };

  async setGfxMode(mode: GfxMode): Promise<void> {
    engineStore.setGfxMode(mode);
    const autoBloom = engineStore.getSnapshot().autoBloom;
    // Update URL query string cleanly without reloading the page.
    try {
      const url = new URL(window.location.href);
      url.searchParams.set('gfx', mode === 'tile' ? '0' : '1');
      window.history.replaceState(null, '', url.toString());
    } catch {
      // Ignore history restrictions in sandboxed frames.
    }

    if (this.renderOnMainThread) {
      this.rebuildMainRenderer(mode, autoBloom);
    } else if (this.worker && this.isWorkerActive) {
      try {
        await this.sendMessageWithResponse({ type: 'set_gfx_mode', payload: { mode, autoBloom } });
      } catch (error) {
        const msg = error instanceof Error ? error.message : String(error);
        engineStore.appendConsole('debug', 'error', `Renderer switch failed: ${msg}`);
      }
    }
    engineStore.showToast(`Renderer: ${mode === 'bloom' ? 'Bloom' : 'Tile (2D)'}`);
  }

  async setAutoBloom(enabled: boolean): Promise<void> {
    engineStore.setAutoBloom(enabled);
    if (this.renderOnMainThread) {
      if (this.mainRenderer && 'auto_bloom_enabled' in this.mainRenderer) {
        this.mainRenderer.auto_bloom_enabled = enabled;
      }
    } else if (this.worker && this.isWorkerActive) {
      try {
        await this.sendMessageWithResponse({ type: 'set_auto_bloom', payload: { enabled } });
      } catch (error) {
        const msg = error instanceof Error ? error.message : String(error);
        engineStore.appendConsole('debug', 'error', `Auto Bloom update failed: ${msg}`);
      }
    }
  }

  postAudioSamples(samples: Int16Array, timestamp: number): void {
    if (!this.worker || !this.isWorkerActive) {
      return;
    }
    const copy = new Int16Array(samples);
    this.worker.postMessage(
      {
        type: 'audio_samples',
        payload: {
          samples: copy.buffer,
          count: copy.length,
          timestamp,
        },
      },
      [copy.buffer],
    );
  }

  toggleRecording(): void {
    if (!this.canvas) {
      return;
    }
    if (this.recorder.isRecording()) {
      this.recorder.stop();
      engineStore.setRecording(false);
      engineStore.showToast('Recording saved');
      return;
    }
    try {
      const state = engineStore.getSnapshot();
      this.recorder.start(this.canvas, state.videoSettings, state.title, () => {
        engineStore.setRecording(false);
        if (this.reloadAfterRecording) {
          // A build finished during the recording. Give the download a moment
          // to start; a recording begun in that moment puts the reload off again.
          this.reloadAfterRecording = false;
          setTimeout(() => this.requestBuildReload(), 500);
        }
      });
      engineStore.setRecording(true);
      engineStore.showToast('Recording started');
    } catch (error) {
      const msg = error instanceof Error ? error.message : String(error);
      engineStore.showToast(msg, 3500);
    }
  }

  updateVideoSettings(settings: VideoSettings): void {
    engineStore.setVideoSettings(settings);
    engineStore.showToast('Video settings saved');
  }

  async exportSnapshot(): Promise<void> {
    if (!this.canvas) {
      return;
    }
    const state = engineStore.getSnapshot();
    const workerCapture = !this.renderOnMainThread && this.worker && this.isWorkerActive
      ? async (): Promise<Blob | null> => {
          const resp = (await this.sendMessageWithResponse({ type: 'fastled_test_capture' })) as {
            bytes?: ArrayBuffer;
          };
          return resp?.bytes ? new Blob([resp.bytes], { type: 'image/png' }) : null;
        }
      : undefined;

    const ok = await this.recorder.exportCanvasPng(this.canvas, state.title, workerCapture);
    engineStore.showToast(ok ? 'Frame PNG exported' : 'Unable to capture frame PNG');
  }

  dispose(): void {
    if (this.disposed) {
      return;
    }
    this.startId += 1;
    this.disposed = true;
    this.attaching = false;
    this.closeBuildStream?.();
    this.closeBuildStream = null;
    if (typeof window !== 'undefined') {
      window.removeEventListener('pagehide', this.onPageHide);
      if (this.uiFlushRafId !== null) {
        window.cancelAnimationFrame(this.uiFlushRafId);
        this.uiFlushRafId = null;
      }
      if (this.mainFrameRafId !== null) {
        window.cancelAnimationFrame(this.mainFrameRafId);
        this.mainFrameRafId = null;
      }
    }
    this.pendingMainFrame = null;
    this.recorder.stop();
    this.audio.dispose();
    this.mainRenderer?.dispose();
    this.mainRenderer = null;
    this.releaseWorker('Runtime disposed');
  }

  private releaseWorker(reason: string): void {
    for (const entry of this.pending.values()) {
      clearTimeout(entry.timer);
      entry.reject(new Error(reason));
    }
    this.pending.clear();
    this.worker?.terminate();
    this.worker = null;
    this.isWorkerActive = false;
    this.assetsInstalled = false;
    // Meant for this sketch, not for the next one.
    this.queuedUiChanges = {};
    this.setSketchReady(false);
  }

  private setSketchReady(ready: boolean): void {
    this.isSketchReady = ready;
    // `false` is sent even if startup never got as far as `true`.
    fastLEDEvents.emit('sketch:ready', { ready });
  }
}

export const fastledRuntime = new FastLEDRuntime();
