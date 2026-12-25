/**
 * Reactive low-frequency state store for React via useSyncExternalStore.
 *
 * INVARIANT: The 60 FPS LED frame loop NEVER triggers store notifications.
 * Only UI schema updates, user input, playback/renderer toggles, serial/debug
 * logs, inspector events, and throttled (~2-4 Hz) telemetry notify listeners.
 */

import type {
  AudioState,
  ConsoleEntry,
  EngineState,
  GfxMode,
  JsonInspectorEvent,
  PerfStats,
  StripInfo,
  UIElement,
  UIValue,
  VideoSettings,
  WorkerCapabilities,
} from './types.ts';

const VIDEO_SETTINGS_STORAGE_KEY = 'fastled.videoSettings.v1';
const MAX_CONSOLE_LINES = 500;
const MAX_INSPECTOR_EVENTS = 250;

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
  private nextConsoleId = 1;
  private nextInspectorId = 1;
  private pendingUiChanges: Record<string, UIValue> = {};
  private toastTimer: ReturnType<typeof setTimeout> | null = null;

  constructor() {
    this.state = {
      status: 'booting',
      errorMessage: null,
      running: false,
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
      perf: { fps: 0, renderFps: 0, frameTimeMs: 0, frameCount: 0 },
      serialLines: [],
      debugLines: [],
      inspectorEvents: [],
      inspectorPaused: false,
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

  setPerf(perf: PerfStats): void {
    this.update({ perf });
  }

  setRecording(recording: boolean): void {
    if (this.state.recording === recording) {
      return;
    }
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

  appendConsole(channel: ConsoleEntry['channel'], level: ConsoleEntry['level'], text: string): void {
    const entry: ConsoleEntry = {
      id: this.nextConsoleId++,
      channel,
      level,
      text,
      timestamp: Date.now(),
    };
    if (channel === 'serial') {
      const next =
        this.state.serialLines.length >= MAX_CONSOLE_LINES
          ? [...this.state.serialLines.slice(-(MAX_CONSOLE_LINES - 1)), entry]
          : [...this.state.serialLines, entry];
      this.update({ serialLines: next });
    } else {
      const next =
        this.state.debugLines.length >= MAX_CONSOLE_LINES
          ? [...this.state.debugLines.slice(-(MAX_CONSOLE_LINES - 1)), entry]
          : [...this.state.debugLines, entry];
      this.update({ debugLines: next });
    }
  }

  clearConsole(channel?: ConsoleEntry['channel']): void {
    if (channel === 'serial') {
      this.update({ serialLines: [] });
    } else if (channel === 'debug') {
      this.update({ debugLines: [] });
    } else {
      this.update({ serialLines: [], debugLines: [] });
    }
  }

  recordInspectorEvent(direction: 'in' | 'out', payload: unknown): void {
    if (this.state.inspectorPaused) {
      return;
    }
    const event: JsonInspectorEvent = {
      id: this.nextInspectorId++,
      direction,
      timestamp: Date.now(),
      payload,
    };
    const next =
      this.state.inspectorEvents.length >= MAX_INSPECTOR_EVENTS
        ? [...this.state.inspectorEvents.slice(-(MAX_INSPECTOR_EVENTS - 1)), event]
        : [...this.state.inspectorEvents, event];
    this.update({ inspectorEvents: next });
  }

  setInspectorPaused(paused: boolean): void {
    this.update({ inspectorPaused: paused });
  }

  clearInspectorEvents(): void {
    this.update({ inspectorEvents: [] });
  }
}

export const engineStore = new FastLEDEngineStore();
