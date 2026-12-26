/**
 * Bounded sketch log with per-animation-frame batching.
 *
 * A sketch may print on every loop() tick. Lines are queued as they arrive and
 * committed once per animation frame, so subscribers render at most one
 * update per frame however fast the sketch prints. A line that repeats the
 * one before it raises that entry's count instead of adding a row.
 */

import { stripAnsi } from './ansi.ts';
import type { ConsoleChannel, ConsoleEntry, ConsoleLevel, ConsoleSnapshot } from './types.ts';

/**
 * Sketch output and engine diagnostics are bounded separately, so that an
 * engine error repeating on every frame cannot push the sketch's own lines,
 * the ones that explain the failure, out of the log.
 */
export const MAX_SERIAL_ENTRIES = 2000;
export const MAX_ENGINE_ENTRIES = 500;

/**
 * Backstop for the per-frame flush. A hidden tab gets no animation frames,
 * even one it was promised while visible, so a timer is always armed too.
 */
const BACKSTOP_FLUSH_MS = 200;

/** Keeps the newest entries of each channel, in their original order. */
function trimToQuota(entries: ConsoleEntry[]): ConsoleEntry[] {
  let serial = 0;
  let engine = 0;
  for (const entry of entries) {
    if (entry.channel === 'serial') {
      serial += 1;
    } else {
      engine += 1;
    }
  }
  let dropSerial = serial - MAX_SERIAL_ENTRIES;
  let dropEngine = engine - MAX_ENGINE_ENTRIES;
  if (dropSerial <= 0 && dropEngine <= 0) {
    return entries;
  }
  return entries.filter((entry) => {
    if (entry.channel === 'serial') {
      dropSerial -= 1;
      return dropSerial < 0;
    }
    dropEngine -= 1;
    return dropEngine < 0;
  });
}

type Listener = () => void;

const EMPTY_SNAPSHOT: ConsoleSnapshot = {
  entries: [],
  serialCount: 0,
  warnCount: 0,
  errorCount: 0,
  unreadWarn: 0,
  unreadError: 0,
};

export class ConsoleLog {
  private committed: ConsoleEntry[] = [];
  private pending: ConsoleEntry[] = [];
  /** True when pending[0] is a recounted copy of the last committed entry. */
  private pendingReplacesTail = false;
  private nextId = 1;
  private snapshot: ConsoleSnapshot = EMPTY_SNAPSHOT;
  private readonly listeners = new Set<Listener>();
  private rafHandle: number | null = null;
  private timerHandle: ReturnType<typeof setTimeout> | null = null;
  private trackUnread = true;
  private unreadWarn = 0;
  private unreadError = 0;

  subscribe = (listener: Listener): (() => void) => {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  };

  getSnapshot = (): ConsoleSnapshot => this.snapshot;

  append(channel: ConsoleChannel, level: ConsoleLevel, text: string): void {
    const now = Date.now();
    if (level !== 'log' && this.trackUnread) {
      if (level === 'error') {
        this.unreadError += 1;
      } else {
        this.unreadWarn += 1;
      }
    }

    const lastPending = this.pending.length > 0 ? this.pending[this.pending.length - 1] : undefined;
    if (lastPending) {
      if (isRepeat(lastPending, channel, level, text)) {
        // Still private to this queue, so it can be recounted in place.
        lastPending.count += 1;
        lastPending.timestamp = now;
        this.schedule();
        return;
      }
    } else if (this.committed.length > 0) {
      const tail = this.committed[this.committed.length - 1];
      if (isRepeat(tail, channel, level, text)) {
        // Committed entries are shared with React and stay immutable.
        this.pending.push({ ...tail, count: tail.count + 1, timestamp: now });
        this.pendingReplacesTail = true;
        this.schedule();
        return;
      }
    }

    this.pending.push({
      id: this.nextId++,
      channel,
      level,
      text,
      plain: stripAnsi(text),
      timestamp: now,
      count: 1,
    });
    if (this.pending.length > (MAX_SERIAL_ENTRIES + MAX_ENGINE_ENTRIES) * 2) {
      // The queue is filling faster than it drains; commit so it stays bounded.
      this.flush();
      return;
    }
    this.schedule();
  }

  /** Commits queued lines now. Called once per frame; tests may call it directly. */
  flush = (): void => {
    this.cancelScheduled();
    if (this.pending.length > 0) {
      const base = this.pendingReplacesTail ? this.committed.slice(0, -1) : this.committed;
      this.committed = trimToQuota(base.concat(this.pending));
      this.pending = [];
      this.pendingReplacesTail = false;
    }
    this.publish();
  };

  clear(channel?: ConsoleChannel): void {
    this.flush();
    this.committed = channel ? this.committed.filter((entry) => entry.channel !== channel) : [];
    this.unreadWarn = 0;
    this.unreadError = 0;
    this.publish();
  }

  /** Unread warnings and errors accumulate only while no log view is showing. */
  setUnreadTracking(enabled: boolean): void {
    if (this.trackUnread === enabled && (enabled || (this.unreadWarn === 0 && this.unreadError === 0))) {
      return;
    }
    this.trackUnread = enabled;
    if (!enabled) {
      this.unreadWarn = 0;
      this.unreadError = 0;
    }
    this.publish();
  }

  private publish(): void {
    let serialCount = 0;
    let warnCount = 0;
    let errorCount = 0;
    for (const entry of this.committed) {
      if (entry.channel === 'serial') {
        serialCount += 1;
      }
      if (entry.level === 'warn') {
        warnCount += 1;
      } else if (entry.level === 'error') {
        errorCount += 1;
      }
    }
    this.snapshot = {
      entries: this.committed,
      serialCount,
      warnCount,
      errorCount,
      unreadWarn: this.unreadWarn,
      unreadError: this.unreadError,
    };
    for (const listener of this.listeners) {
      listener();
    }
  }

  private schedule(): void {
    if (this.timerHandle === null) {
      this.timerHandle = setTimeout(this.flush, BACKSTOP_FLUSH_MS);
    }
    if (
      this.rafHandle === null &&
      typeof window !== 'undefined' &&
      typeof window.requestAnimationFrame === 'function'
    ) {
      this.rafHandle = window.requestAnimationFrame(this.flush);
    }
  }

  private cancelScheduled(): void {
    if (this.rafHandle !== null) {
      window.cancelAnimationFrame(this.rafHandle);
      this.rafHandle = null;
    }
    if (this.timerHandle !== null) {
      clearTimeout(this.timerHandle);
      this.timerHandle = null;
    }
  }
}

function isRepeat(entry: ConsoleEntry, channel: ConsoleChannel, level: ConsoleLevel, text: string): boolean {
  return entry.text === text && entry.channel === channel && entry.level === level;
}
