import type { CSSProperties } from 'react';
import { useCallback, useEffect, useState, useSyncExternalStore } from 'react';
import { fastledRuntime } from '../engine/runtime.ts';
import { loadSessionState, saveSessionState } from '../engine/sessionState.ts';
import type { SessionState } from '../engine/sessionState.ts';
import { engineStore } from '../engine/store.ts';
import { CanvasViewport, toggleCanvasFullscreen } from './CanvasViewport.tsx';
import { HiddenLogOutput, useLogMode } from './LogView.tsx';
import { countRender } from './renderCount.ts';
import { ShortcutsModal } from './ShortcutsModal.tsx';
import { isPlainKey, isTypingTarget, isWidgetKeyTarget } from './shortcuts.ts';
import { SketchControls } from './SketchControls.tsx';
import { TerminalView } from './TerminalDialog.tsx';
import type { TerminalPlacement } from './TerminalDialog.tsx';
import { Toolbar } from './Toolbar.tsx';
import { resetViewportZoom } from './ViewportTools.tsx';
import { UtilityDrawer, VideoSettingsModal } from './UtilityDrawer.tsx';
import type { DrawerTab } from './UtilityDrawer.tsx';

/** What a hot reload brings back; a page that FastLED/cli does not serve starts closed. */
function restoredSession(): Pick<SessionState, 'panel' | 'terminalPlacement' | 'terminalDialogOpen'> {
  if (!engineStore.getSnapshot().terminalAvailable) {
    return { panel: null, terminalPlacement: 'dock', terminalDialogOpen: false };
  }
  const saved = loadSessionState();
  // The log console and a panel share the drawer; the log mode decides.
  const panel = engineStore.getLogView().mode === 'dock' ? null : saved.panel;
  return { panel, terminalPlacement: saved.terminalPlacement, terminalDialogOpen: saved.terminalDialogOpen };
}

export function App() {
  countRender('App');
  const state = useSyncExternalStore(engineStore.subscribe, engineStore.getSnapshot);
  const [restored] = useState(restoredSession);
  const logMode = useLogMode();
  // The drawer shows the log console (when the log mode is "dock"), or one
  // of these two panels.
  const [panel, setPanel] = useState<'inspector' | 'terminal' | null>(() => restored.panel);
  const inspectorOpen = panel === 'inspector';
  const [videoSettingsOpen, setVideoSettingsOpen] = useState(false);
  const [terminalPlacement, setTerminalPlacement] = useState<TerminalPlacement>(() => restored.terminalPlacement);
  const [terminalDialogOpen, setTerminalDialogOpen] = useState(() => restored.terminalDialogOpen);
  const [terminalHost, setTerminalHost] = useState<HTMLDivElement | null>(null);
  // Under FastLED/cli a reload is a hot reload: the drawer and the terminal
  // come back as they were.
  useEffect(() => {
    if (state.terminalAvailable) {
      saveSessionState({ panel, terminalPlacement, terminalDialogOpen });
    }
  }, [state.terminalAvailable, panel, terminalPlacement, terminalDialogOpen]);
  const [shortcutsOpen, setShortcutsOpen] = useState(false);

  const handleCanvasReady = useCallback((canvas: HTMLCanvasElement) => {
    void fastledRuntime.attachCanvas(canvas);
  }, []);

  // The dock shows one panel at a time: the log console or the UI inspector.
  // While the inspector has it, the logs count as hidden, so warnings and
  // errors still reach the unread badge.
  useEffect(() => {
    if (logMode === 'dock') {
      setPanel(null);
    }
  }, [logMode]);

  const openPanel = useCallback((next: 'inspector' | 'terminal') => {
    if (engineStore.getLogView().mode === 'dock') {
      engineStore.setLogView({ mode: 'hidden' });
    }
    setPanel(next);
  }, []);
  const openInspector = useCallback(() => openPanel('inspector'), [openPanel]);

  const handleTabChange = useCallback(
    (tab: DrawerTab) => {
      if (tab === 'console') {
        engineStore.setLogView({ mode: 'dock' });
      } else {
        if (tab === 'terminal') {
          // The tab is the docked terminal, wherever it was put last.
          setTerminalPlacement('dock');
          setTerminalDialogOpen(false);
        }
        openPanel(tab);
      }
    },
    [openPanel],
  );

  // The Terminal button shows the terminal where it was last put: in the
  // drawer, which leaves the canvas in view, or in its dialog.
  const openTerminal = useCallback(() => {
    if (terminalPlacement === 'dock') {
      openPanel('terminal');
    } else {
      setTerminalDialogOpen(true);
    }
  }, [terminalPlacement, openPanel]);

  const closeTerminal = useCallback(() => {
    setTerminalDialogOpen(false);
    setPanel((current) => (current === 'terminal' ? null : current));
  }, []);

  const moveTerminal = useCallback(
    (placement: TerminalPlacement) => {
      setTerminalPlacement(placement);
      if (placement === 'dock') {
        setTerminalDialogOpen(false);
        openPanel('terminal');
      } else {
        setPanel((current) => (current === 'terminal' ? null : current));
        setTerminalDialogOpen(true);
      }
    },
    [openPanel],
  );

  const handleCloseDrawer = useCallback(() => {
    setPanel(null);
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
        onOpenTerminal={openTerminal}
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
        open={panel !== null || logMode === 'dock'}
        tab={panel ?? 'console'}
        inspectorEvents={state.inspectorEvents}
        inspectorPaused={state.inspectorPaused}
        terminalAvailable={state.terminalAvailable}
        terminalHostRef={setTerminalHost}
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
        <TerminalView
          open={terminalPlacement === 'dock' ? panel === 'terminal' : terminalDialogOpen}
          placement={terminalPlacement}
          dockHost={terminalHost}
          onClose={closeTerminal}
          onPlacementChange={moveTerminal}
        />
      )}

      {state.toast && (
        <div className="fl-toast" role="status" aria-live="polite">
          {state.toast}
        </div>
      )}
    </div>
  );
}
