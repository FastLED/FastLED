/**
 * Regular-expression log search that cannot freeze the page.
 *
 * JavaScript's regular expressions backtrack, and a pattern such as
 * `(a|a)*$` can take minutes on one unlucky line. Nothing can interrupt a
 * match that is running, so the matching is done in a worker, and a worker
 * that has not answered by a deadline is terminated. The search then falls
 * back to matching the text literally and says so.
 *
 * Verdicts are kept by line text: identical lines are matched once, and an
 * entry needs no stable identity.
 */

/** How long one batch of lines may take before the pattern is given up on. */
export const REGEX_SEARCH_DEADLINE_MS = 2000;

/** Lines sent to the worker at a time, so a full log is not one long job. */
const BATCH_LINES = 500;

/** Above this many remembered lines, those no longer in the log are forgotten. */
const VERDICT_LIMIT = 20000;

const WORKER_SOURCE = `
let pattern = null;
self.onmessage = (event) => {
  const data = event.data;
  if (typeof data.source === 'string') {
    pattern = new RegExp(data.source, 'i');
    return;
  }
  self.postMessage({ seq: data.seq, hits: data.lines.map((line) => pattern.test(line)) });
};
`;

export type WorkerFactory = () => Worker;

// One URL for the life of the page. A worker loads its script after the
// constructor returns, so revoking the URL straight away can lose the script.
let workerUrl: string | null = null;

const blobWorkerFactory: WorkerFactory = () => {
  workerUrl ??= URL.createObjectURL(new Blob([WORKER_SOURCE], { type: 'text/javascript' }));
  return new Worker(workerUrl);
};

export class RegexSearch {
  private worker: Worker | null = null;
  private readonly verdicts = new Map<string, boolean>();
  private queue: string[] = [];
  private readonly queued = new Set<string>();
  private inFlight: string[] | null = null;
  /** The in-flight batch holds a line that is no longer wanted. */
  private inFlightStale = false;
  private restartedSinceReply = false;
  /** Lines of a stale batch that missed the deadline, to be tried once more. */
  private retry: string[] | null = null;
  private inFlightIsRetry = false;
  /** The lines of the latest `request`. */
  private wanted: ReadonlySet<string> = new Set();
  private seq = 0;
  private timer: ReturnType<typeof setTimeout> | null = null;
  private version = 0;
  private readonly listeners = new Set<() => void>();
  /**
   * `timedOut` once a batch has missed the deadline: the pattern is not
   * tried again. `unavailable` when the page may not start the worker.
   */
  state: 'ready' | 'timedOut' | 'unavailable' = 'ready';

  private constructor(
    readonly source: string,
    private readonly createWorker: WorkerFactory,
    private readonly deadlineMs: number,
  ) {}

  /**
   * Null when the pattern does not compile or this browser has no workers;
   * the caller then matches on the UI thread, as it does for plain text.
   */
  static create(
    source: string,
    createWorker: WorkerFactory = blobWorkerFactory,
    deadlineMs: number = REGEX_SEARCH_DEADLINE_MS,
  ): RegexSearch | null {
    if (typeof Worker === 'undefined') {
      return null;
    }
    try {
      new RegExp(source, 'i');
    } catch {
      return null;
    }
    return new RegexSearch(source, createWorker, deadlineMs);
  }

  subscribe = (listener: () => void): (() => void) => {
    this.listeners.add(listener);
    return () => {
      this.listeners.delete(listener);
    };
  };

  /** Changes whenever a verdict arrives or the pattern is given up on. */
  getVersion = (): number => this.version;

  /** False until the worker has answered for this line. */
  matches(line: string): boolean {
    return this.verdicts.get(line) === true;
  }

