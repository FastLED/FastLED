import { useEffect, useMemo, useRef, useState } from 'react';
import { DEFAULT_VIDEO_SETTINGS, engineStore } from '../engine/store.ts';
import type { EngineState, VideoSettings } from '../engine/types.ts';

export interface UtilityDrawerProps {
  state: EngineState;
  open: boolean;
  tab: 'console' | 'inspector';
  onTabChange: (tab: 'console' | 'inspector') => void;
  onClose: () => void;
}

export function UtilityDrawer({ state, open, tab, onTabChange, onClose }: UtilityDrawerProps) {
  const [showDebug, setShowDebug] = useState(false);
  const [autoScroll, setAutoScroll] = useState(true);
  const [filter, setFilter] = useState('');
  const bodyRef = useRef<HTMLDivElement | null>(null);
  const consoleTabRef = useRef<HTMLButtonElement | null>(null);
  const inspectorTabRef = useRef<HTMLButtonElement | null>(null);

  const consoleText = useMemo(() => {
    const entries = showDebug
      ? [...state.serialLines, ...state.debugLines].sort((a, b) => a.id - b.id)
      : state.serialLines;
    if (entries.length === 0) {
      return showDebug ? '(no serial or engine logs yet)' : '(no sketch Serial output yet)';
    }
    return entries
      .map((entry) => (entry.channel === 'debug' ? `[debug] ${entry.text}` : entry.text))
      .join('\n');
  }, [state.serialLines, state.debugLines, showDebug]);

  const filteredEvents = useMemo(() => {
    const needle = filter.trim().toLowerCase();
    if (!needle) {
      return state.inspectorEvents;
    }
    return state.inspectorEvents.filter((ev) => JSON.stringify(ev.payload).toLowerCase().includes(needle));
  }, [state.inspectorEvents, filter]);

  useEffect(() => {
    if (!open || !autoScroll || !bodyRef.current) {
      return;
    }
    bodyRef.current.scrollTop = bodyRef.current.scrollHeight;
  }, [open, autoScroll, consoleText, filteredEvents.length]);

  if (!open) {
    // Keep a visually-hidden #output node synced with sketch serial output for
    // external test harnesses that read #output without opening the drawer.
    return (
      <pre id="output" style={{ display: 'none' }} aria-hidden="true">
        {consoleText}
      </pre>
    );
  }

  return (
    <section className="fl-drawer" aria-label="Developer utilities">
      <div className="fl-drawer-header">
        <div
          className="fl-drawer-tabs"
          role="tablist"
          aria-label="Utility panels"
          onKeyDown={(e) => {
            if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') {
              e.preventDefault();
              const next = tab === 'console' ? 'inspector' : 'console';
              onTabChange(next);
              if (next === 'console') {
                consoleTabRef.current?.focus();
              } else {
                inspectorTabRef.current?.focus();
              }
            }
          }}
        >
          <button
            ref={consoleTabRef}
            id="fl-tab-console"
            type="button"
            role="tab"
            className="fl-drawer-tab"
            aria-selected={tab === 'console'}
            aria-controls="fl-tabpanel-drawer"
            tabIndex={tab === 'console' ? 0 : -1}
            onClick={() => onTabChange('console')}
          >
            Serial Console ({state.serialLines.length})
          </button>
          <button
            ref={inspectorTabRef}
            id="fl-tab-inspector"
            type="button"
            role="tab"
            className="fl-drawer-tab"
            aria-selected={tab === 'inspector'}
            aria-controls="fl-tabpanel-drawer"
            tabIndex={tab === 'inspector' ? 0 : -1}
            onClick={() => onTabChange('inspector')}
          >
            JSON UI Inspector ({state.inspectorEvents.length})
          </button>
        </div>

        <div className="fl-drawer-actions">
          {tab === 'console' ? (
            <>
              <label style={{ display: 'inline-flex', alignItems: 'center', gap: 5, cursor: 'pointer' }}>
                <input
                  type="checkbox"
                  checked={showDebug}
                  onChange={(e) => setShowDebug(e.target.checked)}
                />
                <span>Engine debug</span>
              </label>
              <label style={{ display: 'inline-flex', alignItems: 'center', gap: 5, cursor: 'pointer' }}>
                <input
                  type="checkbox"
                  checked={autoScroll}
                  onChange={(e) => setAutoScroll(e.target.checked)}
                />
                <span>Follow</span>
              </label>
              <button
                type="button"
                className="fl-btn"
                onClick={() => {
                  void navigator.clipboard?.writeText(consoleText).then(
                    () => engineStore.showToast('Console copied'),
                    () => engineStore.showToast('Clipboard unavailable'),
                  );
                }}
              >
                Copy
              </button>
              <button
                type="button"
                className="fl-btn"
                onClick={() => engineStore.clearConsole(showDebug ? undefined : 'serial')}
              >
                Clear
              </button>
            </>
          ) : (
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
                className={`fl-btn${state.inspectorPaused ? ' active' : ''}`}
                onClick={() => engineStore.setInspectorPaused(!state.inspectorPaused)}
              >
                {state.inspectorPaused ? 'Resume' : 'Pause'}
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
            onClick={onClose}
          >
            ×
          </button>
        </div>
      </div>

      <div
        id="fl-tabpanel-drawer"
        className="fl-drawer-body"
        ref={bodyRef}
        role="tabpanel"
        aria-labelledby={tab === 'console' ? 'fl-tab-console' : 'fl-tab-inspector'}
      >
        {tab === 'console' ? (
          <pre id="output" className="fl-console-output">
            {consoleText}
          </pre>
        ) : (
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
        )}
      </div>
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

  useEffect(() => {
    setDraft(settings);
  }, [settings, open]);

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
          ×
        </button>
      </div>

      <div className="fl-dialog-body">
        <div className="fl-control">
          <label className="fl-control-label" htmlFor="video-codec">
            Video Codec
          </label>
          <select
            id="video-codec"
            className="fl-select-input"
            value={draft.videoCodec}
            onChange={(e) => setDraft((d) => ({ ...d, videoCodec: e.target.value }))}
          >
            <option value="video/mp4;codecs=avc1.42E01E">H.264 Baseline (MP4)</option>
            <option value="video/webm;codecs=vp8">VP8 (WebM — Fast)</option>
            <option value="video/webm;codecs=vp9">VP9 (WebM — Balanced)</option>
            <option value="video/webm">WebM (Auto)</option>
            <option value="video/webm;codecs=av1">AV1 (WebM — High Quality)</option>
          </select>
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
          onClick={() => setDraft({ ...DEFAULT_VIDEO_SETTINGS })}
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
