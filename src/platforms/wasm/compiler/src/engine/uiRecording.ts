/**
 * Records sketch control changes, replays them into the running sketch, and
 * logs both (#5782).
 *
 * Recordings are JSON in the "1.0" format of the pre-React frontend, so files
 * made with either frontend load here.
 */

import type { UIElement, UIValue } from './types.ts';

const FORMAT_VERSION = '1.0';
const MAX_EVENTS = 10_000;
const MIN_SPEED = 0.1;
const MAX_SPEED = 10;
/** Browsers run a timer at once if its delay does not fit in 32 bits. */
const MAX_TIMER_DELAY = 2 ** 31 - 1;
/** Changes replayed in one go before the page can react again, for example to Stop. */
const MAX_BATCH = 200;

export type UIRecordingEvent =
  | { timestamp: number; type: 'add'; elementId: string; data: { elementType?: string; elementConfig?: Record<string, unknown> } }
  | { timestamp: number; type: 'update'; elementId: string; data: { value: UIValue; previousValue?: UIValue } }
  | { timestamp: number; type: 'remove'; elementId: string; data: { elementSnapshot?: Record<string, unknown> | null } };

export interface UIRecording {
  recording: {
    version: string;
    startTime?: string;
    endTime?: string;
    metadata: Record<string, unknown> & { recordingId?: string; totalDuration?: number; eventCount?: number };
  };
  events: UIRecordingEvent[];
}

export type LogSink = (level: 'log' | 'warn', message: string) => void;

/** The controls as they are now, and the way to change one. */
export interface ControlSurface {
  elements(): readonly UIElement[];
  value(id: string): UIValue | undefined;
  apply(id: string, value: UIValue): void;
}

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function isUIValue(value: unknown): value is UIValue {
  return typeof value === 'boolean' || typeof value === 'string' || (typeof value === 'number' && Number.isFinite(value));
}

function parseEvent(raw: unknown, index: number): UIRecordingEvent {
  const fail = (why: string): never => {
    throw new Error(`event ${index} ${why}`);
  };
  if (!isRecord(raw)) return fail('is not an object');
  const { timestamp, type, elementId } = raw;
  if (typeof timestamp !== 'number' || !Number.isFinite(timestamp) || timestamp < 0) return fail('has no valid timestamp');
  if (typeof elementId !== 'string' && typeof elementId !== 'number') return fail('has no elementId');
  const base = { timestamp, elementId: String(elementId) };
  const data = isRecord(raw.data) ? raw.data : {};
  switch (type) {
    case 'add':
      return { ...base, type, data };
    case 'remove':
      return { ...base, type, data };
    case 'update':
      if (!isUIValue(data.value)) return fail('has no valid value');
      return {
        ...base,
        type,
        data: { value: data.value, ...(isUIValue(data.previousValue) ? { previousValue: data.previousValue } : {}) },
      };
    default:
      return fail(`has unknown type ${JSON.stringify(type)}`);
  }
}

/** Validates a recording from a file or script. Throws an Error that says what is wrong. */
export function parseRecording(input: unknown): UIRecording {
  const raw: unknown = typeof input === 'string' ? JSON.parse(input) : input;
  if (!isRecord(raw) || !isRecord(raw.recording) || !Array.isArray(raw.events)) {
    throw new Error('not a UI recording');
  }
  const { version, startTime, endTime, metadata } = raw.recording;
  if (version !== FORMAT_VERSION) {
    throw new Error(`unsupported recording version ${JSON.stringify(version)}`);
  }
  const events = raw.events.map(parseEvent);
  if (events.some((event, i) => i > 0 && event.timestamp < events[i - 1].timestamp)) {
    throw new Error('events are not in time order');
  }
  return {
    recording: {
      version,
      ...(typeof startTime === 'string' ? { startTime } : {}),
      ...(typeof endTime === 'string' ? { endTime } : {}),
      metadata: isRecord(metadata) ? metadata : {},
    },
    events,
  };
}

