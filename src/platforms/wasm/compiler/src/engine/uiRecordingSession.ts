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
  /** False while no sketch runs that could take the changes of a replay. */
  sketchReady: boolean;
  /** True when there is something to replay or save. */
  available: boolean;
  /** Control changes recorded, not counting the initial snapshot. */
  changeCount: number;
}

const log: LogSink = (level, message) => {
  console[level](message);
  engineStore.appendConsole('debug', level, message);
};

const surface: ControlSurface = {
  elements: () => engineStore.getSnapshot().uiElements,
  value: (id) => engineStore.getUiValue(id),
  apply: (id, value) => fastledRuntime.setUiValue(id, value, true),
};

class UIRecordingSession {
  private readonly listeners = new Set<() => void>();
  private readonly recorder = new UIRecorder(surface, log);
  private readonly player = new UIPlayer(surface, log, () => this.publish());
  private fileLoads = 0;
  /** True while actions recorded on this page exist nowhere but in memory. */
  private unsaved = false;
  private state: UIRecordingState = {
    recording: false,
    playback: 'stopped',
    sketchReady: false,
    available: false,
    changeCount: 0,
  };

  constructor() {
    fastledRuntime.beforeBuildReload.push(() => this.preserveForReload());
    fastLEDEvents.on<UiChangedDetail>('ui:changed', ({ elementId, value, previousValue }) => {
      // A replay letting go of its buttons is not a user action.
      if (this.player.claimChange(elementId)) return;
      if (!this.recorder.isRecording) return;
      this.recorder.recordUpdate(elementId, value, previousValue);
      this.publishRecording();
    });
    // Neither may go on when the sketch is gone or another takes its place.
    fastLEDEvents.on<{ ready: boolean }>('sketch:ready', ({ ready }) => {
      if (!ready) this.endForSketchChange();
      this.publish();
    });
    let elements = engineStore.getSnapshot().uiElements;
    engineStore.subscribe(() => {
      const next = engineStore.getSnapshot().uiElements;
      if (next === elements) return;
      elements = next;
      if (!this.recorder.isRecording) return;
      this.recorder.syncElements();
      this.publishRecording();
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
    if (!fastledRuntime.isSketchReady && surface.elements().length > 0) {
      // They belong to a sketch that is gone or has not finished setup().
      log('warn', '[UIRecorder] The sketch is not running; not recording its controls');
      return null;
    }
    this.fileLoads += 1;
    // Ends a seek that is still putting controls back; those are not user actions.
    this.player.stop();
    const id = this.recorder.start(metadata);
    this.publishRecording();
    return id;
  }

  stopRecording(): UIRecording | null {
    const recording = this.recorder.stop();
    if (recording) {
      this.player.load(recording);
      this.unsaved = this.recorder.changeCount > 0;
    }
    this.publish();
    return recording;
  }

  /** Downloads the recording as a file. False when there is none. */
  saveToFile(): boolean {
    const json = this.recorder.exportJson();
    if (json === null) return false;
    const url = URL.createObjectURL(new Blob([json], { type: 'application/json' }));
    const link = document.createElement('a');
    link.href = url;
    link.download = `ui-recording-${new Date().toISOString().replace(/[:.]/g, '-')}.json`;
    link.click();
    // The download reads the URL after click() returns.
    setTimeout(() => URL.revokeObjectURL(url), 10_000);
    this.unsaved = false;
    return true;
  }

  /**
   * Before the page reloads for a new build: ends a recording in progress
   * and saves actions that were never saved. True when a file was written.
   */
  private preserveForReload(): boolean {
    if (this.recorder.isRecording) {
      this.stopRecording();
    }
    return this.unsaved && this.saveToFile();
  }

  clearRecording(): void {
    this.fileLoads += 1;
    this.unsaved = false;
    this.recorder.clear();
    this.player.unload();
    this.publishRecording();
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
      this.fileLoads += 1;
      this.recorder.import(recording);
      this.player.load(recording);
      this.unsaved = false;
      this.publish();
      return true;
    } catch (error) {
      const why = error instanceof Error ? error.message : String(error);
      log('warn', `[UIPlayback] Failed to load recording: ${why}`);
      engineStore.showToast('That file is not a UI recording');
      return false;
    }
  }

  /** Loads a file, unless something newer replaces it while it is read. */
  async loadFile(file: File): Promise<void> {
    this.fileLoads += 1;
    const load = this.fileLoads;
    const text = await file.text().catch((error: unknown) => {
      log('warn', `[UIPlayback] Failed to read ${file.name}: ${String(error)}`);
      return null;
    });
    if (load !== this.fileLoads) return;
    if (text === null) {
      engineStore.showToast('That file could not be read');
    } else {
      this.loadRecording(text);
    }
  }

  startPlayback(): boolean {
    if (!this.canReplay()) return false;
    if (this.recorder.isRecording) {
      this.stopRecording();
    }
    const started = this.player.start();
    if (started) this.fileLoads += 1;
    return started;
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
    if (!this.canReplay()) return;
    this.player.seek(timestamp);
  }

  setPlaybackSpeed(speed: number): void {
    this.player.setSpeed(speed);
  }

  playbackStatus(): UIPlaybackStatus {
    return this.player.getStatus();
  }

  private canReplay(): boolean {
    if (!fastledRuntime.isSketchReady) {
      log('warn', '[UIPlayback] The sketch is not running; nothing was replayed');
    }
    return fastledRuntime.isSketchReady;
  }

  private endForSketchChange(): void {
    this.player.stop();
    // A recording started before any sketch has nothing in it yet, and goes on.
    if (this.recorder.isRecording && this.recorder.getStatus().eventCount > 0) {
      log('warn', '[UIRecorder] The sketch was stopped or replaced; its recording ends here');
      engineStore.showToast('Recording stopped: the sketch was stopped or replaced');
      this.stopRecording();
    }
  }

  private publishRecording(): void {
    if (this.recorder.isFull) {
      engineStore.showToast('Recording stopped: it reached the maximum length');
      this.stopRecording();
    } else {
      this.publish();
    }
  }

  private publish(): void {
    const playback = this.player.getStatus();
    this.state = {
      recording: this.recorder.isRecording,
      playback: playback.isPaused ? 'paused' : playback.isPlaying ? 'playing' : 'stopped',
      sketchReady: fastledRuntime.isSketchReady,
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
