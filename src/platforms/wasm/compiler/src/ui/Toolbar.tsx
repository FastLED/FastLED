import { useState, useSyncExternalStore } from 'react';
import { engineStore } from '../engine/store.ts';
import type { EngineState, GfxMode } from '../engine/types.ts';
import { LogModeButtons } from './LogView.tsx';
import { countRender } from './renderCount.ts';

export interface ToolbarProps {
  state: EngineState;
  inspectorOpen: boolean;
  onToggleRunning: () => void;
  onSetGfxMode: (mode: GfxMode) => void;
  onToggleAutoBloom: () => void;
  onExportPng: () => void;
  onOpenVideoSettings: () => void;
  onToggleInspector: () => void;
  onOpenTerminal: () => void;
}

/** Telemetry updates a few times a second; only this pill re-renders for it. */
function PerfPill() {
  const perf = useSyncExternalStore(engineStore.subscribePerf, engineStore.getPerf);
  return (
    <div className="fl-perf-pill" aria-label="Performance telemetry">
      <span>{perf.fps.toFixed(0)} fps</span>
      <span aria-hidden="true">|</span>
      <span>{perf.frameTimeMs.toFixed(1)} ms</span>
    </div>
  );
}

export function Toolbar({
  state,
  inspectorOpen,
  onToggleRunning,
  onSetGfxMode,
  onToggleAutoBloom,
  onExportPng,
  onOpenVideoSettings,
  onToggleInspector,
  onOpenTerminal,
}: ToolbarProps) {
  countRender('Toolbar');
  const [infoOpen, setInfoOpen] = useState(false);

  return (
    <header className="fl-toolbar">
      <div className="fl-toolbar-brand">
        <span
          className={`fl-brand-dot${state.running ? '' : ' paused'}`}
          aria-hidden="true"
        />
        <h1 className="fl-sketch-title" title={state.title}>
          {state.title}
        </h1>
        {state.description && (
          <button
            type="button"
            className={`fl-btn icon-only${infoOpen ? ' active' : ''}`}
            aria-label="Sketch description"
            aria-expanded={infoOpen}
            onClick={() => setInfoOpen((prev) => !prev)}
            title="Show sketch description"
          >
            i
          </button>
        )}
        {infoOpen && state.description && (
          <div className="fl-info-popover" role="region" aria-label="Sketch description">
            {state.description}
          </div>
        )}
      </div>

      <nav className="fl-toolbar-nav" aria-label="FastLED controls">
        <button
          type="button"
          className={`fl-btn${state.running ? '' : ' active'}`}
          onClick={onToggleRunning}
          aria-pressed={!state.running}
          title={state.running ? 'Pause sketch loop' : 'Resume sketch loop'}
        >
          {state.running ? 'Pause' : 'Play'}
        </button>

        <PerfPill />

        <div className="fl-segmented" role="group" aria-label="Renderer mode">
          <button
            type="button"
            aria-pressed={state.gfxMode === 'bloom'}
            onClick={() => onSetGfxMode('bloom')}
          >
            Bloom
          </button>
          <button
            type="button"
            aria-pressed={state.gfxMode === 'tile'}
            onClick={() => onSetGfxMode('tile')}
          >
            Tile
          </button>
        </div>

        {state.gfxMode === 'bloom' && (
          <button
            type="button"
            className={`fl-btn${state.autoBloom ? ' active' : ''}`}
            aria-pressed={state.autoBloom}
            onClick={onToggleAutoBloom}
            title="Toggle automatic bloom post-processing"
          >
            Auto Bloom
          </button>
        )}

        <button
          type="button"
          className="fl-btn"
          onClick={onExportPng}
          title="Export current LED frame as PNG"
        >
          Save PNG
        </button>

        <button
          type="button"
          className="fl-btn"
          onClick={onOpenVideoSettings}
          title="Video recording settings"
        >
          Video
        </button>

        <LogModeButtons />

        <button
          type="button"
          className={`fl-btn${inspectorOpen ? ' active' : ''}`}
          aria-pressed={inspectorOpen}
          onClick={onToggleInspector}
        >
          UI Events
        </button>

        <a
          className="fl-btn"
          href="https://ledmapper.com"
          target="_blank"
          rel="noopener noreferrer"
          title="Open FastLED Video Mapper"
        >
          Mapper
        </a>

        {state.terminalAvailable && (
          <button
            id="terminal-open"
            type="button"
            className="fl-btn"
            onClick={onOpenTerminal}
            title="Open interactive CLI terminal"
          >
            Terminal
          </button>
        )}
      </nav>
    </header>
  );
}
