/**
 * Live build status from FastLED/cli.
 *
 * While `fastled` watches a sketch it serves `/build-stream`, a server-sent
 * event stream of JSON objects:
 *
 *   {"type":"status","status":"compiling"|"success"|"error","message":"..."}
 *   {"type":"log","line":"...","stream":"stdout"|"stderr"}
 *
 * `reduceBuildEvent` turns those into the state the toolbar badge and the
 * compile-error overlay show. It is pure, so it is tested without a server.
 */

import { stripAnsi } from './ansi.ts';

/** `idle`: no build stream, so nothing is shown. */
export type BuildStatus = 'idle' | 'compiling' | 'live' | 'error';

export type DiagnosticSeverity = 'error' | 'warning' | 'note';

export interface BuildDiagnostic {
  file: string;
  line: number;
  /** Null when the compiler gave no column. */
  column: number | null;
  severity: DiagnosticSeverity;
  message: string;
}

export interface BuildState {
  status: BuildStatus;
  message: string;
  /** The current build's output, newest last, capped at `BUILD_LOG_LIMIT` lines. */
  log: readonly string[];
  diagnostics: readonly BuildDiagnostic[];
  /** The error overlay was closed by hand; the badge can bring it back. */
  errorDismissed: boolean;
}

export const BUILD_LOG_LIMIT = 400;
export const BUILD_DIAGNOSTIC_LIMIT = 100;

export const INITIAL_BUILD_STATE: BuildState = {
  status: 'idle',
  message: '',
  log: [],
  diagnostics: [],
  errorDismissed: false,
};

// GCC, clang and emcc: `path/to/file.cpp:12:5: error: message`. The column
// is optional, and a Windows path may start with a drive letter.
const DIAGNOSTIC_RE = /^((?:[A-Za-z]:)?[^:\n]+?):(\d+)(?::(\d+))?:\s*(fatal error|error|warning|note):\s*(.*)$/;

export function parseDiagnostic(line: string): BuildDiagnostic | null {
  const match = DIAGNOSTIC_RE.exec(stripAnsi(line).trim());
  if (!match) {
    return null;
  }
  const severity = match[4] === 'fatal error' ? 'error' : (match[4] as DiagnosticSeverity);
  return {
    file: match[1],
    line: Number(match[2]),
    column: match[3] === undefined ? null : Number(match[3]),
    severity,
    message: match[5],
  };
}

function text(value: unknown): string {
  return typeof value === 'string' ? value : '';
}

/**
 * The list with one more diagnostic, within the limit. A full list gives up
 * its newest warning or note for an error: the error is what the build
 * failed on, and it often comes after a long run of warnings.
 */
function withDiagnostic(list: readonly BuildDiagnostic[], diagnostic: BuildDiagnostic): readonly BuildDiagnostic[] {
  if (list.length < BUILD_DIAGNOSTIC_LIMIT) {
    return [...list, diagnostic];
  }
  if (diagnostic.severity !== 'error') {
    return list;
  }
  for (let i = list.length - 1; i >= 0; i -= 1) {
    if (list[i].severity !== 'error') {
      return [...list.slice(0, i), ...list.slice(i + 1), diagnostic];
    }
  }
  return list;
}

/** The state after one event. Returns `state` itself when nothing changes. */
export function reduceBuildEvent(state: BuildState, event: unknown): BuildState {
  if (typeof event !== 'object' || event === null) {
    return state;
  }
  const record = event as Record<string, unknown>;
  if (record.type === 'log') {
    const line = stripAnsi(text(record.line));
    const log = [...state.log, line].slice(-BUILD_LOG_LIMIT);
    const diagnostic = parseDiagnostic(line);
    return { ...state, log, diagnostics: diagnostic ? withDiagnostic(state.diagnostics, diagnostic) : state.diagnostics };
  }
  if (record.type !== 'status') {
    return state;
  }
  const message = text(record.message);
  switch (record.status) {
    case 'compiling':
      // The first of a build's `compiling` events starts it with a clean slate.
      return state.status === 'compiling'
        ? { ...state, message: message || state.message }
        : { status: 'compiling', message: message || 'Compiling…', log: [], diagnostics: [], errorDismissed: false };
    case 'error':
      return { ...state, status: 'error', message: message || 'Compilation failed', errorDismissed: false };
    case 'success':
    case 'ready':
      return { status: 'live', message, log: [], diagnostics: [], errorDismissed: false };
    default:
      return state;
  }
}

/**
 * Whether this event says a build has finished, so that its output is what
 * the page should now run. The stream replays nothing: an event that arrives
 * is about a build that ended after this page connected, whether or not the
 * page also saw that build start.
 */
export function isRebuilt(event: unknown): boolean {
  if (typeof event !== 'object' || event === null) {
    return false;
  }
  const record = event as Record<string, unknown>;
  return record.type === 'status' && (record.status === 'success' || record.status === 'ready');
}

/** Whether the compiler itself located an error; if not, the raw output has to be shown. */
export function hasLocatedError(state: BuildState): boolean {
  return state.diagnostics.some((d) => d.severity === 'error');
}

/** What "Copy error" puts on the clipboard. */
export function formatBuildError(state: BuildState): string {
  const lines = [state.message];
  for (const d of state.diagnostics) {
    const where = d.column === null ? `${d.file}:${d.line}` : `${d.file}:${d.line}:${d.column}`;
    lines.push(`${where}: ${d.severity}: ${d.message}`);
  }
  if (!hasLocatedError(state)) {
    // A linker or driver error has no file and line: it is only in the output.
    lines.push(...state.log.filter((line) => parseDiagnostic(line) === null));
  }
  return lines.filter((line) => line !== '').join('\n');
}

interface EventSourceLike {
  onopen: ((event: Event) => void) | null;
  onmessage: ((event: MessageEvent) => void) | null;
  onerror: ((event: Event) => void) | null;
  readyState: number;
  close(): void;
}

/**
 * Subscribes to `/build-stream`. A server without one answers 404; the
 * browser then closes the stream for good and `onUnavailable` is called.
 * A stream that merely drops is reconnected by the browser.
 */
export function openBuildStream(handlers: {
  onOpen: () => void;
  onEvent: (event: unknown) => void;
  onUnavailable: () => void;
}): (() => void) | null {
  if (typeof EventSource === 'undefined') {
    return null;
  }
  let source: EventSourceLike;
  try {
    source = new EventSource('/build-stream');
  } catch {
    return null;
  }
  source.onopen = () => handlers.onOpen();
  source.onmessage = (message) => {
    try {
      handlers.onEvent(JSON.parse(String(message.data)));
    } catch {
      // Not JSON: a comment or a keep-alive some proxy rewrote.
    }
  };
  source.onerror = () => {
    if (source.readyState === 2) {
      handlers.onUnavailable();
    }
  };
  return () => source.close();
}
