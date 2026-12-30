/**
 * Reactive low-frequency state store for React via useSyncExternalStore.
 *
 * INVARIANT: The 60 FPS LED frame loop NEVER triggers store notifications.
 * Only UI schema updates, user input and playback/renderer toggles notify the
 * main listeners.
 *
 * Sketch logs, the log view settings, telemetry and the JSON inspector's events
 * each have their own subscription (`subscribeConsole`, `subscribeLogView`,
 * `subscribePerf`, `subscribeInspector`), so a sketch that prints every frame
 * re-renders the log view and nothing else.
 */

import { IDENTITY_VIEW } from './ledLayout.ts';
import { INITIAL_BUILD_STATE, type BuildState } from './buildStream.ts';
import { ConsoleLog } from './consoleLog.ts';

import type {
  AudioState,
  Backdrop,
  ChromeState,
  Theme,
  ConsoleChannel,
  ConsoleLevel,
  ConsoleSnapshot,
  EngineState,
  GfxMode,
  InspectorState,
  JsonInspectorEvent,
  LogFilter,
  LogMode,
  LogTimestampMode,
  LogViewState,
  PerfStats,
  StripInfo,
  UIElement,
  UIValue,
  VideoSettings,
  WorkerCapabilities,
  ViewportState,
} from './types.ts';

const VIDEO_SETTINGS_STORAGE_KEY = 'fastled.videoSettings.v1';
const LOG_VIEW_STORAGE_KEY = 'fastled.logView.v1';
const VIEWPORT_STORAGE_KEY = 'fastled.viewport.v1';
const CHROME_STORAGE_KEY = 'fastled.chrome.v1';

export const INSPECTOR_MIN_WIDTH = 260;
export const INSPECTOR_MAX_WIDTH = 480;
export const INSPECTOR_DEFAULT_WIDTH = 340;

export const THEMES: ReadonlyArray<{ id: Theme; label: string }> = [
  { id: 'dark', label: 'Dark Studio' },
  { id: 'contrast', label: 'High-Contrast' },
  { id: 'light', label: 'Light' },
];

const DEFAULT_CHROME: ChromeState = {
  inspectorWidth: INSPECTOR_DEFAULT_WIDTH,
  inspectorCollapsed: false,
  theme: 'dark',
};

function sanitizeChrome(raw: Partial<Record<keyof ChromeState, unknown>>, base: ChromeState): ChromeState {
  const width = typeof raw.inspectorWidth === 'number' && Number.isFinite(raw.inspectorWidth)
    ? raw.inspectorWidth
    : base.inspectorWidth;
  return {
    inspectorWidth: Math.round(Math.min(INSPECTOR_MAX_WIDTH, Math.max(INSPECTOR_MIN_WIDTH, width))),
    inspectorCollapsed:
      typeof raw.inspectorCollapsed === 'boolean' ? raw.inspectorCollapsed : base.inspectorCollapsed,
    theme: THEMES.find((t) => t.id === raw.theme)?.id ?? base.theme,
  };
}

function loadPersistedChrome(): ChromeState {
  if (typeof window === 'undefined') {
    return { ...DEFAULT_CHROME };
  }
  try {
    const parsed = JSON.parse(window.localStorage.getItem(CHROME_STORAGE_KEY) ?? '{}') as Partial<ChromeState>;
    return sanitizeChrome(parsed ?? {}, DEFAULT_CHROME);
  } catch {
    return { ...DEFAULT_CHROME };
  }
}

function applyTheme(theme: Theme): void {
  if (typeof document !== 'undefined') {
    document.documentElement.dataset.theme = theme;
  }
}
const PLAYBACK_STORAGE_KEY = 'fastled.playback.v1';

/** Target frame rates the transport offers; 0 is uncapped. 60 is normal speed. */
export const FRAME_RATE_CHOICES: readonly number[] = [15, 30, 60, 120, 0];
export const DEFAULT_FRAME_RATE = 60;

