/**
 * Real-time sketch logs: the docked pane, the canvas overlay, and the toolbar
 * buttons that switch between them.
 *
 * Everything here reads the log through `engineStore.subscribeConsole`, so a
 * sketch printing on every frame re-renders these components and no others.
 */

import { memo, useEffect, useLayoutEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import type { CSSProperties } from 'react';
import { parseAnsi } from '../engine/ansi.ts';
import {
  buildLogMatcher,
  filterLogEntries,
  workerlessLogMatcher,
  formatLogText,
  formatLogTimestamp,
  logFileName,
  timedOutLogMatcher,
} from '../engine/logFormat.ts';
import type { LogMatcher } from '../engine/logFormat.ts';
import { RegexSearch } from '../engine/regexSearch.ts';
import {
  LOG_HUD_LINE_CHOICES,
  LOG_HUD_MAX_OPACITY,
  LOG_HUD_MIN_OPACITY,
  engineStore,
} from '../engine/store.ts';
import type {
  ConsoleEntry,
  ConsoleSnapshot,
  LogFilter,
  LogMode,
  LogTimestampMode,
  LogViewState,
} from '../engine/types.ts';
import { downloadBlob } from '../engine/videoRecorder.ts';
import { countRender } from './renderCount.ts';

/** Relative timestamps count from when the page loaded. */
const LOG_EPOCH = Date.now();
/** How close to the end the list must be scrolled to keep following new lines. */
const FOLLOW_SLACK_PX = 24;
/** How long the overlay stays lit after the last line before auto-fade dims it. */
const HUD_FADE_DELAY_MS = 4000;

const TIMESTAMP_ORDER: readonly LogTimestampMode[] = ['off', 'relative', 'clock'];
const TIMESTAMP_LABELS: Record<LogTimestampMode, string> = {
  off: 'Time: off',
  relative: 'Time: +s',
  clock: 'Time: clock',
};

const getLogMode = (): LogMode => engineStore.getLogView().mode;
const getUnreadWarn = (): number => engineStore.getConsoleSnapshot().unreadWarn;
const getUnreadError = (): number => engineStore.getConsoleSnapshot().unreadError;

export function useLogMode(): LogMode {
  return useSyncExternalStore(engineStore.subscribeLogView, getLogMode);
}

function useLogView(): LogViewState {
  return useSyncExternalStore(engineStore.subscribeLogView, engineStore.getLogView);
}

function useConsoleSnapshot(): ConsoleSnapshot {
  return useSyncExternalStore(engineStore.subscribeConsole, engineStore.getConsoleSnapshot);
}

interface FilteredLog {
  snapshot: ConsoleSnapshot;
  view: LogViewState;
  entries: readonly ConsoleEntry[];
  matcher: LogMatcher;
}

const subscribeToNothing = (): (() => void) => () => {};
const versionZero = (): number => 0;

/**
 * The search as a matcher. A regular expression is run in a worker, so a
 * slow pattern cannot freeze the page: a line counts as not matching until
 * its verdict arrives, a frame or two later, and a pattern that misses its
 * deadline is matched as plain text from then on.
 */
const NO_SEARCH: LogMatcher = { test: null, error: null };

function useLogMatcher(view: LogViewState, entries: readonly ConsoleEntry[]): LogMatcher {
  const search = useMemo(
    () => (view.regex && view.query !== '' ? RegexSearch.create(view.query) : null),
    [view.query, view.regex],
  );
  const version = useSyncExternalStore(
    search ? search.subscribe : subscribeToNothing,
    search ? search.getVersion : versionZero,
  );
  useEffect(() => {
    if (!search) {
      return undefined;
    }
    // Only the lines the level filter shows: a hidden line must not cost
    // time, or be the one the pattern gives up on.
    search.request(filterLogEntries(entries, view.filter, NO_SEARCH));
    return undefined;
  }, [search, entries, view.filter]);
  useEffect(() => () => search?.dispose(), [search]);
  return useMemo(() => {
    if (!view.regex || view.query === '') {
      return buildLogMatcher(view.query, false);
    }
    if (!search || search.state === 'unavailable') {
      // An invalid pattern, or no worker to match it in.
      return workerlessLogMatcher(view.query);
    }
    if (search.state === 'timedOut') {
      return timedOutLogMatcher(view.query);
    }
    return { test: (plain: string) => search.matches(plain), error: null };
    // `version` is what changes when verdicts arrive.
  }, [search, version, view.query, view.regex]);
}

function useFilteredLog(): FilteredLog {
  const snapshot = useConsoleSnapshot();
  const view = useLogView();
  const matcher = useLogMatcher(view, snapshot.entries);
  const entries = useMemo(
    () => filterLogEntries(snapshot.entries, view.filter, matcher),
    [snapshot.entries, view.filter, matcher],
  );
  return { snapshot, view, entries, matcher };
}

const LogRow = memo(function LogRow({
  entry,
  timestamps,
}: {
  entry: ConsoleEntry;
  timestamps: LogTimestampMode;
}) {
  const spans = useMemo(() => parseAnsi(entry.text), [entry.text]);
  return (
    <div className="fl-log-row" data-level={entry.level} data-channel={entry.channel}>
      {timestamps !== 'off' && (
        <span className="fl-log-time">{formatLogTimestamp(entry.timestamp, timestamps, LOG_EPOCH)}</span>
      )}
      <span className="fl-log-text">
        {entry.channel === 'debug' && <span className="fl-log-tag">engine</span>}
        {spans.map((span, index) => {
          if (!span.fg && !span.bg && !span.bold && !span.dim && !span.italic && !span.underline) {
            return span.text;
          }
          const style: CSSProperties = {};
          if (span.fg) style.color = span.fg;
          if (span.bg) style.backgroundColor = span.bg;
          if (span.bold) style.fontWeight = 700;
          if (span.dim) style.opacity = 0.65;
          if (span.italic) style.fontStyle = 'italic';
          if (span.underline) style.textDecoration = 'underline';
          return (
            <span key={index} style={style}>
              {span.text}
            </span>
          );
        })}
      </span>
      {entry.count > 1 && (
        <span className="fl-log-count" title={`Repeated ${entry.count} times in a row`}>
          ×{entry.count}
        </span>
      )}
    </div>
  );
});

/**
 * A scrolling list of log rows that follows new lines until the reader
 * scrolls up, then offers a way back to the latest line.
 */
function LogList({
  id,
  entries,
  timestamps,
  emptyText,
}: {
  id?: string;
  entries: readonly ConsoleEntry[];
  timestamps: LogTimestampMode;
  emptyText: string;
}) {
  const listRef = useRef<HTMLDivElement | null>(null);
  const lastScrollTop = useRef(0);
  const lastClientHeight = useRef(0);
  const [following, setFollowing] = useState(true);
  const [pausedAfterId, setPausedAfterId] = useState(0);

  useLayoutEffect(() => {
    const el = listRef.current;
    if (!el || !following) {
      return;
    }
    el.scrollTop = el.scrollHeight;
    lastScrollTop.current = el.scrollTop;
    lastClientHeight.current = el.clientHeight;
  }, [entries, following, timestamps]);

  // Resizing the pane fires no scroll event when it shrinks, so re-pin here.
  // The observer stays attached while paused: it records the new height, so
  // the next scroll is not mistaken for a resize, and a pane that grew until
  // the reader is at the end again goes back to following.
  const followingRef = useRef(following);
  followingRef.current = following;
  const lastEntryId = entries.length > 0 ? entries[entries.length - 1].id : 0;
  const lastEntryIdRef = useRef(lastEntryId);
  lastEntryIdRef.current = lastEntryId;
  const pause = () => {
    setFollowing(false);
    setPausedAfterId(lastEntryIdRef.current);
  };
  /**
   * Whether the reader has scrolled up, as opposed to the pane having been
   * resized. A resize alone leaves a followed list exactly at its end (it
   * grew) or exactly where it was (it shrank), so a list that is higher
   * than before and not at the end was moved by the reader, however little.
   */
  const readerLeftEnd = (el: HTMLDivElement): boolean =>
    el.scrollTop < lastScrollTop.current - 1 && el.scrollHeight - el.scrollTop - el.clientHeight > 1;
  useEffect(() => {
    const el = listRef.current;
    if (!el || typeof ResizeObserver === 'undefined') {
      return undefined;
    }
    const observer = new ResizeObserver(() => {
      const widthChanged = el.clientWidth !== lastClientWidth;
      lastClientWidth = el.clientWidth;
      if (el.clientHeight === lastClientHeight.current) {
        // A change in width only rewraps the lines: the list is as high as
        // it was, but its end has moved.
        if (widthChanged && followingRef.current) {
          el.scrollTop = el.scrollHeight;
          lastScrollTop.current = el.scrollTop;
        }
        return; // Otherwise the first report, or a height the scroll handler has dealt with.
      }
      lastClientHeight.current = el.clientHeight;
      if (followingRef.current) {
        if (readerLeftEnd(el)) {
          // The reader scrolled up in the same frame; the scroll event has
          // not arrived yet, and pinning now would throw their scroll away.
          pause();
        } else {
          el.scrollTop = el.scrollHeight;
        }
      } else if (el.scrollHeight - el.scrollTop - el.clientHeight <= 1) {
        setFollowing(true);
      }
      lastScrollTop.current = el.scrollTop;
    });
    lastClientHeight.current = el.clientHeight;
    let lastClientWidth = el.clientWidth;
    observer.observe(el);
    return () => observer.disconnect();
  }, []);

  const handleScroll = () => {
    const el = listRef.current;
    if (!el) {
      return;
    }
    const top = el.scrollTop;
    const atEnd = el.scrollHeight - top - el.clientHeight <= FOLLOW_SLACK_PX;
    if (el.clientHeight !== lastClientHeight.current) {
      lastClientHeight.current = el.clientHeight;
      if (following && !readerLeftEnd(el)) {
        el.scrollTop = el.scrollHeight;
        lastScrollTop.current = el.scrollTop;
        return;
      }
    }
    if (top < lastScrollTop.current - 1) {
      // Any upward scroll pauses, however small: tested before the at-end
      // slack, or a slow scroll would be snapped back on every new line.
      // The list growing under the reader never moves scrollTop up.
      if (following) {
        pause();
      }
    } else if (atEnd) {
      setFollowing(true);
    }
    lastScrollTop.current = top;
  };

  let newLines = 0;
  if (!following) {
    for (let i = entries.length - 1; i >= 0 && entries[i].id > pausedAfterId; i -= 1) {
      newLines += 1;
    }
  }

  return (
    <div className="fl-log-pane">
      <div
        id={id}
        ref={listRef}
        className="fl-log-list"
        role="log"
        aria-live="off"
        aria-label="Sketch log"
        tabIndex={0}
        onScroll={handleScroll}
      >
        {entries.length === 0 ? (
          <div className="fl-log-empty">{emptyText}</div>
        ) : (
          entries.map((entry) => <LogRow key={entry.id} entry={entry} timestamps={timestamps} />)
        )}
      </div>
      {!following && (
        <button type="button" className="fl-log-jump" onClick={() => setFollowing(true)}>
          Jump to latest{newLines > 0 ? ` (${newLines} new)` : ''}
        </button>
      )}
    </div>
  );
}

function emptyLogText(view: LogViewState, total: number): string {
  if (total > 0) {
    return '(no log lines match the current search and filter)';
  }
  return view.filter === 'serial' ? '(no sketch Serial output yet)' : '(no log output yet)';
}

/** Search, level filter, timestamps, copy, download and clear. Shared by both views. */
function LogControls({ snapshot, view, entries, matcher }: FilteredLog) {
  const filters: Array<{ key: LogFilter; label: string }> = [
    { key: 'all', label: 'All' },
    { key: 'serial', label: 'Serial' },
    { key: 'warn', label: snapshot.warnCount > 0 ? `Warn ${snapshot.warnCount}` : 'Warn' },
    { key: 'error', label: snapshot.errorCount > 0 ? `Error ${snapshot.errorCount}` : 'Error' },
    { key: 'engine', label: 'Engine' },
  ];
  const nextTimestamps = TIMESTAMP_ORDER[(TIMESTAMP_ORDER.indexOf(view.timestamps) + 1) % TIMESTAMP_ORDER.length];
  const exportText = () => formatLogText(entries, view.timestamps, LOG_EPOCH);

  return (
    <div className="fl-log-controls" role="toolbar" aria-label="Log tools">
      <input
        type="search"
        className="fl-select-input fl-log-search"
        aria-label="Search logs"
        aria-invalid={matcher.error !== null}
        title={matcher.error ?? 'Show only lines that contain this text'}
        placeholder={view.regex ? 'Search logs (regex)…' : 'Search logs…'}
        value={view.query}
        onChange={(e) => engineStore.setLogView({ query: e.target.value })}
      />
      <button
        type="button"
        className={`fl-btn fl-log-btn${view.regex ? ' active' : ''}`}
        aria-pressed={view.regex}
        aria-label="Regular expression search"
        title="Treat the search text as a regular expression"
        onClick={() => engineStore.setLogView({ regex: !view.regex })}
      >
        .*
      </button>
      <div className="fl-segmented fl-log-filters" role="group" aria-label="Log filter">
        {filters.map(({ key, label }) => (
          <button
            key={key}
            type="button"
            data-filter={key}
            aria-pressed={view.filter === key}
            onClick={() => engineStore.setLogView({ filter: key })}
          >
            {label}
          </button>
        ))}
      </div>
      <button
        type="button"
        className={`fl-btn fl-log-btn${view.timestamps === 'off' ? '' : ' active'}`}
        aria-label={`Timestamps: ${view.timestamps}`}
        title="Cycle timestamps: off, seconds since page load, wall clock"
        onClick={() => engineStore.setLogView({ timestamps: nextTimestamps })}
      >
        {TIMESTAMP_LABELS[view.timestamps]}
      </button>
      <button
        type="button"
        className="fl-btn fl-log-btn"
        title="Copy the lines shown to the clipboard"
        onClick={() => {
          const clipboard = navigator.clipboard;
          if (!clipboard) {
            engineStore.showToast('Clipboard unavailable');
            return;
          }
          void clipboard.writeText(exportText()).then(
            () => engineStore.showToast('Logs copied'),
            () => engineStore.showToast('Clipboard unavailable'),
          );
        }}
      >
        Copy All
      </button>
      <button
        type="button"
        className="fl-btn fl-log-btn"
        title="Download the lines shown as a .log file"
        onClick={() => {
          const blob = new Blob([`${exportText()}\n`], { type: 'text/plain;charset=utf-8' });
          downloadBlob(blob, logFileName(engineStore.getSnapshot().title, new Date()));
        }}
      >
        Download .log
      </button>
      <button
        type="button"
        className="fl-btn fl-log-btn"
        title="Discard all log lines"
        onClick={() => engineStore.clearConsole()}
      >
        Clear
      </button>
    </div>
  );
}

/** The log pane docked below the canvas. Harnesses read `#output`, not this list. */
export function LogDockPanel() {
  countRender('LogDockPanel');
  const log = useFilteredLog();
  return (
    <div className="fl-log-dock">
      <LogControls {...log} />
      <LogList
        id="fl-log-dock-list"
        entries={log.entries}
        timestamps={log.view.timestamps}
        emptyText={emptyLogText(log.view, log.snapshot.entries.length)}
      />
    </div>
  );
}

/** The hidden `#output` holds at most this many lines, newest last. */
const HIDDEN_OUTPUT_MAX_LINES = 2000;

/**
 * Sketch Serial output as plain text in a hidden `#output`, for test
 * harnesses. It is the same in every log mode: never filtered, and a
 * repeated line is written once per occurrence, so a harness counting lines
 * sees what the sketch printed whatever the log view is showing.
 */
export function HiddenLogOutput() {
  const snapshot = useConsoleSnapshot();
  const text = useMemo(() => {
    const newestFirst: string[] = [];
    for (let i = snapshot.entries.length - 1; i >= 0 && newestFirst.length < HIDDEN_OUTPUT_MAX_LINES; i -= 1) {
      const entry = snapshot.entries[i];
      if (entry.channel !== 'serial') {
        continue;
      }
      const copies = Math.min(entry.count, HIDDEN_OUTPUT_MAX_LINES - newestFirst.length);
      for (let n = 0; n < copies; n += 1) {
        newestFirst.push(entry.plain);
      }
    }
    return newestFirst.reverse().join('\n');
  }, [snapshot.entries]);
  return (
    <pre id="output" hidden aria-hidden="true">
      {text}
    </pre>
  );
}

/** Mounted inside `.fl-canvas-frame`; renders only in the overlay log mode. */
export function LogHudOverlay() {
  const mode = useLogMode();
  return mode === 'hud' ? <LogHud /> : null;
}

function LogHud() {
  countRender('LogHud');
  const log = useFilteredLog();
  const { view, entries } = log;
  const [pointerInside, setPointerInside] = useState(false);
  const [focusInside, setFocusInside] = useState(false);
  const interactive = view.hudPinned || pointerInside || focusInside;

  // Auto-fade dims the overlay once the sketch has been quiet for a while. The
  // faded state names the last line it was set for, so the next line un-fades
  // the overlay without a state update of its own.
  const last = entries.length > 0 ? entries[entries.length - 1] : undefined;
  const activity = last ? `${last.id}:${last.count}` : '';
  const [fadedAt, setFadedAt] = useState<string | null>(null);
  const canFade = view.hudAutoFade && !interactive;
  useEffect(() => {
    if (!canFade) {
      return undefined;
    }
    const timer = setTimeout(() => setFadedAt(activity), HUD_FADE_DELAY_MS);
    return () => clearTimeout(timer);
  }, [activity, canFade]);
  const faded = canFade && fadedAt === activity;

  // Click-through shows just the tail; an interactive overlay scrolls all of it.
  const shown = interactive ? entries : entries.slice(-view.hudLines);
  const style = {
    '--fl-hud-opacity': view.hudOpacity,
    '--fl-hud-lines': view.hudLines,
  } as CSSProperties;

  return (
    <section
      className="fl-log-hud"
      aria-label="Sketch log overlay"
      data-interactive={interactive}
      data-pinned={view.hudPinned}
      data-faded={faded}
      style={style}
      // Unpinned, only the handle takes pointer input, so the pointer can only
      // enter through it; once interactive, it can re-enter anywhere.
      onPointerEnter={() => setPointerInside(true)}
      onPointerLeave={() => setPointerInside(false)}
      onFocus={(e) => {
        // Keyboard focus and text fields hold the overlay open. A mouse click
        // on one of its buttons does not, or it would stay interactive after
        // the pointer has left.
        setFocusInside(e.target.matches(':focus-visible'));
      }}
      onBlur={(e) => {
        if (!e.currentTarget.contains(e.relatedTarget)) {
          setFocusInside(false);
        }
      }}
    >
      <div className="fl-log-hud-header">
        <button
          type="button"
          className="fl-log-hud-pin"
          aria-pressed={view.hudPinned}
          aria-label="Pin log overlay"
          title={
            view.hudPinned
              ? 'Unpin: let clicks pass through to the canvas'
              : 'Pin: keep the overlay interactive for scrolling and selecting text'
          }
          onPointerEnter={() => setPointerInside(true)}
          onClick={() => engineStore.setLogView({ hudPinned: !view.hudPinned })}
        >
          <svg width="12" height="12" viewBox="0 0 24 24" fill="currentColor" aria-hidden="true">
            <path d="M14 3l7 7-2 2-1-1-4 4 1 4-2 2-4-4-5 5v-2l4-4-4-4 2-2 4 1 4-4-1-1z" />
          </svg>
          <span>Logs</span>
        </button>
        {interactive && (
          <div className="fl-log-hud-options">
            <label className="fl-log-hud-field" title="Overlay background opacity">
              <span>Opacity</span>
              <input
                type="range"
                aria-label="Log overlay opacity"
                min={LOG_HUD_MIN_OPACITY * 100}
                max={LOG_HUD_MAX_OPACITY * 100}
                step={1}
                value={Math.round(view.hudOpacity * 100)}
                onChange={(e) => engineStore.setLogView({ hudOpacity: Number(e.target.value) / 100 })}
              />
              <span className="fl-log-hud-value">{Math.round(view.hudOpacity * 100)}%</span>
            </label>
            <label className="fl-log-hud-field">
              <span>Lines</span>
              <select
                aria-label="Log overlay line count"
                value={view.hudLines}
                onChange={(e) => engineStore.setLogView({ hudLines: Number(e.target.value) })}
              >
                {LOG_HUD_LINE_CHOICES.map((lines) => (
                  <option key={lines} value={lines}>
                    {lines}
                  </option>
                ))}
              </select>
            </label>
            <label className="fl-log-hud-field" title="Dim the overlay while the sketch prints nothing">
              <input
                type="checkbox"
                checked={view.hudAutoFade}
                onChange={(e) => engineStore.setLogView({ hudAutoFade: e.target.checked })}
              />
              <span>Auto-fade</span>
            </label>
            <button
              type="button"
              className="fl-btn fl-log-btn"
              title="Move the logs to the pane below the canvas"
              onClick={() => engineStore.setLogView({ mode: 'dock' })}
            >
              Dock
            </button>
            <button
              type="button"
              className="fl-btn fl-log-btn"
              aria-label="Hide log overlay"
              title="Hide the log overlay"
              onClick={() => engineStore.setLogView({ mode: 'hidden' })}
            >
              Hide
            </button>
          </div>
        )}
      </div>
      {interactive && <LogControls {...log} />}
      <LogList
        entries={shown}
        timestamps={view.timestamps}
        emptyText={emptyLogText(view, log.snapshot.entries.length)}
      />
    </section>
  );
}

/** Toolbar buttons for the two log views; pressing the active one hides the logs. */
export function LogModeButtons() {
  countRender('LogModeButtons');
  const mode = useLogMode();
  const unreadWarn = useSyncExternalStore(engineStore.subscribeConsole, getUnreadWarn);
  const unreadError = useSyncExternalStore(engineStore.subscribeConsole, getUnreadError);
  const unread = unreadWarn + unreadError;
  const unreadLabel =
    unread > 0
      ? `${unreadError} unread error${unreadError === 1 ? '' : 's'}, ${unreadWarn} unread warning${unreadWarn === 1 ? '' : 's'}`
      : '';

  return (
    <div className="fl-segmented fl-log-modes" role="group" aria-label="Log view">
      <button
        type="button"
        data-log-mode="dock"
        aria-pressed={mode === 'dock'}
        title="Show logs in a pane below the canvas (`)"
        onClick={() => engineStore.toggleLogMode('dock')}
      >
        Console
        {unread > 0 && (
          <span
            className="fl-log-badge"
            data-level={unreadError > 0 ? 'error' : 'warn'}
            role="status"
            aria-label={unreadLabel}
            title={unreadLabel}
          >
            {unread > 99 ? '99+' : unread}
          </span>
        )}
      </button>
      <button
        type="button"
        data-log-mode="hud"
        aria-pressed={mode === 'hud'}
        title="Overlay logs on the canvas (O)"
        onClick={() => engineStore.toggleLogMode('hud')}
      >
        HUD
      </button>
    </div>
  );
}
