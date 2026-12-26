import { useState, useSyncExternalStore } from 'react';
import { FRAME_RATE_CHOICES, THEMES, engineStore } from '../engine/store.ts';
import type { EngineState, GfxMode } from '../engine/types.ts';
import { BuildBadge } from './BuildStatus.tsx';
import { InfoIcon, SidebarIcon, ThemeIcon } from './icons.tsx';
import { LogModeButtons } from './LogView.tsx';
import { PerfPill } from './TelemetryPopover.tsx';
import { countRender } from './renderCount.ts';

export interface ToolbarProps {
  state: EngineState;
  inspectorOpen: boolean;
  onToggleRunning: () => void;
  onStepFrame: () => void;
  onSetFrameRate: (frameRate: number) => void;
  onResetSketch: () => void;
  onOpenShortcuts: () => void;
  onSetGfxMode: (mode: GfxMode) => void;
  onToggleAutoBloom: () => void;
  onExportPng: () => void;
  onOpenVideoSettings: () => void;
  onToggleInspector: () => void;
  onOpenTerminal: () => void;
}

/** Speed is relative to the normal 60 loop() ticks per second. */
const FRAME_RATE_LABELS: Record<number, string> = {
  15: '0.25× · 15 fps',
  30: '0.5× · 30 fps',
  60: '1× · 60 fps',
  120: '2× · 120 fps',
  0: 'Uncapped (display rate)',
};

/** Shown while paused, so each step can be seen to advance exactly one frame. */
function FrameCounter() {
  const perf = useSyncExternalStore(engineStore.subscribePerf, engineStore.getPerf);
  return (
    <span className="fl-frame-counter" aria-label="Current frame" title="Frames the sketch has run">
      #{perf.frameCount}
    </span>
  );
}

/** The controls-sidebar toggle and the theme switch; they follow their own slice of the store. */
function ChromeButtons({ hasControls }: { hasControls: boolean }) {
  const chrome = useSyncExternalStore(engineStore.subscribeChrome, engineStore.getChrome);
  const index = THEMES.findIndex((t) => t.id === chrome.theme);
  const theme = THEMES[Math.max(0, index)];
  const next = THEMES[(Math.max(0, index) + 1) % THEMES.length];
  return (
    <>
      {hasControls && (
        <button
          type="button"
          className={`fl-btn icon-only${chrome.inspectorCollapsed ? '' : ' active'}`}
          aria-label="Controls sidebar"
          aria-pressed={!chrome.inspectorCollapsed}
          title={chrome.inspectorCollapsed ? 'Show the sketch controls' : 'Hide the sketch controls'}
          onClick={() => engineStore.setChrome({ inspectorCollapsed: !chrome.inspectorCollapsed })}
        >
          <SidebarIcon />
        </button>
      )}
      <button
        type="button"
        className="fl-btn icon-only"
        aria-label={`Theme: ${theme.label}`}
        title={`Theme: ${theme.label}. Click for ${next.label}`}
        onClick={() => engineStore.setChrome({ theme: next.id })}
      >
        <ThemeIcon />
      </button>
    </>
  );
}

/** The controls-sidebar toggle and the theme switch; they follow their own slice of the store. */
function ChromeButtons({ hasControls }: { hasControls: boolean }) {
  const chrome = useSyncExternalStore(engineStore.subscribeChrome, engineStore.getChrome);
  const index = THEMES.findIndex((t) => t.id === chrome.theme);
  const theme = THEMES[Math.max(0, index)];
  const next = THEMES[(Math.max(0, index) + 1) % THEMES.length];
  return (
    <>
      {hasControls && (
        <button
          type="button"
          className={`fl-btn icon-only${chrome.inspectorCollapsed ? '' : ' active'}`}
          aria-label="Controls sidebar"
          aria-pressed={!chrome.inspectorCollapsed}
          title={chrome.inspectorCollapsed ? 'Show the sketch controls' : 'Hide the sketch controls'}
          onClick={() => engineStore.setChrome({ inspectorCollapsed: !chrome.inspectorCollapsed })}
        >
          <SidebarIcon />
        </button>
      )}
      <button
        type="button"
        className="fl-btn icon-only"
        aria-label={`Theme: ${theme.label}`}
        title={`Theme: ${theme.label}. Click for ${next.label}`}
        onClick={() => engineStore.setChrome({ theme: next.id })}
      >
        <ThemeIcon />
      </button>
    </>
  );
}

export function Toolbar({
  state,
  inspectorOpen,
  onToggleRunning,
  onStepFrame,
  onSetFrameRate,
  onResetSketch,
  onOpenShortcuts,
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
            <InfoIcon />
          </button>
        )}
        {infoOpen && state.description && (
          <div className="fl-info-popover" role="region" aria-label="Sketch description">
            {state.description}
          </div>
        )}
      </div>

      <nav className="fl-toolbar-nav" aria-label="FastLED controls">
        <div className="fl-transport" role="group" aria-label="Playback">
          <button
            type="button"
            className={`fl-btn${state.running ? '' : ' active'}`}
            onClick={onToggleRunning}
            aria-pressed={!state.running}
            title={state.running ? 'Pause sketch loop (Space)' : 'Resume sketch loop (Space)'}
          >
            {state.running ? 'Pause' : 'Play'}
          </button>
          <button
            type="button"
            className="fl-btn"
            onClick={onStepFrame}
            disabled={state.running || state.status !== 'ready'}
            aria-label="Step one frame"
            title="Advance one frame while paused (. or →)"
          >
            Step +1
          </button>
          {!state.running && state.status === 'ready' && <FrameCounter />}
          <select
            className="fl-select-input fl-rate-select"
            aria-label="Playback speed"
            title="Target loop() rate. Frame-counted animations speed up or slow down with it; animations timed by millis() keep their pace."
            value={state.frameRate}
            onChange={(e) => onSetFrameRate(Number(e.target.value))}
          >
            {FRAME_RATE_CHOICES.map((rate) => (
              <option key={rate} value={rate}>
                {FRAME_RATE_LABELS[rate] ?? `${rate} fps`}
              </option>
            ))}
          </select>
          <button
            type="button"
            className="fl-btn"
            onClick={onResetSketch}
            disabled={state.status === 'booting'}
            title="Restart the sketch from setup() without reloading the page"
          >
            Reset
          </button>
        </div>

        {state.terminalAvailable && <BuildBadge />}

        <PerfPill state={state} />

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

        <ChromeButtons hasControls={state.uiElements.length > 0} />

        <button
          type="button"
          className="fl-btn icon-only"
          onClick={onOpenShortcuts}
          aria-label="Keyboard shortcuts"
          title="Keyboard shortcuts (?)"
        >
          ?
        </button>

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
