import type { CSSProperties } from 'react';
import { useCallback, useEffect, useState, useSyncExternalStore } from 'react';
import { fastledRuntime } from '../engine/runtime.ts';
import { engineStore } from '../engine/store.ts';
import { CanvasViewport, toggleCanvasFullscreen } from './CanvasViewport.tsx';
import { HiddenLogOutput, useLogMode } from './LogView.tsx';
import { countRender } from './renderCount.ts';
import { ShortcutsModal } from './ShortcutsModal.tsx';
import { isPlainKey, isTypingTarget, isWidgetKeyTarget } from './shortcuts.ts';
import { SketchControls } from './SketchControls.tsx';
import { TerminalDialog } from './TerminalDialog.tsx';
import { Toolbar } from './Toolbar.tsx';
import { resetViewportZoom } from './ViewportTools.tsx';
import { UtilityDrawer, VideoSettingsModal } from './UtilityDrawer.tsx';

export function App() {
  countRender('App');
  const state = useSyncExternalStore(engineStore.subscribe, engineStore.getSnapshot);
  const logMode = useLogMode();
  const [inspectorOpen, setInspectorOpen] = useState(false);
  const [videoSettingsOpen, setVideoSettingsOpen] = useState(false);
  const [terminalOpen, setTerminalOpen] = useState(false);
  const [shortcutsOpen, setShortcutsOpen] = useState(false);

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
      // A modal dialog (video settings, terminal, this cheat sheet) owns the keyboard.
      if (
        event.defaultPrevented ||
        !isPlainKey(event) ||
        isTypingTarget(event.target) ||
        document.querySelector('dialog[open]') !== null
      ) {
        return;
      }
      const state = engineStore.getSnapshot();
      const widgetHasKey = isWidgetKeyTarget(event.target);
      let handled = true;
      switch (event.key) {
        case ' ':
          if (widgetHasKey) {
            return; // Space activates the focused button.
          }
          void fastledRuntime.setRunning(!state.running);
          break;
        case '.':
          void fastledRuntime.stepFrame();
          break;
        case 'ArrowRight':
          if (widgetHasKey) {
            return;
          }
          void fastledRuntime.stepFrame();
          break;
        case 'r':
        case 'R':
          if (state.recordingSupported) {
            fastledRuntime.toggleRecording();
          }
          break;
        case 's':
        case 'S':
          void fastledRuntime.exportSnapshot();
          break;
        case 'f':
        case 'F':
          toggleCanvasFullscreen();
          break;
        case '`':
          engineStore.toggleLogMode('dock');
          break;
        case 'o':
        case 'O':
          engineStore.toggleLogMode('hud');
          break;
        case '0':
          resetViewportZoom();
          break;
        case 'i':
        case 'I':
          engineStore.setViewport({ inspector: !engineStore.getViewport().inspector });
          break;
        case 'm':
        case 'M':
          engineStore.setViewport({ overlay: !engineStore.getViewport().overlay });
          break;
        case '?':
          setShortcutsOpen(true);
          break;
        default:
          handled = false;
      }
      if (handled) {
        event.preventDefault();
      }
    };
    window.addEventListener('keydown', onKeyDown);
    return () => window.removeEventListener('keydown', onKeyDown);
  }, []);

  const hasControls = state.uiElements.length > 0;
  const chrome = useSyncExternalStore(engineStore.subscribeChrome, engineStore.getChrome);

  return (
    <div className="fl-app">
      <Toolbar
        state={state}
        inspectorOpen={inspectorOpen}
        onToggleRunning={() => void fastledRuntime.setRunning(!state.running)}
        onStepFrame={() => void fastledRuntime.stepFrame()}
        onSetFrameRate={(frameRate) => void fastledRuntime.setFrameRate(frameRate)}
        onResetSketch={() => fastledRuntime.resetSketch()}
        onOpenShortcuts={() => setShortcutsOpen(true)}
        onSetGfxMode={(mode) => void fastledRuntime.setGfxMode(mode)}
        onToggleAutoBloom={() => void fastledRuntime.setAutoBloom(!state.autoBloom)}
        onExportPng={() => void fastledRuntime.exportSnapshot()}
        onOpenVideoSettings={() => setVideoSettingsOpen(true)}
        onToggleInspector={inspectorOpen ? handleCloseDrawer : openInspector}
        onOpenTerminal={() => setTerminalOpen(true)}
      />

      <div
        className={`fl-workspace${hasControls ? '' : ' no-controls'}${chrome.inspectorCollapsed ? ' inspector-collapsed' : ''}`}
        style={{ '--fl-inspector-width': `${chrome.inspectorWidth}px` } as CSSProperties}
      >
        <CanvasViewport
          state={state}
          onCanvasReady={handleCanvasReady}
          onToggleRecord={() => fastledRuntime.toggleRecording()}
        />
        <SketchControls
          uiElements={state.uiElements}
          title={state.title}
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

      <ShortcutsModal open={shortcutsOpen} onClose={() => setShortcutsOpen(false)} />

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