/** The frame rate is kept for the browser session, not across sessions. */
function loadSessionFrameRate(): number {
  if (typeof window === 'undefined') {
    return DEFAULT_FRAME_RATE;
  }
  try {
    const raw = window.sessionStorage.getItem(PLAYBACK_STORAGE_KEY);
    const parsed = raw ? (JSON.parse(raw) as { frameRate?: unknown }) : null;
    const rate = parsed?.frameRate;
    return typeof rate === 'number' && FRAME_RATE_CHOICES.includes(rate) ? rate : DEFAULT_FRAME_RATE;
  } catch {
    return DEFAULT_FRAME_RATE;
  }
}

function persistSessionFrameRate(frameRate: number): void {
  if (typeof window === 'undefined') {
    return;
  }
  try {
    window.sessionStorage.setItem(PLAYBACK_STORAGE_KEY, JSON.stringify({ frameRate }));
  } catch {
    // Ignore storage restrictions.
  }
}
const MAX_INSPECTOR_EVENTS = 250;

const EMPTY_PERF: PerfStats = {
  fps: 0,
  renderFps: 0,
  frameTimeMs: 0,
  frameCount: 0,
  loopMs: 0,
  renderMs: 0,
  transferMs: 0,
  droppedFrames: 0,
  currentMilliamps: 0,
};

export const DEFAULT_VIDEO_SETTINGS: VideoSettings = {
  videoCodec: 'video/mp4;codecs=avc1.42E01E',
  videoBitrate: 8,
  audioCodec: 'aac',
  audioBitrate: 128,
  fps: 60,
};

function loadPersistedVideoSettings(): VideoSettings {
  if (typeof window === 'undefined') {
    return { ...DEFAULT_VIDEO_SETTINGS };
  }
  try {
    const raw = window.localStorage.getItem(VIDEO_SETTINGS_STORAGE_KEY);
    if (!raw) {
      return { ...DEFAULT_VIDEO_SETTINGS };
    }
    const parsed = JSON.parse(raw) as Partial<VideoSettings>;
    return {
      videoCodec: typeof parsed.videoCodec === 'string' ? parsed.videoCodec : DEFAULT_VIDEO_SETTINGS.videoCodec,
      videoBitrate:
        typeof parsed.videoBitrate === 'number' && Number.isFinite(parsed.videoBitrate)
          ? parsed.videoBitrate
          : DEFAULT_VIDEO_SETTINGS.videoBitrate,
      audioCodec: typeof parsed.audioCodec === 'string' ? parsed.audioCodec : DEFAULT_VIDEO_SETTINGS.audioCodec,
      audioBitrate:
        typeof parsed.audioBitrate === 'number' && Number.isFinite(parsed.audioBitrate)
          ? parsed.audioBitrate
          : DEFAULT_VIDEO_SETTINGS.audioBitrate,
      fps: typeof parsed.fps === 'number' && Number.isFinite(parsed.fps) ? parsed.fps : DEFAULT_VIDEO_SETTINGS.fps,
    };
  } catch {
    return { ...DEFAULT_VIDEO_SETTINGS };
  }
}

function persistVideoSettings(settings: VideoSettings): void {
  if (typeof window === 'undefined') {
    return;
  }
  try {
    window.localStorage.setItem(VIDEO_SETTINGS_STORAGE_KEY, JSON.stringify(settings));
  } catch {
    // Ignore storage quota or private-mode restrictions.
  }
}

export const LOG_DOCK_MIN_HEIGHT = 120;
export const LOG_DOCK_DEFAULT_HEIGHT = 230;
/** The dock may take at most this share of the viewport height. */
export const LOG_DOCK_MAX_VIEWPORT_FRACTION = 0.55;
export const LOG_HUD_MIN_OPACITY = 0.25;
export const LOG_HUD_MAX_OPACITY = 0.95;
export const LOG_HUD_LINE_CHOICES: readonly number[] = [6, 12, 24];

export const DEFAULT_LOG_VIEW: LogViewState = {
  mode: 'hidden',
  dockHeight: LOG_DOCK_DEFAULT_HEIGHT,
  hudOpacity: 0.72,
  hudLines: 12,
  hudAutoFade: false,
  hudPinned: false,
  timestamps: 'off',
  filter: 'serial',
  query: '',
  regex: false,
};

