import { CloseIcon } from './icons.tsx';
import { useCallback, useEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import {
  DEFAULT_VIDEO_SETTINGS,
  LOG_DOCK_DEFAULT_HEIGHT,
  LOG_DOCK_MIN_HEIGHT,
  engineStore,
  maxLogDockHeight,
} from '../engine/store.ts';
import type { KeyboardEvent } from 'react';
import type { VideoSettings } from '../engine/types.ts';
import {
  QUALITY_PRESETS,
  matchingQualityPreset,
  pickSupportedMimeType,
  probeVideoCodecs,
} from '../engine/videoRecorder.ts';
import { LogDockPanel } from './LogView.tsx';

export interface UtilityDrawerProps {
  open: boolean;
  tab: DrawerTab;
  /** Adds the Terminal tab; true when FastLED/cli serves the page. */
  terminalAvailable?: boolean;
  /** Receives the terminal tab's panel, which the terminal is moved into. */
  terminalHostRef?: (host: HTMLDivElement | null) => void;
  onTabChange: (tab: DrawerTab) => void;
  onClose: () => void;
}

export type DrawerTab = 'console' | 'inspector' | 'terminal';

function wrapTab(event: KeyboardEvent<HTMLElement>) {
  if (
    event.key !== 'Tab' ||
    event.defaultPrevented ||
    event.nativeEvent.isComposing ||
    event.altKey ||
    event.ctrlKey ||
    event.metaKey
  ) {
    return;
  }
  const stops = event.currentTarget.querySelectorAll<HTMLElement>(
    '[tabindex="0"], button:not([tabindex="-1"]):enabled, input:enabled, select:enabled',
  );
  const first = stops[0];
  const last = stops[stops.length - 1];
  if (first && last && event.target === (event.shiftKey ? first : last)) {
    event.preventDefault();
    (event.shiftKey ? last : first).focus();
  }
}

const getDockHeight = (): number => engineStore.getLogView().dockHeight;
const getSerialCount = (): number => engineStore.getConsoleSnapshot().serialCount;
/** Arrow keys resize the dock by this many pixels. */
const RESIZE_KEY_STEP = 16;

/** The drag handle on the dock's top edge. Double-click restores the default height. */
function DrawerResizer({ height }: { height: number }) {
  const drag = useRef<{ startY: number; startHeight: number } | null>(null);
  // CSS caps the dock at 55vh, so after the window shrinks the dock can be
  // shorter than the stored height. Resizing starts from what is on screen.
  const visibleHeight = (handle: HTMLElement): number =>
    Math.round(handle.parentElement?.getBoundingClientRect().height ?? height);
  return (
    <div
      className="fl-drawer-resizer"
      role="separator"
      aria-orientation="horizontal"
      aria-label="Resize dock"
      aria-valuemin={LOG_DOCK_MIN_HEIGHT}
      aria-valuemax={maxLogDockHeight()}
      aria-valuenow={height}
      tabIndex={0}
      title="Drag to resize; double-click to reset"
      onPointerDown={(e) => {
        if (e.button !== 0) {
          return;
        }
        e.preventDefault();
        e.currentTarget.setPointerCapture(e.pointerId);
        drag.current = { startY: e.clientY, startHeight: visibleHeight(e.currentTarget) };
      }}
      onPointerMove={(e) => {
        if (drag.current) {
          // The store clamps to 120px..55vh.
          engineStore.setLogView({ dockHeight: drag.current.startHeight + (drag.current.startY - e.clientY) });
        }
      }}
      onPointerUp={() => {
        drag.current = null;
      }}
      onPointerCancel={() => {
        drag.current = null;
      }}
      onDoubleClick={() => engineStore.setLogView({ dockHeight: LOG_DOCK_DEFAULT_HEIGHT })}
      onKeyDown={(e) => {
        if (e.key === 'ArrowUp' || e.key === 'ArrowDown') {
          e.preventDefault();
          const step = e.key === 'ArrowUp' ? RESIZE_KEY_STEP : -RESIZE_KEY_STEP;
          engineStore.setLogView({ dockHeight: visibleHeight(e.currentTarget) + step });
        } else if (e.key === 'Home') {
          e.preventDefault();
          engineStore.setLogView({ dockHeight: LOG_DOCK_DEFAULT_HEIGHT });
        }
      }}
    />
  );
}

export function UtilityDrawer({
  open,
  tab,
  terminalAvailable = false,
  terminalHostRef,
  onTabChange,
  onClose,
}: UtilityDrawerProps) {
  const [filter, setFilter] = useState('');
  const bodyRef = useRef<HTMLDivElement | null>(null);
  const tablistRef = useRef<HTMLDivElement | null>(null);
  const height = useSyncExternalStore(engineStore.subscribeLogView, getDockHeight);
  const serialCount = useSyncExternalStore(engineStore.subscribeConsole, getSerialCount);
  const { events: inspectorEvents, paused: inspectorPaused } = useSyncExternalStore(
    engineStore.subscribeInspector,
    engineStore.getInspector,
  );
  const showInspector = open && tab === 'inspector';
  useEffect(() => {
    if (showInspector) {
      tablistRef.current?.querySelector<HTMLElement>('#fl-tab-inspector')?.focus();
    }
  }, [showInspector]);

  const closeDrawer = () => {
    onClose();
    if (showInspector) {
      document.getElementById('fl-ui-events')?.focus();
    }
  };

  const filteredEvents = useMemo(() => {
    const needle = filter.trim().toLowerCase();
    if (!needle) {
      return inspectorEvents;
    }
    return inspectorEvents.filter((ev) => JSON.stringify(ev.payload).toLowerCase().includes(needle));
  }, [inspectorEvents, filter]);

  const newestShownId = filteredEvents.length > 0 ? filteredEvents[filteredEvents.length - 1].id : null;
  useEffect(() => {
    if (showInspector && bodyRef.current) {
      bodyRef.current.scrollTop = bodyRef.current.scrollHeight;
    }
    // The newest event shown, not the count: a full buffer replaces events
    // one for one, and an event the filter hides is no reason to move.
  }, [showInspector, newestShownId]);

  if (!open) {
    return null;
  }

  return (
    <section
      className="fl-drawer"
      aria-label="Developer utilities"
      style={{ height }}
      onKeyDown={(event) => {
        // Keep the inspector keyboard loop local: the sketch and terminal
        // still own their keys when focus moves outside the inspector.
        if (!showInspector || event.defaultPrevented || event.nativeEvent.isComposing) {
          return;
        }
        if (event.key === 'Escape') {
          event.preventDefault();
          closeDrawer();
        } else {
          wrapTab(event);
        }
      }}
    >
      <DrawerResizer height={height} />
      <div className="fl-drawer-header">
        <div
          ref={tablistRef}
          className="fl-drawer-tabs"
          role="tablist"
          aria-label="Utility panels"
          onKeyDown={(e) => {
            if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') {
              e.preventDefault();
              const tabs: DrawerTab[] = terminalAvailable
                ? ['console', 'inspector', 'terminal']
                : ['console', 'inspector'];
              const step = e.key === 'ArrowRight' ? 1 : tabs.length - 1;
              const next = tabs[(Math.max(0, tabs.indexOf(tab)) + step) % tabs.length];
              onTabChange(next);
              tablistRef.current?.querySelector<HTMLElement>(`#fl-tab-${next}`)?.focus();
            }
          }}
        >
          <button
            id="fl-tab-console"
            type="button"
            role="tab"
            className="fl-drawer-tab"
            aria-selected={tab === 'console'}
            aria-controls="fl-tabpanel-drawer"
            tabIndex={tab === 'console' ? 0 : -1}
            onClick={() => onTabChange('console')}
          >
            Serial Console ({serialCount})
          </button>
          <button
            id="fl-tab-inspector"
            type="button"
            role="tab"
            className="fl-drawer-tab"
            aria-selected={tab === 'inspector'}
            aria-controls="fl-tabpanel-drawer"
            tabIndex={tab === 'inspector' ? 0 : -1}
            onClick={() => onTabChange('inspector')}
          >
            JSON UI Inspector ({inspectorEvents.length})
          </button>
          {terminalAvailable && (
            <button
              id="fl-tab-terminal"
              type="button"
              role="tab"
              className="fl-drawer-tab"
              aria-selected={tab === 'terminal'}
              aria-controls="fl-tabpanel-drawer"
              tabIndex={tab === 'terminal' ? 0 : -1}
              onClick={() => onTabChange('terminal')}
            >
              Terminal
            </button>
          )}
        </div>

        <div className="fl-drawer-actions">
          {tab === 'inspector' && (
            <>
              <input
                type="search"
                aria-label="Filter UI JSON events"
                placeholder="Filter events…"
                value={filter}
                onChange={(e) => setFilter(e.target.value)}
                className="fl-select-input"
                style={{ width: 'min(160px, 100%)', minWidth: 96, flex: '1 1 110px', height: 26 }}
              />
              <button
                type="button"
                className={`fl-btn${inspectorPaused ? ' active' : ''}`}
                onClick={() => engineStore.setInspectorPaused(!inspectorPaused)}
              >
                {inspectorPaused ? 'Resume' : 'Pause'}
              </button>
              <button
                type="button"
                className="fl-btn"
                onClick={() => engineStore.clearInspectorEvents()}
              >
                Clear
              </button>
            </>
          )}
          <button
            type="button"
            className="fl-btn icon-only"
            aria-label="Close utility drawer"
            onClick={closeDrawer}
          >
            <CloseIcon />
          </button>
        </div>
      </div>

      {tab === 'console' ? (
        <div
          id="fl-tabpanel-drawer"
          className="fl-drawer-body fl-drawer-body-log"
          role="tabpanel"
          aria-labelledby="fl-tab-console"
        >
          <LogDockPanel />
        </div>
      ) : tab === 'terminal' ? (
        // Empty for React: the terminal's own element is moved in here. The
        // key makes this its own element, not the other panels' one reused,
        // so leaving the tab takes the terminal off the page with it.
        <div
          key="terminal"
          id="fl-tabpanel-drawer"
          className="fl-drawer-body fl-terminal-dock"
          ref={terminalHostRef}
          role="tabpanel"
          aria-labelledby="fl-tab-terminal"
        />
      ) : (
        <div
          id="fl-tabpanel-drawer"
          className="fl-drawer-body"
          ref={bodyRef}
          role="tabpanel"
          tabIndex={0}
          aria-labelledby="fl-tab-inspector"
        >
          <div className="fl-inspector-list">
            {filteredEvents.length === 0 ? (
              <span style={{ color: 'var(--fl-text-muted)' }}>No UI JSON events captured yet.</span>
            ) : (
              filteredEvents.map((ev) => (
                <div key={ev.id} className="fl-inspector-row">
                  <span className={`fl-dir-badge ${ev.direction}`}>
                    {ev.direction === 'in' ? 'C++ → JS' : 'JS → C++'}
                  </span>
                  <span>{JSON.stringify(ev.payload)}</span>
                </div>
              ))
            )}
          </div>
        </div>
      )}
    </section>
  );
}

