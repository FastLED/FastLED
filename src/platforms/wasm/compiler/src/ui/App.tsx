import { useCallback, useEffect, useState, useSyncExternalStore } from 'react';
import { fastledRuntime } from '../engine/runtime.ts';
import { engineStore } from '../engine/store.ts';
import { CanvasViewport } from './CanvasViewport.tsx';
import { HiddenLogOutput, useLogMode } from './LogView.tsx';
import { countRender } from './renderCount.ts';
import { isPlainKey, isTypingTarget } from './shortcuts.ts';
import { SketchControls } from './SketchControls.tsx';
import { TerminalDialog } from './TerminalDialog.tsx';
import { Toolbar } from './Toolbar.tsx';
import { UtilityDrawer, VideoSettingsModal } from './UtilityDrawer.tsx';

export function App() {
  countRender('App');
  const state = useSyncExternalStore(engineStore.subscribe, engineStore.getSnapshot);
  const logMode = useLogMode();
  const [inspectorOpen, setInspectorOpen] = useState(false);
  const [videoSettingsOpen, setVideoSettingsOpen] = useState(false);
  const [terminalOpen, setTerminalOpen] = useState(false);

  const handleCanvasReady = useCallback((canvas: HTMLCanvasElement) => {
    void fastledRuntime.attachCanvas(canvas);
  }, []);

  // The dock shows one panel at a time: the log console or the UI inspector.
  // While the inspector has it, the logs count as hidden, so warnings and
  // errors still reach the unread badge.
  useEffect(() => {
    if (logMode === 'dock') {
      setInspectorOpen(false);
    }
  }, [logMode]);

  const openInspector = useCallback(() => {
    if (engineStore.getLogView().mode === 'dock') {
      engineStore.setLogView({ mode: 'hidden' });
    }
    setInspectorOpen(true);
  }, []);

  const handleTabChange = useCallback(
    (tab: 'console' | 'inspector') => {
      if (tab === 'inspector') {
        openInspector();
      } else {
        engineStore.setLogView({ mode: 'dock' });
      }
    },
    [openInspector],
  );

  const handleCloseDrawer = useCallback(() => {
    setInspectorOpen(false);
    if (engineStore.getLogView().mode === 'dock') {
      engineStore.setLogView({ mode: 'hidden' });
    }
  }, []);

  useEffect(() => {
    const onKeyDown = (event: KeyboardEvent) => {
      if (event.defaultPrevented || !isPlainKey(event) || isTypingTarget(event.target)) {
        return;
      }
      if (event.key === '`') {
        event.preventDefault();
        engineStore.toggleLogMode('dock');
      } else if (event.key === 'o' || event.key === 'O') {
        event.preventDefault();
        engineStore.toggleLogMode('hud');
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, []);

  const hasControls = state.uiElements.length > 0;

  return (
    <div className="fl-app">
      <Toolbar
        state={state}
        inspectorOpen={inspectorOpen}
        onToggleRunning={() => void fastledRuntime.setRunning(!state.running)}
        onSetGfxMode={(mode) => void fastledRuntime.setGfxMode(mode)}
        onToggleAutoBloom={() => void fastledRuntime.setAutoBloom(!state.autoBloom)}
        onExportPng={() => void fastledRuntime.exportSnapshot()}
        onOpenVideoSettings={() => setVideoSettingsOpen(true)}
        onToggleInspector={inspectorOpen ? handleCloseDrawer : openInspector}
        onOpenTerminal={() => setTerminalOpen(true)}
      />

      <div className={`fl-workspace${hasControls ? '' : ' no-controls'}`}>
        <CanvasViewport
          state={state}
          onCanvasReady={handleCanvasReady}
          onToggleRecord={() => fastledRuntime.toggleRecording()}
        />
        <SketchControls
          uiElements={state.uiElements}
          description={state.description}
          audio={state.audio}
          runtime={fastledRuntime}
        />
      </div>

      <UtilityDrawer
        open={inspectorOpen || logMode === 'dock'}
        tab={inspectorOpen ? 'inspector' : 'console'}
        inspectorEvents={state.inspectorEvents}
        inspectorPaused={state.inspectorPaused}
        onTabChange={handleTabChange}
        onClose={handleCloseDrawer}
      />

      <HiddenLogOutput />

      <VideoSettingsModal
        open={videoSettingsOpen}
        settings={state.videoSettings}
        onSave={(next) => fastledRuntime.updateVideoSettings(next)}
        onClose={() => setVideoSettingsOpen(false)}
      />

      {state.terminalAvailable && (
        <TerminalDialog open={terminalOpen} onClose={() => setTerminalOpen(false)} />
      )}

      {state.toast && (
        <div className="fl-toast" role="status" aria-live="polite">
          {state.toast}
        </div>
      )}
    </div>
  );
}
