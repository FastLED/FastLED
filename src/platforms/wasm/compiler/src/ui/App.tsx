import { useCallback, useState, useSyncExternalStore } from 'react';
import { fastledRuntime } from '../engine/runtime.ts';
import { engineStore } from '../engine/store.ts';
import { CanvasViewport } from './CanvasViewport.tsx';
import { SketchControls } from './SketchControls.tsx';
import { TerminalDialog } from './TerminalDialog.tsx';
import { Toolbar } from './Toolbar.tsx';
import { UtilityDrawer, VideoSettingsModal } from './UtilityDrawer.tsx';

export function App() {
  const state = useSyncExternalStore(engineStore.subscribe, engineStore.getSnapshot);
  const [drawerOpen, setDrawerOpen] = useState(false);
  const [drawerTab, setDrawerTab] = useState<'console' | 'inspector'>('console');
  const [videoSettingsOpen, setVideoSettingsOpen] = useState(false);
  const [terminalOpen, setTerminalOpen] = useState(false);

  const handleCanvasReady = useCallback((canvas: HTMLCanvasElement) => {
    void fastledRuntime.attachCanvas(canvas);
  }, []);

  const handleToggleDrawer = useCallback(
    (tab: 'console' | 'inspector') => {
      if (drawerOpen && drawerTab === tab) {
        setDrawerOpen(false);
      } else {
        setDrawerTab(tab);
        setDrawerOpen(true);
      }
    },
    [drawerOpen, drawerTab],
  );

  const hasControls = state.uiElements.length > 0;

  return (
    <div className="fl-app">
      <Toolbar
        state={state}
        drawerOpen={drawerOpen}
        drawerTab={drawerTab}
        onToggleRunning={() => void fastledRuntime.setRunning(!state.running)}
        onSetGfxMode={(mode) => void fastledRuntime.setGfxMode(mode)}
        onToggleAutoBloom={() => void fastledRuntime.setAutoBloom(!state.autoBloom)}
        onExportPng={() => void fastledRuntime.exportSnapshot()}
        onOpenVideoSettings={() => setVideoSettingsOpen(true)}
        onToggleDrawer={handleToggleDrawer}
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
        state={state}
        open={drawerOpen}
        tab={drawerTab}
        onTabChange={setDrawerTab}
        onClose={() => setDrawerOpen(false)}
      />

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