const LOG_MODES: readonly LogMode[] = ['hidden', 'dock', 'hud'];
const LOG_FILTERS: readonly LogFilter[] = ['all', 'serial', 'warn', 'error', 'engine'];
const LOG_TIMESTAMP_MODES: readonly LogTimestampMode[] = ['off', 'relative', 'clock'];

function clamp(value: number, min: number, max: number): number {
  return Math.max(min, Math.min(max, value));
}

export function maxLogDockHeight(): number {
  if (typeof window === 'undefined') {
    return 480;
  }
  return Math.max(LOG_DOCK_MIN_HEIGHT, Math.floor(window.innerHeight * LOG_DOCK_MAX_VIEWPORT_FRACTION));
}

/** Returns a complete, in-range log view from stored or caller-supplied fields. */
function sanitizeLogView(raw: Partial<LogViewState>, base: LogViewState): LogViewState {
  const num = (value: unknown, fallback: number): number =>
    typeof value === 'number' && Number.isFinite(value) ? value : fallback;
  const hudLines = num(raw.hudLines, base.hudLines);
  return {
    mode: LOG_MODES.includes(raw.mode as LogMode) ? (raw.mode as LogMode) : base.mode,
    dockHeight: Math.round(clamp(num(raw.dockHeight, base.dockHeight), LOG_DOCK_MIN_HEIGHT, maxLogDockHeight())),
    hudOpacity: clamp(num(raw.hudOpacity, base.hudOpacity), LOG_HUD_MIN_OPACITY, LOG_HUD_MAX_OPACITY),
    hudLines: LOG_HUD_LINE_CHOICES.includes(hudLines) ? hudLines : base.hudLines,
    hudAutoFade: typeof raw.hudAutoFade === 'boolean' ? raw.hudAutoFade : base.hudAutoFade,
    hudPinned: typeof raw.hudPinned === 'boolean' ? raw.hudPinned : base.hudPinned,
    timestamps: LOG_TIMESTAMP_MODES.includes(raw.timestamps as LogTimestampMode)
      ? (raw.timestamps as LogTimestampMode)
      : base.timestamps,
    filter: LOG_FILTERS.includes(raw.filter as LogFilter) ? (raw.filter as LogFilter) : base.filter,
    query: typeof raw.query === 'string' ? raw.query : base.query,
    regex: typeof raw.regex === 'boolean' ? raw.regex : base.regex,
  };
}

function loadPersistedLogView(): LogViewState {
  if (typeof window === 'undefined') {
    return { ...DEFAULT_LOG_VIEW };
  }
  try {
    const raw = window.localStorage.getItem(LOG_VIEW_STORAGE_KEY);
    if (!raw) {
      return { ...DEFAULT_LOG_VIEW };
    }
    const parsed = JSON.parse(raw) as Partial<LogViewState>;
    // The search box and the overlay pin are for the moment, not for next time.
    return sanitizeLogView({ ...parsed, query: '', regex: false, hudPinned: false }, DEFAULT_LOG_VIEW);
  } catch {
    return { ...DEFAULT_LOG_VIEW };
  }
}

function persistLogView(view: LogViewState): void {
  if (typeof window === 'undefined') {
    return;
  }
  try {
    const { mode, dockHeight, hudOpacity, hudLines, hudAutoFade, timestamps, filter } = view;
    window.localStorage.setItem(
      LOG_VIEW_STORAGE_KEY,
      JSON.stringify({ mode, dockHeight, hudOpacity, hudLines, hudAutoFade, timestamps, filter }),
    );
  } catch {
    // Ignore storage quota or private-mode restrictions.
  }
}

export const BACKDROPS: ReadonlyArray<{ id: Backdrop; label: string }> = [
  { id: 'black', label: 'Pure Black' },
  { id: 'studio', label: 'Dark Studio' },
  { id: 'grid', label: 'Subtle Grid' },
  { id: 'ambient', label: 'Dim Ambient' },
];

const DEFAULT_VIEWPORT: ViewportState = {
  ...IDENTITY_VIEW,
  inspector: false,
  overlay: false,
  backdrop: 'black',
};

