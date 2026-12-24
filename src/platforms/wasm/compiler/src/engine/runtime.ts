/**
 * Strict TypeScript FastLED WASM runtime orchestrator.
 *
 * Bridges the background Web Worker, main-thread fallback renderer (WebKit2GTK),
 * WebAudio engine, MediaRecorder, and reactive engineStore while maintaining
 * compatibility with FastLED/cli's `--test` / `--check` hooks
 * (`window.fastLEDWorkerManager` and `window.fastLEDEvents`).
 */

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

async function fetchJsonOptional<T>(url: string): Promise<T | null> {
  try {
    const resp = await fetch(url, { cache: 'no-store' });
    if (!resp.ok) {
      return null;
    }
    return (await resp.json()) as T;
  } catch {
    return null;
  }
}

async function fetchBytesWithFallback(candidates: string[]): Promise<Uint8Array | null> {
  for (const url of candidates) {
    try {
      const resp = await fetch(url);
      if (resp.ok) {
        return new Uint8Array(await resp.arrayBuffer());
      }
    } catch {
      // Try next candidate URL.
    }
  }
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
      | Record<string, { url?: string; fallback?: string; size?: number }>
    >('./asset_manifest.json'),
  ]);

  const byPath = new Map<string, string[]>();
  const addLocalList = (list: Array<{ path: string; size?: number }>): void => {
    for (const item of list) {
      if (!item || typeof item.path !== 'string') continue;
      const cleanPath = item.path.replace(/^\/+/, '');
      if (!cleanPath) continue;
      if (!byPath.has(item.path)) {
        byPath.set(item.path, [`./${cleanPath}`]);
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
        const entry = meta as { url?: unknown; fallback?: unknown };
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
          byPath.set(assetPath, candidates);
        }
      }
    }
  }

  if (byPath.size === 0) {
    return [];
  }

  const loaded: AssetManifestEntry[] = [];
  for (const [assetPath, candidates] of byPath.entries()) {
    const bytes = await fetchBytesWithFallback(candidates);
    if (bytes) {
      loaded.push({ path: assetPath, size: bytes.byteLength, data: bytes });
    }
  }
  return loaded;
}

export class FastLEDRuntime {
  public worker: Worker | null = null;
  public isWorkerActive = false;
  public renderOnMainThread = false;
  public readonly capabilities: WorkerCapabilities;
  public readonly audio: FastLEDAudioEngine;

  private canvas: HTMLCanvasElement | null = null;
  private mainRenderer: RendererBackend | null = null;
  private lastScreenMaps: ScreenMapDict = {};
  private readonly pending = new Map<string, PendingMessage>();
  private messageCounter = 0;
  private readonly recorder = new VideoRecorderController();
  private mainRenderTimes: number[] = [];
  private lastPerfEmit = 0;
  private disposed = false;
  private attaching = false;
  private queuedUiChanges: Record<string, UIValue> = {};
  private uiFlushRafId: number | null = null;
  private pendingMainFrame: Record<string, unknown> | null = null;
  private mainFrameRafId: number | null = null;
  private readonly onPageHide = (): void => this.dispose();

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