/** Fits a recorded value to the control that exists now, or returns null if it cannot. */
function valueForElement(element: UIElement, value: unknown): UIValue | null {
  switch (element.type) {
    case 'checkbox':
    case 'button':
      return Boolean(value);
    case 'slider':
    case 'number': {
      const parsed = Number(value);
      if (!Number.isFinite(parsed)) return null;
      return Math.min(element.max ?? Infinity, Math.max(element.min ?? -Infinity, parsed));
    }
    case 'dropdown': {
      const index = Number(value);
      return Number.isInteger(index) && index >= 0 && index < element.options.length ? index : null;
    }
    default:
      return null;
  }
}

export interface UIRecorderStatus {
  isRecording: boolean;
  recordingId: string | null;
  eventCount: number;
  recordingDuration: number;
}

export class UIRecorder {
  private startedAt: number | null = null;
  /** Same moment as `startedAt`, on a clock that never steps backwards. */
  private startedTick = 0;
  private recordingId: string | null = null;
  private extraMetadata: Record<string, unknown> = {};
  private events: UIRecordingEvent[] = [];
  private known = new Map<string, Record<string, unknown>>();
  private last: UIRecording | null = null;
  private updateCount = 0;

  constructor(
    private readonly surface: ControlSurface,
    private readonly log: LogSink,
  ) {}

  get isRecording(): boolean {
    return this.startedAt !== null;
  }

  /** True once a recording has reached the most events it may hold. */
  get isFull(): boolean {
    return this.events.length >= MAX_EVENTS;
  }

  /** Control changes held, not counting added or removed controls. */
  get changeCount(): number {
    return this.updateCount;
  }

  /** Starts a recording, first noting every control and its present value. */
  start(metadata: Record<string, unknown> = {}): string {
    if (this.startedAt !== null && this.recordingId) {
      this.log('warn', `[UIRecorder] Already recording ${this.recordingId}`);
      return this.recordingId;
    }
    this.recordingId = `ui_recording_${Date.now()}_${Math.random().toString(36).slice(2, 11)}`;
    this.markStart();
    this.extraMetadata = { ...metadata };
    this.events = [];
    this.updateCount = 0;
    this.known.clear();
    this.last = null;
    this.log('log', `[UIRecorder] Recording started: ${this.recordingId}`);
    this.syncElements();
    return this.recordingId;
  }

  stop(): UIRecording | null {
    if (this.startedAt === null) {
      return null;
    }
    const recording = this.snapshot(true);
    this.startedAt = null;
    this.last = recording;
    this.log(
      'log',
      `[UIRecorder] Recording stopped: ${this.recordingId}, ${this.events.length} events, ${recording.recording.metadata.totalDuration}ms`,
    );
    return recording;
  }

  /** The recording in progress, or else the last finished or imported one. */
  current(): UIRecording | null {
    return this.startedAt !== null ? this.snapshot(false) : this.last;
  }

  exportJson(): string | null {
    const recording = this.current();
    return recording && JSON.stringify(recording, null, 2);
  }

  import(recording: UIRecording): void {
    this.stop();
    this.last = recording;
    this.events = [...recording.events];
    this.updateCount = recording.events.filter((event) => event.type === 'update').length;
    this.recordingId = recording.recording.metadata.recordingId ?? null;
    this.log('log', `[UIRecorder] Imported recording: ${recording.events.length} events`);
  }

  clear(): void {
    this.events = [];
    this.updateCount = 0;
    this.known.clear();
    this.last = null;
    if (this.startedAt !== null) {
      this.markStart();
      this.syncElements();
    }
    this.log('log', '[UIRecorder] Recording cleared');
  }

  /** Records controls that the sketch added or removed since the last call. */
  syncElements(): void {
    if (this.startedAt === null) {
      return;
    }
    const present = new Set<string>();
    for (const element of this.surface.elements()) {
      const elementId = String(element.id);
      present.add(elementId);
      if (this.known.has(elementId)) continue;
      const value = this.surface.value(elementId);
      const elementConfig = { ...element, ...(value === undefined ? {} : { value }) };
      this.known.set(elementId, elementConfig);
      this.push({ timestamp: this.elapsed(), type: 'add', elementId, data: { elementType: element.type, elementConfig } });
      this.log('log', `[UIRecorder] Recorded ADD: ${elementId} (${element.type})`);
    }
    for (const [elementId, elementSnapshot] of this.known) {
      if (present.has(elementId)) continue;
      this.known.delete(elementId);
      this.push({ timestamp: this.elapsed(), type: 'remove', elementId, data: { elementSnapshot } });
      this.log('log', `[UIRecorder] Recorded REMOVE: ${elementId}`);
    }
  }

