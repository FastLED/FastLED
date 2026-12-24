import { memo, useCallback, useEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import type { CSSProperties } from 'react';
import type { FastLEDRuntime } from '../engine/runtime.ts';
import { engineStore } from '../engine/store.ts';
import type {
  AudioState,
  AudioUIElement,
  ButtonUIElement,
  CheckboxUIElement,
  DropdownUIElement,
  HelpUIElement,
  NumberUIElement,
  SliderUIElement,
  UIElement,
  UIValue,
} from '../engine/types.ts';

function useControlValue(id: string | number, fallback: UIValue): UIValue {
  const subscribe = useCallback(
    (listener: () => void) => engineStore.subscribeUiValue(id, listener),
    [id],
  );
  const getSnapshot = useCallback(() => {
    const current = engineStore.getUiValue(id);
    return current !== undefined ? current : fallback;
  }, [id, fallback]);
  return useSyncExternalStore(subscribe, getSnapshot);
}

function formatSliderValue(value: number, step: number | undefined): string {
  if (!Number.isFinite(value)) {
    return '0';
  }
  const s = step && step > 0 ? step : 0.01;
  if (Number.isInteger(s) && s >= 1) {
    return String(Math.round(value));
  }
  const decimals = Math.min(3, Math.max(1, (String(s).split('.')[1] ?? '').length));
  return value.toFixed(decimals);
}

function formatDuration(sec: number): string {
  if (!Number.isFinite(sec) || sec <= 0) {
    return '0:00';
  }
  const mins = Math.floor(sec / 60);
  const rem = Math.floor(sec % 60);
  return `${mins}:${rem.toString().padStart(2, '0')}`;
}

const SliderControl = memo(function SliderControl({
  element,
  runtime,
}: {
  element: SliderUIElement;
  runtime: FastLEDRuntime;
}) {
  const raw = useControlValue(element.id, element.value);
  const value = typeof raw === 'number' ? raw : element.value;
  const inputId = `slider-${element.id}`;
  const step = element.step && element.step > 0 ? element.step : 0.01;
  const span = element.max - element.min;
  const pct = span > 0 ? Math.max(0, Math.min(100, ((value - element.min) / span) * 100)) : 0;
  const sliderStyle = { '--fl-slider-pct': `${pct.toFixed(2)}%` } as CSSProperties;

  return (
    <div className="fl-control ui-control slider-control">
      <div className="fl-control-row">
        <label className="fl-control-label" htmlFor={inputId} title={element.name}>
          {element.name}
        </label>
        <span className="fl-control-value">{formatSliderValue(value, step)}</span>
      </div>
      <input
        id={inputId}
        className="fl-slider-input"
        style={sliderStyle}
        type="range"
        min={element.min}
        max={element.max}
        step={step}
        value={value}
        onChange={(event) => runtime.setUiValue(element.id, Number.parseFloat(event.target.value))}
      />
    </div>
  );
});

const DropdownControl = memo(function DropdownControl({
  element,
  runtime,
}: {
  element: DropdownUIElement;
  runtime: FastLEDRuntime;
}) {
  const raw = useControlValue(element.id, element.value);
  const value = typeof raw === 'number' ? raw : element.value;
  const inputId = `dropdown-${element.id}`;
  return (
    <div className="fl-control ui-control">
      <label className="fl-control-label" htmlFor={inputId} title={element.name}>
        {element.name}
      </label>
      <select
        id={inputId}
        className="fl-select-input"
        value={value}
        onChange={(event) =>
          runtime.setUiValue(element.id, Number.parseInt(event.target.value, 10), true)
        }
      >
        {element.options.map((opt, index) => (
          <option key={`${element.id}-${index}`} value={index}>
            {opt}
          </option>
        ))}
      </select>
    </div>
  );
});

const CheckboxControl = memo(function CheckboxControl({
  element,
  runtime,
}: {
  element: CheckboxUIElement;
  runtime: FastLEDRuntime;
}) {
  const raw = useControlValue(element.id, Boolean(element.value));
  const checked = typeof raw === 'boolean' ? raw : Boolean(raw);
  const inputId = `checkbox-${element.id}`;
  return (
    <div className="fl-control ui-control">
      <label className="fl-checkbox-label" htmlFor={inputId}>
        <span className="fl-control-label" title={element.name}>
          {element.name}
        </span>
        <input
          id={inputId}
          className="fl-checkbox-input"
          type="checkbox"
          checked={checked}
          onChange={(event) => runtime.setUiValue(element.id, event.target.checked, true)}
        />
      </label>
    </div>
  );
});

const NumberControl = memo(function NumberControl({
  element,
  runtime,
}: {
  element: NumberUIElement;
  runtime: FastLEDRuntime;
}) {
  const raw = useControlValue(element.id, element.value);
  const value = typeof raw === 'number' ? raw : element.value;
  const inputId = `number-${element.id}`;
  const [draft, setDraft] = useState(String(value));

  useEffect(() => {
    setDraft(String(value));
  }, [value]);

  return (
    <div className="fl-control ui-control">
      <div className="fl-control-row">
        <label className="fl-control-label" htmlFor={inputId} title={element.name}>
          {element.name}
        </label>
        <input
          id={inputId}
          className="fl-number-input"
          type="number"
          min={element.min}
          max={element.max}
          step={element.step ?? 'any'}
          value={draft}
          onChange={(event) => {
            const rawText = event.target.value;
            setDraft(rawText);
            const parsed = Number.parseFloat(rawText);
            if (Number.isFinite(parsed)) {
              runtime.setUiValue(element.id, parsed);
            }
          }}
          onBlur={() => {
            const parsed = Number.parseFloat(draft);
            if (Number.isFinite(parsed)) {
              setDraft(String(parsed));
            } else {
              setDraft(String(value));
            }
          }}
        />
      </div>
    </div>
  );
});

const ButtonControl = memo(function ButtonControl({
  element,
  runtime,
}: {
  element: ButtonUIElement;
  runtime: FastLEDRuntime;
}) {
  const raw = useControlValue(element.id, Boolean(element.pressed ?? element.value ?? false));
  const pressed = Boolean(raw);
  const release = () => {
    if (pressed) {
      runtime.setUiValue(element.id, false, true);
    }
  };
  return (
    <div className="fl-control ui-control">
      <button
        id={`button-${element.id}`}
        type="button"
        className={`fl-action-btn${pressed ? ' pressed' : ''}`}
        aria-pressed={pressed}
        onPointerDown={() => runtime.setUiValue(element.id, true, true)}
        onPointerUp={release}
        onPointerCancel={release}
        onPointerLeave={release}
        onBlur={release}
        onKeyDown={(e) => {
          if (e.repeat) return;
          if (e.key === ' ' || e.key === 'Enter') runtime.setUiValue(element.id, true, true);
        }}
        onKeyUp={(e) => {
          if (e.key === ' ' || e.key === 'Enter') release();
        }}
      >
        {element.name}
      </button>
    </div>
  );
});

const AudioInputControl = memo(function AudioInputControl({
  element,
  audio,
  runtime,
}: {
  element: AudioUIElement;
  audio: AudioState;
  runtime: FastLEDRuntime;
}) {
  const fileInputRef = useRef<HTMLInputElement | null>(null);

  return (
    <div className="fl-control ui-control" aria-label={element.name}>
      <input
        ref={fileInputRef}
        type="file"
        accept="audio/*"
        style={{ display: 'none' }}
        onChange={(event) => {
          const file = event.target.files?.[0];
          if (file) {
            void runtime.audio.loadFile(file);
          }
          event.target.value = '';
        }}
      />

      <div className="fl-audio-actions">
        <button
          type="button"
          className={`fl-audio-btn${audio.source === 'file' ? ' active' : ''}`}
          onClick={() => fileInputRef.current?.click()}
        >
          <svg
            width="15"
            height="15"
            viewBox="0 0 24 24"
            fill="none"
            stroke="currentColor"
            strokeWidth="2"
            aria-hidden="true"
          >
            <path d="M9 18V5l12-2v13" />
            <circle cx="6" cy="18" r="3" />
            <circle cx="18" cy="16" r="3" />
          </svg>
          <span>Audio File</span>
        </button>

        <button
          type="button"
          className={`fl-audio-btn${audio.source === 'mic' ? ' active' : ''}`}
          aria-pressed={audio.source === 'mic'}
          onClick={() => {
            if (audio.source === 'mic') {
              runtime.audio.stop();
            } else {
              void runtime.audio.startMicrophone();
            }
          }}
        >
          <svg
            width="15"
            height="15"
            viewBox="0 0 24 24"
            fill="none"
            stroke="currentColor"
            strokeWidth="2"
            aria-hidden="true"
          >
            <rect x="9" y="2" width="6" height="12" rx="3" />
            <path d="M5 10a7 7 0 0 0 14 0M12 19v3" />
          </svg>
          <span>{audio.source === 'mic' ? 'Stop Mic' : 'Microphone'}</span>
        </button>
      </div>

      {audio.source !== 'none' && (
        <>
          <div className="fl-audio-meta">
            <span title={audio.fileName ?? ''}>{audio.fileName ?? 'Active input'}</span>
            {audio.source === 'file' && (
              <div style={{ display: 'flex', gap: 6, alignItems: 'center' }}>
                <button
                  type="button"
                  className="fl-btn"
                  onClick={() => runtime.audio.toggleFilePlayback()}
                >
                  {audio.playing ? 'Pause' : 'Play'}
                </button>
                <button type="button" className="fl-btn" onClick={() => runtime.audio.stop()}>
                  Stop
                </button>
              </div>
            )}
          </div>

          {audio.source === 'file' && audio.duration > 0 && (
            <div className="fl-control">
              <input
                type="range"
                className="fl-slider-input"
                aria-label="Audio playback position"
                min={0}
                max={audio.duration}
                step={0.1}
                value={audio.currentTime}
                onChange={(e) => runtime.audio.seekFile(Number.parseFloat(e.target.value))}
              />
              <div className="fl-audio-meta">
                <span>{formatDuration(audio.currentTime)}</span>
                <span>{formatDuration(audio.duration)}</span>
              </div>
            </div>
          )}

          <div className="fl-audio-meter" aria-label="Audio input level">
            <div
              className="fl-audio-meter-fill"
              style={{ width: `${Math.round(audio.level * 100)}%` }}
            />
          </div>
        </>
      )}

      {audio.error && (
        <div className="fl-audio-error" role="alert">
          {audio.error}
        </div>
      )}
    </div>
  );
});

const HelpControl = memo(function HelpControl({ element }: { element: HelpUIElement }) {
  const raw = (element.markdownContent ?? element.text ?? '').trim();
  const lines = raw.split(/\n+/).filter(Boolean);
  return (
    <div className="fl-help-body">
      {lines.map((line, i) => (
        <p key={`${element.id}-line-${i}`}>{line}</p>
      ))}
    </div>
  );
});

interface ControlGroup {
  name: string;
  items: UIElement[];
}

const GroupCard = memo(function GroupCard({
  group,
  audio,
  runtime,
}: {
  group: ControlGroup;
  audio: AudioState;
  runtime: FastLEDRuntime;
}) {
  const [expanded, setExpanded] = useState(true);

  return (
    <section className="fl-group-card" aria-label={group.name}>
      <button
        type="button"
        className="fl-group-header"
        aria-expanded={expanded}
        onClick={() => setExpanded((prev) => !prev)}
      >
        <span>{group.name}</span>
        <span aria-hidden="true">{expanded ? '▾' : '▸'}</span>
      </button>

      {expanded && (
        <div className="fl-group-body">
          {group.items.map((el) => {
            const key = String(el.id);
            switch (el.type) {
              case 'slider':
                return <SliderControl key={key} element={el} runtime={runtime} />;
              case 'dropdown':
                return <DropdownControl key={key} element={el} runtime={runtime} />;
              case 'checkbox':
                return <CheckboxControl key={key} element={el} runtime={runtime} />;
              case 'number':
                return <NumberControl key={key} element={el} runtime={runtime} />;
              case 'button':
                return <ButtonControl key={key} element={el} runtime={runtime} />;
              case 'audio':
                return <AudioInputControl key={key} element={el} audio={audio} runtime={runtime} />;
              case 'help':
                return <HelpControl key={key} element={el} />;
              default:
                return null;
            }
          })}
        </div>
      )}
    </section>
  );
});

export interface SketchControlsProps {
  uiElements: ReadonlyArray<UIElement>;
  description: string;
  audio: AudioState;
  runtime: FastLEDRuntime;
}

export const SketchControls = memo(function SketchControls({
  uiElements,
  description,
  audio,
  runtime,
}: SketchControlsProps) {
  const groups = useMemo<ControlGroup[]>(() => {
    const map = new Map<string, UIElement[]>();
    for (const el of uiElements) {
      const groupName =
        el.group && el.group.trim().length > 0
          ? el.group.trim()
          : el.type === 'audio'
            ? el.name || 'Audio Input'
            : el.type === 'help'
              ? el.name || 'Help'
              : 'Controls';
      const list = map.get(groupName) ?? [];
      list.push(el);
      map.set(groupName, list);
    }
    return Array.from(map.entries()).map(([name, items]) => ({ name, items }));
  }, [uiElements]);

  if (groups.length === 0) {
    return null;
  }

  return (
    <aside id="ui-controls" className="fl-inspector" aria-label="Sketch controls">
      {description && <div className="fl-sketch-summary">{description}</div>}
      {groups.map((group) => (
        <GroupCard key={group.name} group={group} audio={audio} runtime={runtime} />
      ))}
    </aside>
  );
});