/** Only the backdrop is kept: zoom and the debugging aids start off each visit. */
function loadPersistedViewport(): ViewportState {
  if (typeof window === 'undefined') {
    return { ...DEFAULT_VIEWPORT };
  }
  try {
    const parsed = JSON.parse(window.localStorage.getItem(VIEWPORT_STORAGE_KEY) ?? '{}') as { backdrop?: unknown };
    const backdrop = BACKDROPS.find((b) => b.id === parsed.backdrop)?.id ?? DEFAULT_VIEWPORT.backdrop;
    return { ...DEFAULT_VIEWPORT, backdrop };
  } catch {
    return { ...DEFAULT_VIEWPORT };
  }
}

function persistViewport(view: ViewportState): void {
  if (typeof window === 'undefined') {
    return;
  }
  try {
    window.localStorage.setItem(VIEWPORT_STORAGE_KEY, JSON.stringify({ backdrop: view.backdrop }));
  } catch {
    // Ignore storage quota or private-mode restrictions.
  }
}

function detectInitialGfxMode(): GfxMode {
  if (typeof window === 'undefined') {
    return 'bloom';
  }
  const params = new URLSearchParams(window.location.search);
  return params.get('gfx') === '0' ? 'tile' : 'bloom';
}

type Listener = () => void;

export class FastLEDEngineStore {
  private state: EngineState;
  private readonly listeners = new Set<Listener>();
  private readonly uiValueListeners = new Map<string, Set<Listener>>();
  private readonly consoleLog = new ConsoleLog();
  private logView: LogViewState = loadPersistedLogView();
  private readonly logViewListeners = new Set<Listener>();
  private viewport: ViewportState = loadPersistedViewport();
  private chrome: ChromeState = loadPersistedChrome();
  private readonly chromeListeners = new Set<Listener>();
  /** The first value each control arrived with: what Reset goes back to. */
  private uiDefaults: Record<string, UIValue> = {};
  private readonly viewportListeners = new Set<Listener>();
  private perf: PerfStats = { ...EMPTY_PERF };
  private readonly perfListeners = new Set<Listener>();
  private build: BuildState = INITIAL_BUILD_STATE;
  private readonly buildListeners = new Set<Listener>();
  private recordingStartedAt = 0;
  private inspector: InspectorState = { events: [], paused: false };
  private readonly inspectorListeners = new Set<Listener>();
  private nextInspectorId = 1;
  private pendingUiChanges: Record<string, UIValue> = {};
  private toastTimer: ReturnType<typeof setTimeout> | null = null;

  constructor() {
    applyTheme(this.chrome.theme);
    this.state = {
      status: 'booting',
      errorMessage: null,
      running: false,
      frameRate: loadSessionFrameRate(),
      canvasEpoch: 0,
      title: 'FastLED',
      description: '',
      gfxMode: detectInitialGfxMode(),
      autoBloom: true,
      renderOnMainThread: false,
      capabilities: {
        offscreenCanvas: false,
        sharedArrayBuffer: false,
        transferableObjects: false,
        webgl2: false,
      },
      strips: [],
      uiElements: [],
      uiValues: {},
      recording: false,
      recordingSupported: typeof MediaRecorder !== 'undefined',
      videoSettings: loadPersistedVideoSettings(),
      audio: {
        source: 'none',
        playing: false,
        fileName: null,
        currentTime: 0,
        duration: 0,
        level: 0,
        error: null,
      },
      terminalAvailable: false,
      toast: null,
    };
    this.consoleLog.setUnreadTracking(this.logView.mode === 'hidden');
  }

  subscribe = (listener: Listener): (() => void) => {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  };

  getSnapshot = (): EngineState => this.state;

  subscribeUiValue(id: string | number, listener: Listener): () => void {
    const key = String(id);
    let set = this.uiValueListeners.get(key);
    if (!set) {
      set = new Set<Listener>();
      this.uiValueListeners.set(key, set);
    }
    set.add(listener);
    return () => {
      const current = this.uiValueListeners.get(key);
      if (!current) return;
      current.delete(listener);
      if (current.size === 0) {
        this.uiValueListeners.delete(key);
      }
    };
  }