  recordUpdate(elementId: string, value: UIValue, previousValue: UIValue | undefined): void {
    if (this.startedAt === null || value === previousValue) {
      return;
    }
    this.push({
      timestamp: this.elapsed(),
      type: 'update',
      elementId,
      data: { value, ...(previousValue === undefined ? {} : { previousValue }) },
    });
    this.log('log', `[UIRecorder] Recorded UPDATE: ${elementId} = ${value} (was ${previousValue})`);
  }

  getStatus(): UIRecorderStatus {
    return {
      isRecording: this.isRecording,
      recordingId: this.recordingId,
      eventCount: this.events.length,
      recordingDuration: this.elapsed(),
    };
  }

  private markStart(): void {
    this.startedAt = Date.now();
    this.startedTick = performance.now();
  }

  private elapsed(): number {
    return this.startedAt === null ? 0 : Math.round(performance.now() - this.startedTick);
  }

  private push(event: UIRecordingEvent): void {
    // One batch of added controls can hold more events than there is room for.
    if (this.isFull) return;
    this.events.push(event);
    if (event.type === 'update') this.updateCount += 1;
    if (this.events.length === MAX_EVENTS) {
      this.log('warn', `[UIRecorder] Reached the limit of ${MAX_EVENTS} events`);
    }
  }

  private snapshot(finished: boolean): UIRecording {
    const startedAt = this.startedAt ?? Date.now();
    const totalDuration = this.elapsed();
    return {
      recording: {
        version: FORMAT_VERSION,
        startTime: new Date(startedAt).toISOString(),
        ...(finished ? { endTime: new Date(startedAt + totalDuration).toISOString() } : {}),
        metadata: {
          layoutMode: 'unknown',
          ...this.extraMetadata,
          recordingId: this.recordingId ?? '',
          eventCount: this.events.length,
          ...(finished ? { totalDuration } : { status: 'in_progress' }),
        },
      },
      events: [...this.events],
    };
  }
}

export interface UIPlaybackStatus {
  isPlaying: boolean;
  isPaused: boolean;
  currentTimestamp: number;
  totalDuration: number;
  currentEventIndex: number;
  totalEvents: number;
  progress: number;
  speed: number;
}

export class UIPlayer {
  private recording: UIRecording | null = null;
  private state: 'stopped' | 'playing' | 'paused' = 'stopped';
  private speed = 1;
  private index = 0;
  private timer: ReturnType<typeof setTimeout> | null = null;
  /** Position in the recording, in recording time, as of `anchoredAt`. */
  private position = 0;
  private anchoredAt = 0;
  /** Changes when a listener stops, seeks or loads while controls are being restored. */
  private restoreId = 0;
  /** Buttons that this replay pressed and has not released. */
  private readonly held = new Set<string>();
  /** The control this replay is changing right now, until that change is reported. */
  private applying: string | null = null;
  /** True while `releaseHeld()` runs. Nothing may start from its callbacks. */
  private releasing = false;

  constructor(
    private readonly surface: ControlSurface,
    private readonly log: LogSink,
    private readonly onChange: () => void = () => {},
  ) {}

  /** Also true while an ended replay is still letting go of its buttons. */
  get isActive(): boolean {
    return this.state !== 'stopped' || this.releasing;
  }

  /**
   * Call once per reported change. True if the replay made it; otherwise the
   * user has taken over this control, and the replay must not release it.
   */
  claimChange(elementId: string): boolean {
    if (this.applying === elementId) {
      // A listener may answer with a change of the same control.
      this.applying = null;
      return true;
    }
    this.held.delete(elementId);
    return false;
  }

  load(recording: UIRecording): void {
    // First, so that a recording loaded by a listener during stop() stays.
    this.recording = recording;
    this.stop();
    this.log('log', `[UIPlayback] Loaded recording: ${recording.events.length} events, ${this.duration()}ms`);
    this.onChange();
  }

  unload(): void {
    this.recording = null;
    this.stop();
    this.onChange();
  }

