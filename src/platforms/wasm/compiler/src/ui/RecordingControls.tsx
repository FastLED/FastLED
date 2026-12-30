import { useRef, useSyncExternalStore } from 'react';
import { uiRecordingSession } from '../engine/uiRecordingSession.ts';

/** Record, replay, save and load the changes made to the sketch's controls. */
export function RecordingControls() {
  const { recording, playback, sketchReady, available, changeCount } = useSyncExternalStore(
    uiRecordingSession.subscribe,
    uiRecordingSession.getSnapshot,
  );
  const fileRef = useRef<HTMLInputElement | null>(null);

  const replayLabel = playback === 'playing' ? 'Pause replay' : playback === 'paused' ? 'Resume replay' : 'Replay';
  const onReplay = (): void => {
    if (playback === 'playing') {
      uiRecordingSession.pausePlayback();
    } else {
      uiRecordingSession.startPlayback();
    }
  };

  return (
    <div className="fl-ui-recording" role="group" aria-label="Control recording">
      <button
        type="button"
        className={`fl-btn${recording ? ' active' : ''}`}
        aria-pressed={recording}
        disabled={playback !== 'stopped' || (!recording && !sketchReady)}
        onClick={() => (recording ? uiRecordingSession.stopRecording() : uiRecordingSession.startRecording())}
        title="Record changes made to the controls"
      >
        {recording ? `Stop (${changeCount})` : 'Record actions'}
      </button>
      <button type="button" className="fl-btn" disabled={recording || !available || !sketchReady} onClick={onReplay}>
        {replayLabel}
      </button>
      {playback !== 'stopped' && (
        <button type="button" className="fl-btn" onClick={() => uiRecordingSession.stopPlayback()}>
          Stop replay
        </button>
      )}
      <button type="button" className="fl-btn" disabled={recording || !available} onClick={() => uiRecordingSession.saveToFile()}>
        Save actions
      </button>
      <button
        type="button"
        className="fl-btn"
        disabled={recording || playback !== 'stopped'}
        onClick={() => fileRef.current?.click()}
      >
        Load actions
      </button>
      <input
        ref={fileRef}
        type="file"
        accept="application/json,.json"
        hidden
        aria-label="Action recording file"
        onChange={(event) => {
          const file = event.target.files?.[0];
          // Allows the same file to be chosen again.
          event.target.value = '';
          if (file) void uiRecordingSession.loadFile(file);
        }}
      />
    </div>
  );
}