export interface VideoSettingsModalProps {
  open: boolean;
  settings: VideoSettings;
  onSave: (settings: VideoSettings) => void;
  onClose: () => void;
}

export function VideoSettingsModal({ open, settings, onSave, onClose }: VideoSettingsModalProps) {
  const dialogRef = useRef<HTMLDialogElement | null>(null);
  const [draft, setDraft] = useState<VideoSettings>(settings);
  // Asked each time the dialog opens: the answer belongs to this browser.
  const codecs = useMemo(() => (open ? probeVideoCodecs() : []), [open]);
  const [replaced, setReplaced] = useState<string | null>(null);

  // A codec this browser cannot record would fail when recording starts;
  // show the one that will be used instead, and say which one it replaces.
  const showUsable = useCallback((wanted: VideoSettings) => {
    const usable = pickSupportedMimeType(wanted.videoCodec);
    if (usable && usable !== wanted.videoCodec) {
      setDraft({ ...wanted, videoCodec: usable });
      setReplaced(wanted.videoCodec);
    } else {
      setDraft(wanted);
      setReplaced(null);
    }
  }, []);

  useEffect(() => {
    if (!open) {
      setDraft(settings);
      setReplaced(null);
      return;
    }
    showUsable(settings);
  }, [settings, open, showUsable]);

  const noCodec = open && codecs.every((c) => !c.supported);
  const label = (mime: string): string => codecs.find((c) => c.mime === mime)?.label ?? mime;
  const preset = matchingQualityPreset(draft);

  useEffect(() => {
    const dlg = dialogRef.current;
    if (!dlg) {
      return;
    }
    if (open && !dlg.open) {
      dlg.showModal();
    } else if (!open && dlg.open) {
      dlg.close();
    }
  }, [open]);

  return (
    <dialog
      id="video-settings-popup"
      ref={dialogRef}
      className="fl-dialog"
      aria-labelledby="video-settings-title"
      onKeyDown={wrapTab}
      onCancel={(e) => {
        e.preventDefault();
        onClose();
      }}
      onClick={(e) => {
        if (e.target === dialogRef.current) {
          onClose();
        }
      }}
    >
      <div className="fl-dialog-header">
        <h2 id="video-settings-title" className="fl-dialog-title">
          Video Recording Settings
        </h2>
        <button
          type="button"
          className="fl-btn icon-only"
          aria-label="Close video settings"
          onClick={onClose}
        >
          <CloseIcon />
        </button>
      </div>

      <div className="fl-dialog-body">
        <div className="fl-control">
          <span className="fl-control-label" id="video-quality-label">
            Quality
          </span>
          <div className="fl-segmented" role="group" aria-labelledby="video-quality-label">
            {QUALITY_PRESETS.map((p) => (
              <button
                key={p.id}
                type="button"
                aria-pressed={preset?.id === p.id}
                title={`${p.hint}. The recording keeps the canvas's resolution.`}
                onClick={() =>
                  setDraft((d) => ({ ...d, videoBitrate: p.videoBitrate, audioBitrate: p.audioBitrate, fps: p.fps }))
                }
              >
                {p.label}
              </button>
            ))}
          </div>
        </div>
        <div className="fl-control">
          <label className="fl-control-label" htmlFor="video-codec">
            Video Codec
          </label>
          <select
            id="video-codec"
            className="fl-select-input"
            value={draft.videoCodec}
            aria-describedby="video-codec-note"
            onChange={(e) => {
              setReplaced(null);
              setDraft((d) => ({ ...d, videoCodec: e.target.value }));
            }}
          >
            {codecs.map((c) => (
              <option key={c.mime} value={c.mime} disabled={!c.supported}>
                {c.supported ? c.label : `${c.label} — not supported by this browser`}
              </option>
            ))}
          </select>
          <p id="video-codec-note" className="fl-control-note" role="status">
            {noCodec
              ? 'This browser cannot record any of these codecs.'
              : replaced
                ? `${label(replaced)} is not supported by this browser. Using ${label(draft.videoCodec)}.`
                : ''}
          </p>
        </div>

        <div className="fl-control">
          <div className="fl-control-row">
            <label className="fl-control-label" htmlFor="video-bitrate">
              Video Bitrate (Mbps)
            </label>
            <span className="fl-control-value">{draft.videoBitrate} Mbps</span>
          </div>
          <input
            id="video-bitrate"
            className="fl-slider-input"
            type="range"
            min={1}
            max={50}
            step={0.5}
            value={draft.videoBitrate}
            onChange={(e) =>
              setDraft((d) => ({ ...d, videoBitrate: Number.parseFloat(e.target.value) }))
            }
          />
        </div>

        <div className="fl-control">
          <label className="fl-control-label" htmlFor="audio-codec">
            Audio Codec
          </label>
          <select
            id="audio-codec"
            className="fl-select-input"
            value={draft.audioCodec}
            onChange={(e) => setDraft((d) => ({ ...d, audioCodec: e.target.value }))}
          >
            <option value="aac">AAC (MP4)</option>
            <option value="opus">Opus (WebM)</option>
            <option value="vorbis">Vorbis</option>
          </select>
        </div>

        <div className="fl-control">
          <div className="fl-control-row">
            <label className="fl-control-label" htmlFor="audio-bitrate">
              Audio Bitrate (kbps)
            </label>
            <span className="fl-control-value">{draft.audioBitrate} kbps</span>
          </div>
          <input
            id="audio-bitrate"
            className="fl-slider-input"
            type="range"
            min={32}
            max={320}
            step={16}
            value={draft.audioBitrate}
            onChange={(e) =>
              setDraft((d) => ({ ...d, audioBitrate: Number.parseInt(e.target.value, 10) }))
            }
          />
        </div>

        <div className="fl-control">
          <label className="fl-control-label" htmlFor="video-fps">
            Frame Rate (FPS)
          </label>
          <select
            id="video-fps"
            className="fl-select-input"
            value={draft.fps}
            onChange={(e) => setDraft((d) => ({ ...d, fps: Number.parseInt(e.target.value, 10) }))}
          >
            <option value={60}>60 FPS</option>
            <option value={30}>30 FPS</option>
            <option value={25}>25 FPS</option>
            <option value={24}>24 FPS</option>
          </select>
        </div>
      </div>

      <div className="fl-dialog-footer">
        <button
          id="video-settings-reset"
          type="button"
          className="fl-btn"
          onClick={() => showUsable({ ...DEFAULT_VIDEO_SETTINGS })}
        >
          Reset Defaults
        </button>
        <button id="video-settings-cancel" type="button" className="fl-btn" onClick={onClose}>
          Cancel
        </button>
        <button
          id="video-settings-apply"
          type="button"
          className="fl-btn active"
          onClick={() => {
            onSave(draft);
            onClose();
          }}
        >
          Apply
        </button>
      </div>
    </dialog>
  );
}