  getUiValue(id: string | number): UIValue | undefined {
    return this.state.uiValues[String(id)];
  }

  private notifyUiValue(key: string): void {
    const set = this.uiValueListeners.get(key);
    if (!set) return;
    for (const listener of set) {
      listener();
    }
  }

  private update(patch: Partial<EngineState>): void {
    this.state = { ...this.state, ...patch };
    for (const listener of this.listeners) {
      listener();
    }
  }

  setStatus(status: EngineState['status'], errorMessage: string | null = null): void {
    this.update({ status, errorMessage });
  }

  setRunning(running: boolean): void {
    if (this.state.running === running) {
      return;
    }
    this.update({ running });
  }

  setFrameRate(frameRate: number): void {
    if (!FRAME_RATE_CHOICES.includes(frameRate) || this.state.frameRate === frameRate) {
      return;
    }
    persistSessionFrameRate(frameRate);
    this.update({ frameRate });
  }

  /**
   * Returns the store to its pre-setup() state for a sketch restart. The log
   * is kept, and so are the user's renderer, video and log-view choices.
   */
  resetSketch(): void {
    this.pendingUiChanges = {};
    this.uiDefaults = {};
    this.setPerf({ ...EMPTY_PERF });
    this.update({
      status: 'booting',
      errorMessage: null,
      running: false,
      strips: [],
      uiElements: [],
      uiValues: {},
      canvasEpoch: this.state.canvasEpoch + 1,
    });
  }

  setCapabilities(capabilities: WorkerCapabilities, renderOnMainThread: boolean): void {
    this.update({ capabilities, renderOnMainThread });
  }

  setGfxMode(gfxMode: GfxMode): void {
    if (this.state.gfxMode === gfxMode) {
      return;
    }
    this.update({ gfxMode });
  }

  setAutoBloom(autoBloom: boolean): void {
    if (this.state.autoBloom === autoBloom) {
      return;
    }
    this.update({ autoBloom });
  }

  setTerminalAvailable(terminalAvailable: boolean): void {
    if (this.state.terminalAvailable === terminalAvailable) {
      return;
    }
    this.update({ terminalAvailable });
  }

  subscribePerf = (listener: Listener): (() => void) => {
    this.perfListeners.add(listener);
    return () => {
      this.perfListeners.delete(listener);
    };
  };

  getPerf = (): PerfStats => this.perf;

  setPerf(perf: PerfStats): void {
    this.perf = perf;
    for (const listener of this.perfListeners) {
      listener();
    }
  }

  /** `performance.now()` when the current recording began. */
  getRecordingStartedAt = (): number => this.recordingStartedAt;

  setRecording(recording: boolean): void {
    if (this.state.recording === recording) {
      return;
    }
    this.recordingStartedAt = performance.now();
    this.update({ recording });
  }

  setVideoSettings(settings: VideoSettings): void {
    persistVideoSettings(settings);
    this.update({ videoSettings: { ...settings } });
  }

  resetVideoSettings(): VideoSettings {
    const defaults = { ...DEFAULT_VIDEO_SETTINGS };
    persistVideoSettings(defaults);
    this.update({ videoSettings: defaults });
    return defaults;
  }

  updateAudio(patch: Partial<AudioState>): void {
    this.update({ audio: { ...this.state.audio, ...patch } });
  }

  showToast(message: string, durationMs = 2200): void {
    if (this.toastTimer !== null) {
      clearTimeout(this.toastTimer);
    }
    this.update({ toast: message });
    this.toastTimer = setTimeout(() => {
      this.toastTimer = null;
      this.update({ toast: null });
    }, durationMs);
  }

  addStrip(strip: StripInfo): void {
    const exists = this.state.strips.some((s) => s.id === strip.id);
    const strips = exists
      ? this.state.strips.map((s) => (s.id === strip.id ? strip : s))
      : [...this.state.strips, strip];
    this.update({ strips });
  }

