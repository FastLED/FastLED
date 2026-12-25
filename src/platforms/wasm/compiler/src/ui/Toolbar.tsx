import { useState } from 'react';
import type { EngineState, GfxMode } from '../engine/types.ts';

export interface ToolbarProps {
  state: EngineState;
  drawerOpen: boolean;
  drawerTab: 'console' | 'inspector';
  onToggleRunning: () => void;
  onSetGfxMode: (mode: GfxMode) => void;
  onToggleAutoBloom: () => void;
  onExportPng: () => void;
  onOpenVideoSettings: () => void;
  onToggleDrawer: (tab: 'console' | 'inspector') => void;
  onOpenTerminal: () => void;
}

export function Toolbar({
  state,
  drawerOpen,
  drawerTab,
  onToggleRunning,
  onSetGfxMode,
  onToggleAutoBloom,
  onExportPng,
  onOpenVideoSettings,
  onToggleDrawer,
  onOpenTerminal,
}: ToolbarProps) {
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

        <div className="fl-perf-pill" aria-label="Performance telemetry">
          <span>{state.perf.fps.toFixed(0)} fps</span>
          <span aria-hidden="true">|</span>
          <span>{state.perf.frameTimeMs.toFixed(1)} ms</span>
        </div>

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

        <button
          type="button"
          className={`fl-btn${drawerOpen && drawerTab === 'console' ? ' active' : ''}`}
          aria-pressed={drawerOpen && drawerTab === 'console'}
          onClick={() => onToggleDrawer('console')}
        >
          Console
        </button>

        <button
          type="button"
          className={`fl-btn${drawerOpen && drawerTab === 'inspector' ? ' active' : ''}`}
          aria-pressed={drawerOpen && drawerTab === 'inspector'}
          onClick={() => onToggleDrawer('inspector')}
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