  /**
   * Asks for a verdict on every line that has none yet. `entries` is all the
   * search is now about: lines asked for earlier and no longer among them
   * (evicted, cleared, or filtered out) are not waited for.
   */
  request(entries: readonly { plain: string }[]): void {
    if (this.state !== 'ready') {
      return;
    }
    const current = new Set<string>();
    for (const { plain: line } of entries) {
      current.add(line);
    }
    this.wanted = current;
    if (this.inFlight) {
      const kept = this.inFlight.filter((line) => current.has(line));
      if (kept.length < this.inFlight.length) {
        // The batch being matched holds a line nobody wants any more. It must
        // not hold up, or time out, the lines that are wanted.
        if (kept.length === 0 || !this.restartedSinceReply) {
          this.stopWorker();
          this.inFlight = null;
          this.inFlightStale = false;
          if (this.inFlightIsRetry) {
            this.retry = kept.length > 0 ? kept : null; // Still on its own.
          } else {
            this.queue = [...kept, ...this.queue];
          }
          // Once per answered batch: under a steady stream every batch soon
          // holds an evicted line, and restarting each time would let none
          // finish. A later stale batch is dealt with if it misses the deadline.
          this.restartedSinceReply = this.restartedSinceReply || kept.length > 0;
        } else {
          // A retry too: with a line nobody wants, missing its deadline says
          // nothing about the lines that are wanted.
          this.inFlightStale = true;
        }
      }
    }
    this.queue = this.queue.filter((line) => current.has(line));
    if (this.retry) {
      const retry = this.retry.filter((line) => current.has(line));
      this.retry = retry.length > 0 ? retry : null;
    }
    this.queued.clear();
    for (const line of this.retry ?? []) {
      this.queued.add(line);
    }
    for (const line of this.inFlight ?? []) {
      this.queued.add(line);
    }
    for (const line of this.queue) {
      this.queued.add(line);
    }
    for (const line of current) {
      if (!this.verdicts.has(line) && !this.queued.has(line)) {
        this.queued.add(line);
        this.queue.push(line);
      }
    }
    if (this.verdicts.size > VERDICT_LIMIT) {
      for (const line of this.verdicts.keys()) {
        if (!current.has(line)) {
          this.verdicts.delete(line);
        }
      }
    }
    this.pump();
  }

  /** Stops the worker. A later `request` starts a new one. */
  dispose(): void {
    this.stopWorker();
    if (this.inFlight) {
      // Not answered: ask again if the search is used again.
      this.queue = [...this.inFlight, ...this.queue];
      this.inFlight = null;
    }
  }

  private stopWorker(): void {
    if (this.timer !== null) {
      clearTimeout(this.timer);
      this.timer = null;
    }
    this.worker?.terminate();
    this.worker = null;
  }

  private changed(): void {
    this.version += 1;
    for (const listener of this.listeners) {
      listener();
    }
  }

  private giveUp(state: 'timedOut' | 'unavailable'): void {
    this.stopWorker();
    this.state = state;
    this.queue = [];
    this.retry = null;
    this.queued.clear();
    this.inFlight = null;
    this.changed();
  }

  private pump(): void {
    if (this.inFlight || (this.queue.length === 0 && !this.retry) || this.state !== 'ready') {
      return;
    }
    if (!this.worker) {
      try {
        this.worker = this.createWorker();
      } catch {
        // Workers from a blob can be forbidden by the page's policy.
        this.giveUp('unavailable');
        return;
      }
      this.worker.onmessage = (event: MessageEvent<{ seq: number; hits: boolean[] }>) => this.onReply(event.data);
      this.worker.onerror = () => this.giveUp('unavailable');
      this.worker.postMessage({ source: this.source });
    }
    // A second attempt goes alone, not with lines queued since: it is the
    // only one that may end the search, and it must not become stale again
    // through lines that were never part of it.
    const batch = this.retry ?? this.queue.splice(0, BATCH_LINES);
    this.inFlightIsRetry = this.retry !== null;
    this.retry = null;
    this.inFlight = batch;
    this.seq += 1;
    this.worker.postMessage({ seq: this.seq, lines: batch });
    this.inFlightStale = false;
    this.timer = setTimeout(() => this.onDeadline(), this.deadlineMs);
  }

  private onDeadline(): void {
    const batch = this.inFlight;
    if (!batch || !this.inFlightStale) {
      this.giveUp('timedOut');
      return;
    }
    // The slow line may be one that is no longer wanted: try the others again
    // without it before giving the pattern up.
    this.stopWorker();
    this.inFlight = null;
    this.inFlightStale = false;
    const kept = batch.filter((line) => this.wanted.has(line));
    for (const line of batch) {
      this.queued.delete(line);
    }
    for (const line of kept) {
      this.queued.add(line);
    }
    // Once more, on their own. That attempt is final: if it also misses the
    // deadline, a line that is wanted is the slow one.
    this.retry = kept.length > 0 ? kept : null;
    this.pump();
  }

  private onReply(reply: { seq: number; hits: boolean[] }): void {
    const batch = this.inFlight;
    if (!batch || reply.seq !== this.seq) {
      return;
    }
    if (this.timer !== null) {
      clearTimeout(this.timer);
      this.timer = null;
    }
    this.inFlight = null;
    this.inFlightStale = false;
    this.restartedSinceReply = false;
    for (let i = 0; i < batch.length; i += 1) {
      this.verdicts.set(batch[i], reply.hits[i] === true);
      this.queued.delete(batch[i]);
    }
    if (this.verdicts.size > VERDICT_LIMIT * 2) {
      // No `request` has pruned for a while; drop the oldest verdicts.
      let excess = this.verdicts.size - VERDICT_LIMIT;
      for (const line of this.verdicts.keys()) {
        if (excess <= 0) {
          break;
        }
        this.verdicts.delete(line);
        excess -= 1;
      }
    }
    this.changed();
    this.pump();
  }
}
