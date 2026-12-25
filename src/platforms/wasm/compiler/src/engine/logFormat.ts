/**
 * Pure helpers for the log views: filtering, search, timestamps and export.
 */

import type { ConsoleEntry, LogFilter, LogTimestampMode } from './types.ts';

export interface LogMatcher {
  /** Null when the search box is empty. */
  test: ((plain: string) => boolean) | null;
  /** Set when the regular expression does not compile; the search then matches literally. */
  error: string | null;
}

/**
 * `buildLogMatcher` matches on the UI thread. The log views use it for plain
 * text, and for regular expressions only where no worker can be started:
 * `RegexSearch` otherwise runs them off the UI thread with a deadline.
 *
 * On the UI thread a pattern that backtracks exponentially would freeze the
 * page, so the worst shape, a repeated group that itself contains a
 * repetition, is refused here. That is a heuristic; other slow patterns get
 * through. A pattern that is accepted always sees the whole line.
 */
const NESTED_QUANTIFIER_RE = /\([^()]*[+*}][^()]*\)\s*(?:[+*]|\{\d)/;

export function buildLogMatcher(query: string, regex: boolean): LogMatcher {
  if (query === '') {
    return { test: null, error: null };
  }
  const needle = query.toLowerCase();
  const literal = (plain: string): boolean => plain.toLowerCase().includes(needle);
  if (!regex) {
    return { test: literal, error: null };
  }
  if (NESTED_QUANTIFIER_RE.test(query)) {
    return { test: literal, error: 'Nested repetition such as (a+)+ is too slow to search with; matching literally' };
  }
  try {
    const pattern = new RegExp(query, 'i');
    return { test: (plain) => pattern.test(plain), error: null };
  } catch (error) {
    return { test: literal, error: error instanceof Error ? error.message : String(error) };
  }
}

/** What a regular expression that ran out of time is replaced with. */
export function timedOutLogMatcher(query: string): LogMatcher {
  return {
    test: buildLogMatcher(query, false).test,
    error: 'This pattern took too long on a log line; matching it as plain text',
  };
}

/**
 * What a regular expression is replaced with on a page that cannot start the
 * worker it is matched in. It is never run on the UI thread, where one slow
 * line would stop the page.
 */
export function workerlessLogMatcher(query: string): LogMatcher {
  const literal = buildLogMatcher(query, false).test;
  try {
    new RegExp(query, 'i');
  } catch (error) {
    return { test: literal, error: error instanceof Error ? error.message : String(error) };
  }
  return {
    test: literal,
    error: 'Regular expressions need a web worker, which this page cannot start; matching it as plain text',
  };
}

function passesFilter(entry: ConsoleEntry, filter: LogFilter): boolean {
  switch (filter) {
    case 'serial':
      return entry.channel === 'serial';
    case 'engine':
      return entry.channel === 'debug';
    case 'warn':
      return entry.level === 'warn';
    case 'error':
      return entry.level === 'error';
    default:
      return true;
  }
}

export function filterLogEntries(
  entries: readonly ConsoleEntry[],
  filter: LogFilter,
  matcher: LogMatcher,
): readonly ConsoleEntry[] {
  if (filter === 'all' && matcher.test === null) {
    return entries;
  }
  const test = matcher.test;
  return entries.filter((entry) => passesFilter(entry, filter) && (test === null || test(entry.plain)));
}

function pad(value: number, width: number): string {
  return String(value).padStart(width, '0');
}

/** `epoch` is the wall-clock time relative timestamps count from. */
export function formatLogTimestamp(timestamp: number, mode: LogTimestampMode, epoch: number): string {
  if (mode === 'relative') {
    return `+${(Math.max(0, timestamp - epoch) / 1000).toFixed(3)}s`;
  }
  if (mode === 'clock') {
    const date = new Date(timestamp);
    return `${pad(date.getHours(), 2)}:${pad(date.getMinutes(), 2)}:${pad(date.getSeconds(), 2)}.${pad(date.getMilliseconds(), 3)}`;
  }
  return '';
}

/** One plain-text line per entry, as written to the clipboard and to `.log` files. */
export function formatLogText(
  entries: readonly ConsoleEntry[],
  mode: LogTimestampMode,
  epoch: number,
): string {
  return entries
    .map((entry) => {
      const parts: string[] = [];
      if (mode !== 'off') {
        parts.push(formatLogTimestamp(entry.timestamp, mode, epoch));
      }
      if (entry.channel === 'debug') {
        parts.push('[engine]');
      }
      if (entry.level !== 'log') {
        parts.push(`[${entry.level}]`);
      }
      parts.push(entry.count > 1 ? `${entry.plain} (x${entry.count})` : entry.plain);
      return parts.join(' ');
    })
    .join('\n');
}

export function logFileName(title: string, now: Date): string {
  const slug = title.replace(/[^A-Za-z0-9._-]+/g, '-').replace(/^-+|-+$/g, '') || 'fastled';
  const stamp = `${now.getFullYear()}${pad(now.getMonth() + 1, 2)}${pad(now.getDate(), 2)}-${pad(now.getHours(), 2)}${pad(now.getMinutes(), 2)}${pad(now.getSeconds(), 2)}`;
  return `${slug}-${stamp}.log`;
}