      // Detect whether FastLED/cli hosts this page (injects meta tag, global flag,
      // or ?terminal=1 query parameter).
      const hasMeta = Boolean(document.querySelector('meta[name="fastled-terminal"][content="1"]'));
      const hasFlag = Boolean(win.__fastled_cli_host);
      const hasQuery = new URLSearchParams(window.location.search).get('terminal') === '1';
      if (hasMeta || hasFlag || hasQuery) {
        engineStore.setTerminalAvailable(true);
      }
    }
  }

  async attachCanvas(canvas: HTMLCanvasElement): Promise<void> {
    if (this.attaching || (this.canvas === canvas && this.isWorkerActive)) {
      return;
    }
    this.attaching = true;
    this.canvas = canvas;
    this.disposed = false;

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
            frameRate: 60,
            urlParams,
            gfxMode: state.gfxMode,
            autoBloom: state.autoBloom,
            baseUrl: new URL('./', window.location.href).href,
          },
        },
        transfer,
        30_000,
      )) as { success?: boolean };

      if (this.disposed) return;
      if (!initResp?.success) {
        throw new Error('Worker initialization did not succeed.');
      }

      await this.sendMessageWithResponse({ type: 'ping', payload: {} }, [], 10_000);
      if (this.disposed) return;
      this.isWorkerActive = true;

      fastLEDEvents.emit('worker:initialized', {
        mode: 'background_worker',
        capabilities: this.capabilities,
        renderOnMainThread: this.renderOnMainThread,
      });

      const assets = await loadAssetEntries();
      if (this.disposed) return;
      if (assets.length > 0) {
        const fileTransfer: Transferable[] = [];
        const payloadFiles = assets.map((entry) => {
          if (entry.data) {
            fileTransfer.push(entry.data.buffer);
          }
          return { path: entry.path, size: entry.size ?? entry.data?.byteLength ?? 0, data: entry.data };
        });
        await this.sendMessageWithResponse({ type: 'load_files', payload: { files: payloadFiles } }, fileTransfer, 20_000);
        if (this.disposed) return;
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
        if (this.disposed) return;
      }

      await this.sendMessageWithResponse({ type: 'start', payload: {} }, [], 20_000);
      if (this.disposed) return;
      engineStore.setStatus('ready', null);
      engineStore.setRunning(true);
    } catch (error) {
      if (this.disposed) return;
      const message = error instanceof Error ? error.message : String(error);
      engineStore.appendConsole('debug', 'error', `Startup failed: ${message}`);
      engineStore.setStatus('error', message);
    } finally {
      this.attaching = false;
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
        }
        break;
      }
      case 'stderr': {
        const text = String(data.payload?.text ?? '');
        if (text) {
          engineStore.appendConsole('serial', 'error', text);
        }
        break;
      }
      case 'debug_log': {
        const levelRaw = String(data.payload?.level ?? 'LOG').toLowerCase();
        const level = levelRaw === 'error' ? 'error' : levelRaw === 'warn' ? 'warn' : 'log';
        const mod = String(data.payload?.module ?? 'WORKER');
        const msg = String(data.payload?.message ?? '');
        engineStore.appendConsole('debug', level, `[${mod}] ${msg}`);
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
        engineStore.setPerf({
          fps: loopFps,
          renderFps,
          frameTimeMs,
          frameCount,
        });
        break;
      }
      case 'animation_started': {
        engineStore.setRunning(true);
        break;
      }
      case 'animation_stopped': {
        engineStore.setRunning(false);
        break;
      }
      case 'error': {
        const msg = String(data.payload?.message ?? data.error ?? 'Worker error');
        engineStore.appendConsole('debug', 'error', msg);
        break;
      }
      default:
        break;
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
        this.mainRenderer?.updateCanvas(frameData);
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
    if (!this.worker || !this.isWorkerActive) {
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

  setUiValue(id: string | number, value: UIValue, immediate = false): void {
    const key = String(id);
    engineStore.setUiValue(id, value);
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
  }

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
          const resp = (await this.sendMessageWithResponse({ type: 'fastled_test_capture' }, [], 5000)) as {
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
    this.disposed = true;
    this.attaching = false;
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
    this.queuedUiChanges = {};
    this.pendingMainFrame = null;
    this.recorder.stop();
    this.audio.dispose();
    this.mainRenderer?.dispose();
    this.mainRenderer = null;
    for (const entry of this.pending.values()) {
      clearTimeout(entry.timer);
      entry.reject(new Error('Runtime disposed'));
    }
    this.pending.clear();
    this.worker?.terminate();
    this.worker = null;
    this.isWorkerActive = false;
  }
}

export const fastledRuntime = new FastLEDRuntime();
