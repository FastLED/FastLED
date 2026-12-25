import { useEffect, useRef } from 'react';
import type { EngineState } from '../engine/types.ts';
import { LogHudOverlay } from './LogView.tsx';
import { countRender } from './renderCount.ts';

export interface CanvasViewportProps {
  state: EngineState;
  onCanvasReady: (canvas: HTMLCanvasElement) => void;
  onToggleRecord: () => void;
}

export function CanvasViewport({ state, onCanvasReady, onToggleRecord }: CanvasViewportProps) {
  countRender('CanvasViewport');
  const frameRef = useRef<HTMLDivElement | null>(null);
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const mountedRef = useRef(false);

  useEffect(() => {
    if (mountedRef.current || !canvasRef.current) {
      return;
    }
    mountedRef.current = true;
    onCanvasReady(canvasRef.current);
  }, [onCanvasReady]);

  const handleFullscreen = () => {
    const el = frameRef.current;
    if (!el) {
      return;
    }
    if (document.fullscreenElement) {
      void document.exitFullscreen().catch(() => {});
    } else if (typeof el.requestFullscreen === 'function') {
      void el.requestFullscreen().catch(() => {});
    }
  };

  return (
    <main className="fl-canvas-main" aria-label="LED simulation viewport">
      <div className="fl-canvas-frame" ref={frameRef}>
        <canvas
          id="myCanvas"
          ref={canvasRef}
          width={640}
          height={640}
          aria-label={`${state.title} LED canvas`}
        />

        <div className={`fl-canvas-hud${state.recording ? ' recording' : ''}`}>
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
            onClick={handleFullscreen}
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