  addUiElements(elements: ReadonlyArray<UIElement>): void {
    if (!Array.isArray(elements) || elements.length === 0) {
      return;
    }

    this.recordInspectorEvent('in', elements);

    let title = this.state.title;
    let description = this.state.description;
    const byId = new Map<string, UIElement>();
    for (const existing of this.state.uiElements) {
      byId.set(String(existing.id), existing);
    }
    const nextValues: Record<string, UIValue> = { ...this.state.uiValues };

    for (const raw of elements) {
      if (!raw || typeof raw !== 'object') {
        continue;
      }
      if (raw.type === 'title') {
        const nextTitle = (raw.text ?? raw.name ?? '').trim();
        if (nextTitle) {
          title = nextTitle;
          if (typeof document !== 'undefined') {
            document.title = nextTitle;
          }
        }
        continue;
      }
      if (raw.type === 'description') {
        const nextDesc = (raw.text ?? '').trim();
        if (nextDesc) {
          description = nextDesc;
        }
        continue;
      }

      const key = String(raw.id);
      const prev = byId.get(key);
      byId.set(key, raw);
      if (!(key in this.uiDefaults) && 'value' in raw && raw.value !== undefined) {
        this.uiDefaults[key] = raw.type === 'checkbox' ? Boolean(raw.value) : raw.value;
      }

      if (raw.type === 'slider' || raw.type === 'number' || raw.type === 'dropdown') {
        const prevVal = prev && 'value' in prev ? prev.value : undefined;
        if (!(key in nextValues) || prevVal !== raw.value) {
          nextValues[key] = raw.value;
        }
      } else if (raw.type === 'checkbox') {
        const prevVal = prev && prev.type === 'checkbox' ? Boolean(prev.value) : undefined;
        const nextVal = Boolean(raw.value);
        if (!(key in nextValues) || prevVal !== nextVal) {
          nextValues[key] = nextVal;
        }
      } else if (raw.type === 'button') {
        const prevVal =
          prev && prev.type === 'button' ? Boolean(prev.pressed ?? prev.value ?? false) : undefined;
        const nextVal = Boolean(raw.pressed ?? raw.value ?? false);
        if (!(key in nextValues) || prevVal !== nextVal) {
          nextValues[key] = nextVal;
        }
      }
    }

    this.update({
      title,
      description,
      uiElements: Array.from(byId.values()),
      uiValues: nextValues,
    });
    for (const key of Object.keys(nextValues)) {
      this.notifyUiValue(key);
    }
  }

  setUiValue(id: string | number, value: UIValue): Record<string, UIValue> {
    const key = String(id);
    this.pendingUiChanges[key] = value;
    // Update the control's value and notify ONLY subscribers for this control
    // ID so dragging a slider runs at full display frame rate without forcing
    // a full React tree re-render of Toolbar, CanvasViewport, or sibling cards.
    this.state.uiValues[key] = value;
    this.notifyUiValue(key);
    return { [key]: value };
  }

  consumePendingUiChanges(): Record<string, UIValue> | null {
    const keys = Object.keys(this.pendingUiChanges);
    if (keys.length === 0) {
      return null;
    }
    const out = this.pendingUiChanges;
    this.pendingUiChanges = {};
    return out;
  }

  subscribeConsole = (listener: Listener): (() => void) => this.consoleLog.subscribe(listener);

  getConsoleSnapshot = (): ConsoleSnapshot => this.consoleLog.getSnapshot();

  /** Queues a log line; subscribers see it on the next animation frame. */
  appendConsole(channel: ConsoleChannel, level: ConsoleLevel, text: string): void {
    this.consoleLog.append(channel, level, text);
  }

  /** Commits queued log lines immediately instead of on the next frame. */
  flushConsole(): void {
    this.consoleLog.flush();
  }

  clearConsole(channel?: ConsoleChannel): void {
    this.consoleLog.clear(channel);
  }

  subscribeLogView = (listener: Listener): (() => void) => {
    this.logViewListeners.add(listener);
    return () => {
      this.logViewListeners.delete(listener);
    };
  };

  getLogView = (): LogViewState => this.logView;

