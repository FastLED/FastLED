import { useEffect, useRef, useState } from 'react';
import { engineStore } from '../engine/store.ts';
import { formatElapsed } from '../engine/telemetry.ts';
import type { EngineState } from '../engine/types.ts';
import { BuildErrorOverlay } from './BuildStatus.tsx';
import { LogHudOverlay } from './LogView.tsx';
import { countRender } from './renderCount.ts';
import {
  LedBadge,
  PixelInspector,
  ScreenMapOverlay,
  ViewportControls,
  useLedLayout,
  useViewport,
  useViewportGestures,
  viewTransformStyle,
} from './ViewportTools.tsx';

export interface CanvasViewportProps {
  state: EngineState;
  onCanvasReady: (canvas: HTMLCanvasElement) => void;
  onToggleRecord: () => void;
}

/**
 * `REC 00:14` while a recording runs. Mounted only for that time, and its
 * clock re-renders nothing but itself.
 */
function RecordingTimer() {
  const [now, setNow] = useState(() => performance.now());
  useEffect(() => {
    // Four checks a second, so the shown second is never late by more than 250 ms.
    const timer = window.setInterval(() => setNow(performance.now()), 250);
    return () => window.clearInterval(timer);
  }, []);
  const elapsed = formatElapsed(now - engineStore.getRecordingStartedAt());
  return (
    <span className="fl-rec-timer" role="timer" aria-label={`Recording, ${elapsed}`}>
      <span className="fl-rec-dot" aria-hidden="true" />
      REC {elapsed}
    </span>
  );
}

/** Puts the canvas frame, overlays included, into fullscreen, or takes it out. */
export function toggleCanvasFullscreen(): void {
  if (document.fullscreenElement) {
    void document.exitFullscreen().catch(() => {});
    return;
  }
  const frame = document.querySelector('.fl-canvas-frame');
  if (frame && typeof frame.requestFullscreen === 'function') {
    void frame.requestFullscreen().catch(() => {});
  }
}

export function CanvasViewport({ state, onCanvasReady, onToggleRecord }: CanvasViewportProps) {
  countRender('CanvasViewport');
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const frameRef = useRef<HTMLDivElement | null>(null);
  const view = useViewport();
  useViewportGestures(frameRef);
  // The layout is fetched only for the inspector and the overlay, and again
  // when the sketch restarts, the renderer changes or strips are added.
  const scene = `${state.canvasEpoch}|${state.gfxMode}|${state.strips.map((s) => `${s.id}:${s.numLeds}`).join(',')}`;
  const layout = useLedLayout(view.inspector || view.overlay, scene);

  // A sketch reset replaces the canvas element (see the key below), and each
  // new element is handed to the runtime once. The runtime ignores a repeat
  // call for a canvas it already has.
  useEffect(() => {
    if (canvasRef.current) {
      onCanvasReady(canvasRef.current);
    }
  }, [onCanvasReady, state.canvasEpoch]);

  return (
    <main className="fl-canvas-main" aria-label="LED simulation viewport">
      <div
        className="fl-canvas-frame"
        ref={frameRef}
        data-backdrop={view.backdrop}
        data-zoomed={view.zoom > 1}
        data-inspecting={view.inspector}
      >
        {/* Pan and zoom move this layer; the canvas's own size is never set. */}
        <div className="fl-canvas-stage" style={{ transform: viewTransformStyle(view) }}>
          <canvas
            key={state.canvasEpoch}
            id="myCanvas"
            ref={canvasRef}
            width={640}
            height={640}
            aria-label={`${state.title} LED canvas`}
          />
          {view.overlay && layout && <ScreenMapOverlay layout={layout} />}
        </div>

        <LedBadge strips={state.strips} />
        {state.terminalAvailable && <BuildErrorOverlay />}
        {view.inspector && <PixelInspector layout={layout} frameRef={frameRef} canvasRef={canvasRef} />}

        <div className={`fl-canvas-hud${state.recording ? ' recording' : ''}`}>
          <ViewportControls view={view} />
          {state.recording && <RecordingTimer />}
          {state.recordingSupported && (
            <button
              id="record-btn"
              type="button"
              className={`fl-hud-btn${state.recording ? ' recording' : ''}`}
              aria-label={state.recording ? 'Stop recording' : 'Start recording'}
              aria-pressed={state.recording}
              title={state.recording ? 'Stop recording' : 'Start recording'}
              onClick={onToggleRecord}
            >
              <svg width="16" height="16" viewBox="0 0 24 24" fill="currentColor" aria-hidden="true">
                {state.recording ? (
                  <rect x="6" y="6" width="12" height="12" rx="2" />
                ) : (
                  <circle cx="12" cy="12" r="7" />
                )}
              </svg>
            </button>
          )}
          <button
            type="button"
            className="fl-hud-btn"
            aria-label="Toggle fullscreen"
            title="Toggle fullscreen"
            onClick={toggleCanvasFullscreen}
          >
            <svg
              width="16"
              height="16"
              viewBox="0 0 24 24"
              fill="none"
              stroke="currentColor"
              strokeWidth="2"
              aria-hidden="true"
            >
              <path d="M8 3H5a2 2 0 0 0-2 2v3m18 0V5a2 2 0 0 0-2-2h-3m0 18h3a2 2 0 0 0 2-2v-3M3 16v3a2 2 0 0 0 2 2h3" />
            </svg>
          </button>
        </div>

        {/* A DOM layer, not part of the WebGL frame, so PNG and video captures stay clean. */}
        <LogHudOverlay />

        {state.status === 'booting' && (
          <div className="fl-canvas-overlay" role="status" aria-live="polite">
            <div className="fl-spinner" aria-hidden="true" />
            <span>Starting FastLED WASM…</span>
          </div>
        )}

        {state.status === 'error' && (
          <div className="fl-canvas-overlay error" role="alert">
            <strong>FastLED Runtime Error</strong>
            <span>{state.errorMessage ?? 'Unknown initialization error'}</span>
          </div>
        )}
      </div>
    </main>
  );
}