  start(): boolean {
    if (!this.recording) {
      this.log('warn', '[UIPlayback] No recording loaded');
      return false;
    }
    if (this.releasing) {
      this.log('warn', '[UIPlayback] The last replay is still ending; not started');
      return false;
    }
    if (this.state === 'paused') {
      this.resume();
    } else if (this.state === 'stopped') {
      this.state = 'playing';
      this.anchoredAt = performance.now();
      this.log('log', `[UIPlayback] Playback started from event ${this.index} at speed ${this.speed}x`);
      this.onChange();
      if (this.index === 0) this.restoreInitialValues();
      this.schedule();
    }
    return true;
  }

  pause(): void {
    if (this.state !== 'playing') return;
    this.reanchor();
    this.cancelTimer();
    this.state = 'paused';
    this.log('log', '[UIPlayback] Playback paused');
    this.onChange();
  }

  resume(): void {
    if (this.state !== 'paused') return;
    this.state = 'playing';
    this.anchoredAt = performance.now();
    this.log('log', '[UIPlayback] Playback resumed');
    this.onChange();
    this.schedule();
  }

  stop(): void {
    this.cancelTimer();
    this.restoreId += 1;
    this.index = 0;
    this.position = 0;
    if (this.state === 'stopped') return;
    this.state = 'stopped';
    this.releaseHeld();
    this.log('log', '[UIPlayback] Playback stopped');
    this.onChange();
  }

  /** Jumps to a time, leaving every control as the recording had it then. */
  seek(timestamp: number): void {
    if (this.releasing) {
      this.log('warn', '[UIPlayback] The last replay is still ending; not moved');
      return;
    }
    if (!this.recording || !Number.isFinite(timestamp)) return;
    this.cancelTimer();
    const target = Math.min(this.duration(), Math.max(0, timestamp));
    const { events } = this.recording;
    const nextIndex = events.findIndex((event) => event.timestamp > target);
    this.index = nextIndex === -1 ? events.length : nextIndex;
    const values = new Map<string, unknown>();
    events.forEach((event, i) => {
      const reached = i < this.index;
      // Not reached yet: what the control was before its first event.
      if (event.type === 'remove') return;
      if (!reached && values.has(event.elementId)) return;
      let value: unknown;
      if (event.type === 'update') {
        value = reached ? event.data.value : event.data.previousValue;
      } else {
        value = event.data.elementConfig?.value;
      }
      if (isUIValue(value)) values.set(event.elementId, value);
    });
    if (!this.restoreAll(values, 'SEEK')) return;
    this.position = target;
    this.anchoredAt = performance.now();
    this.log('log', `[UIPlayback] Seeked to ${target}ms (event ${this.index})`);
    this.onChange();
    if (this.state === 'playing') this.schedule();
  }

  setSpeed(speed: number): void {
    if (!Number.isFinite(speed)) return;
    this.reanchor();
    this.speed = Math.min(MAX_SPEED, Math.max(MIN_SPEED, speed));
    this.log('log', `[UIPlayback] Playback speed set to ${this.speed}x`);
    this.onChange();
    if (this.state === 'playing') this.schedule();
  }

  getStatus(): UIPlaybackStatus {
    const totalDuration = this.duration();
    const currentTimestamp = Math.min(totalDuration, this.now());
    return {
      isPlaying: this.state !== 'stopped',
      isPaused: this.state === 'paused',
      currentTimestamp,
      totalDuration,
      currentEventIndex: this.index,
      totalEvents: this.recording?.events.length ?? 0,
      progress: totalDuration > 0 ? currentTimestamp / totalDuration : 0,
      speed: this.speed,
    };
  }

  private duration(): number {
    if (!this.recording) return 0;
    const { events, recording } = this.recording;
    const declared = recording.metadata.totalDuration;
    const usable = typeof declared === 'number' && Number.isFinite(declared) ? declared : 0;
    return Math.max(usable, events[events.length - 1]?.timestamp ?? 0);
  }

  /** Position in the recording right now. */
  private now(): number {
    return this.state === 'playing' ? this.position + (performance.now() - this.anchoredAt) * this.speed : this.position;
  }

  private reanchor(): void {
    this.position = this.now();
    this.anchoredAt = performance.now();
  }

  private cancelTimer(): void {
    if (this.timer !== null) {
      clearTimeout(this.timer);
      this.timer = null;
    }
  }