  setLogView(patch: Partial<LogViewState>): void {
    const next = sanitizeLogView({ ...this.logView, ...patch }, this.logView);
    const keys = Object.keys(next) as Array<keyof LogViewState>;
    if (keys.every((key) => next[key] === this.logView[key])) {
      return;
    }
    this.logView = next;
    persistLogView(next);
    this.consoleLog.setUnreadTracking(next.mode === 'hidden');
    for (const listener of this.logViewListeners) {
      listener();
    }
  }

  /** The value a control had when the sketch created it. */
  getUiDefault = (id: string | number): UIValue | undefined => this.uiDefaults[String(id)];

  /** The build status has its own listeners: compiler output arrives line by line. */
  subscribeBuild = (listener: Listener): (() => void) => {
    this.buildListeners.add(listener);
    return () => {
      this.buildListeners.delete(listener);
    };
  };

  getBuild = (): BuildState => this.build;

  setBuild(build: BuildState): void {
    if (build === this.build) {
      return;
    }
    this.build = build;
    for (const listener of this.buildListeners) {
      listener();
    }
  }

  subscribeChrome = (listener: Listener): (() => void) => {
    this.chromeListeners.add(listener);
    return () => {
      this.chromeListeners.delete(listener);
    };
  };

  getChrome = (): ChromeState => this.chrome;

  setChrome(patch: Partial<ChromeState>): void {
    const next = sanitizeChrome({ ...this.chrome, ...patch }, this.chrome);
    const keys = Object.keys(next) as Array<keyof ChromeState>;
    if (keys.every((key) => next[key] === this.chrome[key])) {
      return;
    }
    this.chrome = next;
    applyTheme(next.theme);
    try {
      window.localStorage.setItem(CHROME_STORAGE_KEY, JSON.stringify(next));
    } catch {
      // Ignore storage quota or private-mode restrictions.
    }
    for (const listener of this.chromeListeners) {
      listener();
    }
  }

  subscribeViewport = (listener: Listener): (() => void) => {
    this.viewportListeners.add(listener);
    return () => {
      this.viewportListeners.delete(listener);
    };
  };

  getViewport = (): ViewportState => this.viewport;

  /** Pan and zoom arrive already clamped to the frame by the caller. */
  setViewport(patch: Partial<ViewportState>): void {
    const next: ViewportState = { ...this.viewport, ...patch };
    if (!BACKDROPS.some((b) => b.id === next.backdrop)) {
      next.backdrop = this.viewport.backdrop;
    }
    const keys = Object.keys(next) as Array<keyof ViewportState>;
    if (keys.every((key) => next[key] === this.viewport[key])) {
      return;
    }
    const backdropChanged = next.backdrop !== this.viewport.backdrop;
    this.viewport = next;
    if (backdropChanged) {
      persistViewport(next);
    }
    for (const listener of this.viewportListeners) {
      listener();
    }
  }

  /** Shows the given log view, or hides the logs if it is already showing. */
  toggleLogMode(mode: Exclude<LogMode, 'hidden'>): void {
    this.setLogView({ mode: this.logView.mode === mode ? 'hidden' : mode });
  }

  /** The JSON inspector has its own listeners: a slider drag adds an event per frame. */
  subscribeInspector = (listener: Listener): (() => void) => {
    this.inspectorListeners.add(listener);
    return () => {
      this.inspectorListeners.delete(listener);
    };
  };

  getInspector = (): InspectorState => this.inspector;

  private updateInspector(patch: Partial<InspectorState>): void {
    this.inspector = { ...this.inspector, ...patch };
    for (const listener of this.inspectorListeners) {
      listener();
    }
  }

  recordInspectorEvent(direction: 'in' | 'out', payload: unknown): void {
    const { events, paused } = this.inspector;
    if (paused) {
      return;
    }
    const event: JsonInspectorEvent = {
      id: this.nextInspectorId++,
      direction,
      timestamp: Date.now(),
      payload,
    };
    this.updateInspector({ events: [...events.slice(-(MAX_INSPECTOR_EVENTS - 1)), event] });
  }

  setInspectorPaused(paused: boolean): void {
    this.updateInspector({ paused });
  }

  clearInspectorEvents(): void {
    this.updateInspector({ events: [] });
  }
}

export const engineStore = new FastLEDEngineStore();
