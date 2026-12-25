/**
 * Connects the UI recorder and player (uiRecording.ts) to the running sketch,
 * and exposes the same `window` functions as the pre-React frontend (#5782).
 */

import { fastLEDEvents } from './events.ts';
import { fastledRuntime } from './runtime.ts';
import { engineStore } from './store.ts';
import type { UIValue } from './types.ts';
import { UIPlayer, UIRecorder, parseRecording } from './uiRecording.ts';
import type { ControlSurface, LogSink, UIPlaybackStatus, UIRecorderStatus, UIRecording } from './uiRecording.ts';

/** Emitted by the runtime for each control change made on the page. */
interface UiChangedDetail {
  elementId: string;
  value: UIValue;
  previousValue?: UIValue;
}

export interface UIRecordingState {
  recording: boolean;
  playback: 'stopped' | 'playing' | 'paused';
  /** True when there is something to replay or save. */
  available: boolean;
  /** Control changes recorded, not counting the initial snapshot. */
  changeCount: number;
}

const log: LogSink = (level, message) => {
  console[level](message);
  engineStore.appendConsole('debug', level, message);
};

/**
 * Replayed changes on their way to the sketch, one batch per animation frame.
 * The sketch keeps only the last message it gets in a frame, so changes that
 * fall together must share one; a second change to the same control waits for
 * the next frame, or a quick button press would vanish.
 */
const batches: Array<Map<string, UIValue>> = [];
let frameRequested = false;

function sendNextBatch(): void {
  frameRequested = false;
  const batch = [...(batches.shift() ?? [])];
  batch.forEach(([id, value], i) => fastledRuntime.setUiValue(id, value, i === batch.length - 1));
  requestBatchFrame();
}

function requestBatchFrame(): void {
  if (batches.length > 0 && !frameRequested) {
    frameRequested = true;
    window.requestAnimationFrame(sendNextBatch);
  }
}

const surface: ControlSurface = {
  elements: () => engineStore.getSnapshot().uiElements,
  value: (id) => batches.reduce((value, batch) => batch.get(id) ?? value, engineStore.getUiValue(id)),
  apply: (id, value) => {
    let batch = batches[batches.length - 1];
    if (!batch || batch.has(id)) {
      batch = new Map();
      batches.push(batch);
    }
    batch.set(id, value);
    requestBatchFrame();
  },
};

class UIRecordingSession {
  private readonly listeners = new Set<() => void>();
  private readonly recorder = new UIRecorder(surface, log);
  private readonly player = new UIPlayer(surface, log, () => this.publish());
  private fileLoads = 0;
  private state: UIRecordingState = { recording: false, playback: 'stopped', available: false, changeCount: 0 };

  constructor() {
    fastLEDEvents.on<UiChangedDetail>('ui:changed', ({ elementId, value, previousValue }) => {
      if (!this.recorder.isRecording) return;
      this.recorder.recordUpdate(elementId, value, previousValue);
      this.publish();
    });
    let elements = engineStore.getSnapshot().uiElements;
    engineStore.subscribe(() => {
      const next = engineStore.getSnapshot().uiElements;
      if (next === elements) return;
      elements = next;
      if (!this.recorder.isRecording) return;
      this.recorder.syncElements();
      this.publish();
    });
  }

  subscribe = (listener: () => void): (() => void) => {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  };

  getSnapshot = (): UIRecordingState => this.state;

  startRecording(metadata?: Record<string, unknown>): string | null {
    if (this.player.isActive) {
      log('warn', '[UIRecorder] Stop the replay before recording');
      return null;
    }
    this.fileLoads += 1;
    const id = this.recorder.start(metadata);
    this.publish();
    return id;
  }

  stopRecording(): UIRecording | null {
    const recording = this.recorder.stop();
    if (recording) this.player.load(recording);
    this.publish();
    return recording;
  }

  clearRecording(): void {
    this.recorder.clear();
    this.player.unload();
    this.publish();
  }

  exportRecording(): string | null {
    return this.recorder.exportJson();
  }

  recorderStatus(): UIRecorderStatus {
    return this.recorder.getStatus();
  }

  /** Loads a recording object or its JSON text for replay. */
  loadRecording(input: unknown): boolean {
    try {
      const recording = parseRecording(input);
      this.recorder.import(recording);
      this.player.load(recording);
      this.publish();
      return true;
    } catch (error) {
      const why = error instanceof Error ? error.message : String(error);
      log('warn', `[UIPlayback] Failed to load recording: ${why}`);
      engineStore.showToast('That file is not a UI recording');
      return false;
    }
  }

  /** Loads a file, unless a newer load or recording starts while it is read. */
  async loadFile(file: File): Promise<void> {
    this.fileLoads += 1;
    const load = this.fileLoads;
    const text = await file.text();
    if (load === this.fileLoads) {
      this.loadRecording(text);
    }
  }

  startPlayback(): boolean {
    if (this.recorder.isRecording) {
      this.stopRecording();
    }
    return this.player.start();
  }

  pausePlayback(): void {
    this.player.pause();
  }

  resumePlayback(): void {
    this.player.resume();
  }

  stopPlayback(): void {
    this.player.stop();
  }

  seekPlayback(timestamp: number): void {
    if (this.recorder.isRecording) {
      log('warn', '[UIPlayback] Stop recording before seeking');
      return;
    }
    this.player.seek(timestamp);
  }

  setPlaybackSpeed(speed: number): void {
    this.player.setSpeed(speed);
  }

  playbackStatus(): UIPlaybackStatus {
    return this.player.getStatus();
  }

  private publish(): void {
    const playback = this.player.getStatus();
    this.state = {
      recording: this.recorder.isRecording,
      playback: playback.isPaused ? 'paused' : playback.isPlaying ? 'playing' : 'stopped',
      available: this.recorder.current() !== null,
      changeCount: this.recorder.changeCount,
    };
    for (const listener of this.listeners) {
      listener();
    }
  }
}

export const uiRecordingSession = new UIRecordingSession();

if (typeof window !== 'undefined') {
  Object.assign(window, {
    startUIRecording: (metadata?: Record<string, unknown>) => uiRecordingSession.startRecording(metadata),
    stopUIRecording: () => uiRecordingSession.stopRecording(),
    getUIRecordingStatus: () => uiRecordingSession.recorderStatus(),
    exportUIRecording: () => uiRecordingSession.exportRecording(),
    clearUIRecording: () => uiRecordingSession.clearRecording(),
    loadUIRecordingForPlayback: (recording: unknown) => uiRecordingSession.loadRecording(recording),
    startUIPlayback: () => uiRecordingSession.startPlayback(),
    pauseUIPlayback: () => uiRecordingSession.pausePlayback(),
    resumeUIPlayback: () => uiRecordingSession.resumePlayback(),
    stopUIPlayback: () => uiRecordingSession.stopPlayback(),
    seekUIPlayback: (timestamp: number) => uiRecordingSession.seekPlayback(timestamp),
    setUIPlaybackSpeed: (speed: number) => uiRecordingSession.setPlaybackSpeed(speed),
    getUIPlaybackStatus: () => uiRecordingSession.playbackStatus(),
  });
}