  /** Puts back controls whose first event is a change: old files may lack their `add`. */
  private restoreInitialValues(): void {
    const seen = new Set<string>();
    const values = new Map<string, unknown>();
    for (const event of this.recording?.events ?? []) {
      if (seen.has(event.elementId)) continue;
      if (event.type === 'update') {
        seen.add(event.elementId);
        values.set(event.elementId, event.data.previousValue);
      } else if (event.type === 'add' && isUIValue(event.data.elementConfig?.value)) {
        seen.add(event.elementId);
      }
    }
    this.restoreAll(values, 'INITIAL');
  }

  /** Returns false if a listener stopped, moved or replaced the replay meanwhile. */
  private restoreAll(values: ReadonlyMap<string, unknown>, reason: string): boolean {
    this.restoreId += 1;
    const id = this.restoreId;
    for (const [elementId, value] of values) {
      this.restore(elementId, value, reason, true);
      if (id !== this.restoreId) return false;
    }
    return true;
  }

  private schedule(): void {
    this.cancelTimer();
    // A listener may have paused or stopped the replay.
    if (this.state !== 'playing') return;
    const next = this.recording?.events[this.index];
    // Measured from one clock for the whole run, so late timers do not add up.
    const delay = Math.max(0, ((next?.timestamp ?? this.duration()) - this.now()) / this.speed);
    if (!next && delay === 0) {
      this.state = 'stopped';
      this.index = 0;
      this.position = 0;
      this.releaseHeld();
      this.log('log', '[UIPlayback] Playback completed');
      this.onChange();
      return;
    }
    this.timer = setTimeout(() => {
      this.timer = null;
      this.applyDueEvents();
      this.schedule();
    }, Math.min(delay, MAX_TIMER_DELAY));
  }

  /** Many at once: browsers hold back a chain of short timers. */
  private applyDueEvents(): void {
    for (let applied = 0; applied < MAX_BATCH && this.state === 'playing'; applied += 1) {
      const next = this.recording?.events[this.index];
      if (!next || next.timestamp > this.now()) return;
      this.index += 1;
      this.execute(next);
    }
  }

  private execute(event: UIRecordingEvent): void {
    const { elementId } = event;
    if (event.type === 'remove') {
      this.log('log', `[UIPlayback] ${elementId} was removed here in the recording`);
      return;
    }
    // An `add` carries the value the control had, so replay starts from the same state.
    if (event.type === 'update') {
      this.restore(elementId, event.data.value, 'UPDATE', false);
    } else {
      this.restore(elementId, event.data.elementConfig?.value, 'ADD', true);
    }
  }

  /** A button left down would not count the next real click. */
  private releaseHeld(): void {
    this.releasing = true;
    try {
      for (const elementId of [...this.held]) {
        // A listener may have taken this one over.
        if (this.held.delete(elementId)) this.restore(elementId, false, 'RELEASE', true);
      }
    } finally {
      this.releasing = false;
    }
  }

  private restore(elementId: string, recorded: unknown, reason: string, onlyIfDifferent: boolean): void {
    // Labels, help and audio controls have no value; a damaged file may hold anything.
    if (!isUIValue(recorded)) {
      return;
    }
    const element = this.surface.elements().find((candidate) => String(candidate.id) === elementId);
    if (!element) {
      this.log('warn', `[UIPlayback] This sketch has no control ${elementId}; skipped`);
      return;
    }
    const value = valueForElement(element, recorded);
    if (value === null) {
      this.log('warn', `[UIPlayback] ${element.name || elementId} cannot take ${JSON.stringify(recorded)}; skipped`);
      return;
    }
    if (onlyIfDifferent && this.surface.value(elementId) === value) {
      return;
    }
    if (reason !== 'UPDATE' && element.type === 'button' && value === true) {
      // Pressing makes the sketch act, which is more than restoring a state.
      this.log('log', `[UIPlayback] ${element.name || elementId} was held down here; not pressed`);
      return;
    }
    if (element.type === 'button') {
      if (value) this.held.add(elementId);
      else this.held.delete(elementId);
    }
    const outer = this.applying;
    this.applying = elementId;
    try {
      this.surface.apply(elementId, value);
    } finally {
      this.applying = outer;
    }
    this.log('log', `[UIPlayback] Replayed ${reason}: ${elementId} = ${value}`);
  }
}
