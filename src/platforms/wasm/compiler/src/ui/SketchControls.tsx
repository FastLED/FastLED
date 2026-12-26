import { memo, useCallback, useEffect, useMemo, useRef, useState, useSyncExternalStore } from 'react';
import { RecordingControls } from './RecordingControls.tsx';
import type { CSSProperties, ReactNode } from 'react';
import type { FastLEDRuntime } from '../engine/runtime.ts';
import {
  captureControlValues,
  encodeShareHash,
  isValueControl,
  loadPresets,
  presetStorageKey,
  savePresets,
  type PresetMap,
} from '../engine/controlPresets.ts';
import { INSPECTOR_DEFAULT_WIDTH, INSPECTOR_MAX_WIDTH, INSPECTOR_MIN_WIDTH, engineStore } from '../engine/store.ts';
import { ChevronIcon, CloseIcon, LinkIcon, ResetIcon, SearchIcon } from './icons.tsx';
import { countRender } from './renderCount.ts';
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

/** How many digits after the decimal point `n` is written with (1e-7 has seven). */
function decimalPlaces(n: number): number {
  const [mantissa, exponent] = n.toString().split('e');
  const fraction = (mantissa.split('.')[1] ?? '').length;
  return Math.max(0, fraction - Number(exponent ?? 0));
}

/** `raw` as a value this slider can take: on a step, inside its range. */
function snapSliderValue(element: SliderUIElement, raw: number): number {
  let value = raw;
  if (typeof element.step === 'number' && element.step > 0) {
    value = element.min + Math.round((raw - element.min) / element.step) * element.step;
    // Keep step arithmetic from leaving 0.30000000000000004 behind, without
    // rounding away a step finer than six places.
    const places = Math.max(6, decimalPlaces(element.step), decimalPlaces(element.min));
    value = Number(value.toFixed(Math.min(20, places)));
  }
  return Math.min(element.max, Math.max(element.min, value));
}

const SliderControl = memo(function SliderControl({
  element,
  runtime,
}: {
  element: SliderUIElement;
  runtime: FastLEDRuntime;
}) {
  countRender('SliderControl');
  const raw = useControlValue(element.id, element.value);
  const value = typeof raw === 'number' ? raw : element.value;
  const inputId = `slider-${element.id}`;
  const hasStep = typeof element.step === 'number' && element.step > 0;
  const inputStep: number | 'any' = hasStep ? element.step! : 'any';
  const displayStep = hasStep ? element.step! : 0.01;
  const span = element.max - element.min;
  const pct = span > 0 ? Math.max(0, Math.min(100, ((value - element.min) / span) * 100)) : 0;
  const sliderStyle = { '--fl-slider-pct': `${pct.toFixed(2)}%` } as CSSProperties;
  const shown = formatSliderValue(value, displayStep);

  // The value the sketch created the slider with; it never changes, so it
  // needs no subscription.
  const storedDefault = engineStore.getUiDefault(element.id);
  const initial = typeof storedDefault === 'number' ? storedDefault : element.value;
  const modified = value !== initial;
  const reset = () => runtime.setUiValue(element.id, initial, true);

  const [editing, setEditing] = useState(false);
  const cancelled = useRef(false);
  const commit = (text: string) => {
    setEditing(false);
    const parsed = Number.parseFloat(text);
    // Text left as it was is not an edit: the readout is rounded, and
    // sending it back would change the value.
    if (!cancelled.current && text.trim() !== shown && Number.isFinite(parsed)) {
      runtime.setUiValue(element.id, snapSliderValue(element, parsed), true);
    }
  };

  return (
    <div className="fl-control ui-control slider-control" data-modified={modified}>
      <div className="fl-control-row">
        <label
          className="fl-control-label"
          htmlFor={inputId}
          title={`${element.name} (double-click to reset)`}
          onDoubleClick={reset}
        >
          {element.name}
        </label>
        <span className="fl-control-readout">
          {modified && (
            <button
              type="button"
              className="fl-control-reset"
              aria-label={`Reset ${element.name} to ${formatSliderValue(initial, displayStep)}`}
              title={`Reset to ${formatSliderValue(initial, displayStep)}`}
              onClick={reset}
            >
              <ResetIcon size={12} />
            </button>
          )}
          {editing ? (
            <input
              className="fl-control-value fl-control-value-input"
              type="text"
              inputMode="decimal"
              aria-label={`${element.name} value`}
              defaultValue={shown}
              autoFocus
              onFocus={(event) => event.target.select()}
              onBlur={(event) => commit(event.target.value)}
              onKeyDown={(event) => {
                if (event.key === 'Enter') {
                  event.currentTarget.blur();
                } else if (event.key === 'Escape') {
                  cancelled.current = true;
                  event.currentTarget.blur();
                }
              }}
            />
          ) : (
            <button
              type="button"
              className="fl-control-value"
              aria-label={`${element.name} value ${shown}. Edit`}
              title="Click to type a value"
              onClick={() => {
                cancelled.current = false;
                setEditing(true);
              }}
            >
              {shown}
            </button>
          )}
        </span>
      </div>
      <input
        id={inputId}
        className="fl-slider-input"
        style={sliderStyle}
        type="range"
        min={element.min}
        max={element.max}
        step={inputStep}
        value={value}
        onChange={(event) => runtime.setUiValue(element.id, Number.parseFloat(event.target.value))}
        onDoubleClick={reset}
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

function renderInlineMarkdown(text: string, keyPrefix: string): ReactNode[] {
  const nodes: ReactNode[] = [];
  const tokenRe = /`([^`]+)`|\[([^\]]+)\]\((https?:\/\/[^\s)]+)\)|\*\*([^*]+)\*\*|\*([^*]+)\*/g;
  let lastIndex = 0;
  let match: RegExpExecArray | null;
  let idx = 0;
  while ((match = tokenRe.exec(text)) !== null) {
    if (match.index > lastIndex) {
      nodes.push(text.slice(lastIndex, match.index));
    }
    if (match[1] !== undefined) {
      nodes.push(<code key={`${keyPrefix}-c-${idx++}`}>{match[1]}</code>);
    } else if (match[2] !== undefined && match[3] !== undefined) {
      nodes.push(
        <a
          key={`${keyPrefix}-a-${idx++}`}
          href={match[3]}
          target="_blank"
          rel="noopener noreferrer"
        >
          {match[2]}
        </a>,
      );
    } else if (match[4] !== undefined) {
      nodes.push(<strong key={`${keyPrefix}-b-${idx++}`}>{match[4]}</strong>);
    } else if (match[5] !== undefined) {
      nodes.push(<em key={`${keyPrefix}-i-${idx++}`}>{match[5]}</em>);
    }
    lastIndex = tokenRe.lastIndex;
  }
  if (lastIndex < text.length) {
    nodes.push(text.slice(lastIndex));
  }
  return nodes;
}

const HelpControl = memo(function HelpControl({ element }: { element: HelpUIElement }) {
  const raw = (element.markdownContent ?? element.text ?? '').trim();
  const blocks: ReactNode[] = [];
  const lines = raw.split('\n');
  let i = 0;
  let blockIdx = 0;

  while (i < lines.length) {
    const line = lines[i];
    const trimmed = line.trim();
    if (!trimmed) {
      i += 1;
      continue;
    }
    if (trimmed.startsWith('```')) {
      const codeLines: string[] = [];
      i += 1;
      while (i < lines.length && !lines[i].trim().startsWith('```')) {
        codeLines.push(lines[i]);
        i += 1;
      }
      if (i < lines.length) i += 1;
      blocks.push(
        <pre key={`${element.id}-pre-${blockIdx++}`}>
          <code>{codeLines.join('\n')}</code>
        </pre>,
      );
      continue;
    }
    const headingMatch = /^(#{1,3})\s+(.*)$/.exec(trimmed);
    if (headingMatch) {
      const level = headingMatch[1].length;
      const content = renderInlineMarkdown(headingMatch[2], `${element.id}-h-${blockIdx}`);
      if (level === 1) {
        blocks.push(<h3 key={`${element.id}-h-${blockIdx++}`}>{content}</h3>);
      } else if (level === 2) {
        blocks.push(<h4 key={`${element.id}-h-${blockIdx++}`}>{content}</h4>);
      } else {
        blocks.push(<h5 key={`${element.id}-h-${blockIdx++}`}>{content}</h5>);
      }
      i += 1;
      continue;
    }
    if (/^[-*+]\s+/.test(trimmed)) {
      const listItems: ReactNode[] = [];
      while (i < lines.length && /^[-*+]\s+/.test(lines[i].trim())) {
        const itemText = lines[i].trim().replace(/^[-*+]\s+/, '');
        listItems.push(
          <li key={`${element.id}-li-${i}`}>
            {renderInlineMarkdown(itemText, `${element.id}-li-${i}`)}
          </li>,
        );
        i += 1;
      }
      blocks.push(<ul key={`${element.id}-ul-${blockIdx++}`}>{listItems}</ul>);
      continue;
    }
    blocks.push(
      <p key={`${element.id}-p-${blockIdx++}`}>
        {renderInlineMarkdown(trimmed, `${element.id}-p-${blockIdx}`)}
      </p>,
    );
    i += 1;
  }

  return <div className="fl-help-body">{blocks}</div>;
});

interface ControlGroup {
  name: string;
  items: UIElement[];
}

const GroupCard = memo(function GroupCard({
  group,
  expanded,
  onToggle,
  audio,
  runtime,
}: {
  group: ControlGroup;
  expanded: boolean;
  onToggle: (name: string) => void;
  audio: AudioState;
  runtime: FastLEDRuntime;
}) {
  return (
    <section className="fl-group-card" aria-label={group.name}>
      <button
        type="button"
        className="fl-group-header"
        aria-expanded={expanded}
        onClick={() => onToggle(group.name)}
      >
        <span>{group.name}</span>
        <ChevronIcon open={expanded} />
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
  title: string;
  description: string;
  audio: AudioState;
  runtime: FastLEDRuntime;
}

/** A sketch with this many controls gets a search box and expand/collapse all. */
const MANY_CONTROLS = 8;
const RESIZE_KEY_STEP = 16;

/** The handle between the canvas and the controls; drag it to size the sidebar. */
function InspectorResizer() {
  const chrome = useSyncExternalStore(engineStore.subscribeChrome, engineStore.getChrome);
  const drag = useRef<{ startX: number; startWidth: number; width: number; moved: boolean } | null>(null);
  return (
    <div
      className="fl-inspector-resizer"
      role="separator"
      aria-orientation="vertical"
      aria-label="Resize controls sidebar"
      aria-valuemin={INSPECTOR_MIN_WIDTH}
      aria-valuemax={INSPECTOR_MAX_WIDTH}
      aria-valuenow={chrome.inspectorWidth}
      tabIndex={0}
      title="Drag to resize the controls; double-click to reset"
      onPointerDown={(e) => {
        if (e.button !== 0) {
          return;
        }
        e.preventDefault();
        // Start from the width on screen: a narrow window may be showing less than is stored.
        const shown = e.currentTarget.nextElementSibling?.getBoundingClientRect().width ?? chrome.inspectorWidth;
        drag.current = { startX: e.clientX, startWidth: shown, width: shown, moved: false };
        e.currentTarget.setPointerCapture(e.pointerId);
      }}
      onPointerMove={(e) => {
        const d = drag.current;
        if (!d) {
          return;
        }
        if (e.clientX === d.startX && !d.moved) {
          return;
        }
        d.moved = true;
        d.width = Math.min(INSPECTOR_MAX_WIDTH, Math.max(INSPECTOR_MIN_WIDTH, d.startWidth + d.startX - e.clientX));
        // Set straight on the layout while dragging; the store hears once, at the end.
        e.currentTarget.parentElement?.style.setProperty('--fl-inspector-width', `${d.width}px`);
      }}
      onPointerUp={(e) => {
        const d = drag.current;
        drag.current = null;
        if (e.currentTarget.hasPointerCapture(e.pointerId)) {
          e.currentTarget.releasePointerCapture(e.pointerId);
        }
        // A click that never moved keeps the stored width, which a narrow window may be capping.
        if (d?.moved) {
          engineStore.setChrome({ inspectorWidth: d.width });
        }
      }}
      onPointerCancel={(e) => {
        drag.current = null;
        e.currentTarget.parentElement?.style.setProperty('--fl-inspector-width', `${chrome.inspectorWidth}px`);
      }}
      onDoubleClick={() => engineStore.setChrome({ inspectorWidth: INSPECTOR_DEFAULT_WIDTH })}
      onKeyDown={(e) => {
        if (e.key === 'ArrowLeft' || e.key === 'ArrowRight') {
          e.preventDefault();
          const step = e.key === 'ArrowLeft' ? RESIZE_KEY_STEP : -RESIZE_KEY_STEP;
          engineStore.setChrome({ inspectorWidth: chrome.inspectorWidth + step });
        } else if (e.key === 'Home') {
          e.preventDefault();
          engineStore.setChrome({ inspectorWidth: INSPECTOR_DEFAULT_WIDTH });
        }
      }}
    />
  );
}

/** Reset, presets and the share link. */
const ControlTools = memo(function ControlTools({
  uiElements,
  title,
  runtime,
}: {
  uiElements: ReadonlyArray<UIElement>;
  title: string;
  runtime: FastLEDRuntime;
}) {
  const storageKey = useMemo(() => presetStorageKey(title, uiElements), [title, uiElements]);
  const [presets, setPresets] = useState<PresetMap>(() => loadPresets(storageKey));
  const [selected, setSelected] = useState('');
  const [naming, setNaming] = useState(false);
  const [name, setName] = useState('');

  useEffect(() => {
    setPresets(loadPresets(storageKey));
    setSelected('');
  }, [storageKey]);

  const store = (next: PresetMap): boolean => {
    if (!savePresets(storageKey, next)) {
      engineStore.showToast('Could not save presets in this browser');
      return false;
    }
    setPresets(next);
    return true;
  };

  const saveAs = () => {
    const trimmed = name.trim();
    if (!trimmed || trimmed === '__proto__') {
      return;
    }
    const values = captureControlValues(uiElements, engineStore.getUiValue.bind(engineStore));
    if (store({ ...presets, [trimmed]: values })) {
      setSelected(trimmed);
      setNaming(false);
      setName('');
      engineStore.showToast(`Preset "${trimmed}" saved`);
    }
  };

  const copyShareLink = () => {
    // Every control, defaults too: the link has to put back a control that
    // was at its default here and has been changed where the link is opened.
    const values = captureControlValues(uiElements, engineStore.getUiValue.bind(engineStore));
    const url = new URL(window.location.href);
    url.hash = Object.keys(values).length > 0 ? encodeShareHash(values) : '';
    const clipboard = navigator.clipboard;
    if (!clipboard) {
      engineStore.showToast('Clipboard unavailable');
      return;
    }
    void clipboard.writeText(url.toString()).then(
      () => engineStore.showToast('Share link copied'),
      () => engineStore.showToast('Clipboard unavailable'),
    );
  };

  const names = Object.keys(presets).sort((a, b) => a.localeCompare(b));
  return (
    <div className="fl-control-tools" role="group" aria-label="Presets and reset">
      <div className="fl-control-tools-row">
        <select
          className="fl-select-input fl-preset-select"
          aria-label="Preset"
          title="Load a saved preset"
          value={selected}
          onChange={(e) => {
            const next = e.target.value;
            setSelected(next);
            if (next && presets[next]) {
              runtime.applyControlValues(presets[next]);
            }
          }}
        >
          <option value="">{names.length > 0 ? 'Presets…' : 'No presets yet'}</option>
          {names.map((n) => (
            <option key={n} value={n}>
              {n}
            </option>
          ))}
        </select>
        <button
          type="button"
          className="fl-btn"
          title="Save the current control values as a named preset"
          onClick={() => {
            setName(selected);
            setNaming(true);
          }}
        >
          Save
        </button>
        {selected && (
          <button
            type="button"
            className="fl-btn"
            aria-label={`Load preset ${selected}`}
            title={`Set the controls to preset "${selected}" again`}
            onClick={() => runtime.applyControlValues(presets[selected] ?? {})}
          >
            Load
          </button>
        )}
        {selected && (
          <button
            type="button"
            className="fl-btn icon-only"
            aria-label={`Delete preset ${selected}`}
            title={`Delete preset "${selected}"`}
            onClick={() => {
              const next = { ...presets };
              delete next[selected];
              if (store(next)) {
                setSelected('');
              }
            }}
          >
            <CloseIcon />
          </button>
        )}
      </div>
      {naming && (
        <form
          className="fl-control-tools-row"
          onSubmit={(e) => {
            e.preventDefault();
            saveAs();
          }}
        >
          <input
            className="fl-text-input"
            type="text"
            aria-label="Preset name"
            placeholder="Preset name"
            maxLength={40}
            autoFocus
            value={name}
            onChange={(e) => setName(e.target.value)}
            onKeyDown={(e) => {
              if (e.key === 'Escape') {
                setNaming(false);
              }
            }}
          />
          <button type="submit" className="fl-btn" disabled={name.trim() === ''}>
            Save preset
          </button>
        </form>
      )}
      <div className="fl-control-tools-row">
        <button
          type="button"
          className="fl-btn"
          title="Put every control back to the value the sketch started with"
          onClick={() => {
            const count = runtime.resetControls();
            engineStore.showToast(count > 0 ? `${count} control${count === 1 ? '' : 's'} reset` : 'Already at defaults');
          }}
        >
          <ResetIcon size={14} />
          <span>Reset Defaults</span>
        </button>
        <button
          type="button"
          className="fl-btn"
          title="Copy a link that opens this sketch with the current control values"
          onClick={copyShareLink}
        >
          <LinkIcon />
          <span>Copy Share Link</span>
        </button>
      </div>
    </div>
  );
});

export const SketchControls = memo(function SketchControls({
  uiElements,
  title,
  description,
  audio,
  runtime,
}: SketchControlsProps) {
  countRender('SketchControls');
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

  const [collapsed, setCollapsed] = useState<ReadonlySet<string>>(() => new Set());
  const [query, setQuery] = useState('');
  const toggleGroup = useCallback((name: string) => {
    setCollapsed((prev) => {
      const next = new Set(prev);
      if (!next.delete(name)) {
        next.add(name);
      }
      return next;
    });
  }, []);

  const needle = query.trim().toLowerCase();
  const visibleGroups = useMemo<ControlGroup[]>(() => {
    if (!needle) {
      return groups;
    }
    const out: ControlGroup[] = [];
    for (const group of groups) {
      // A match on the group's name keeps the whole group.
      const items = group.name.toLowerCase().includes(needle)
        ? group.items
        : group.items.filter((el) => (el.name ?? '').toLowerCase().includes(needle));
      if (items.length > 0) {
        out.push({ name: group.name, items });
      }
    }
    return out;
  }, [groups, needle]);

  if (groups.length === 0) {
    return null;
  }

  const many = uiElements.filter((el) => el.type !== 'help').length >= MANY_CONTROLS;
  const allCollapsed = groups.every((group) => collapsed.has(group.name));
  const hasValues = uiElements.some(isValueControl);

  return (
    <>
      <InspectorResizer />
      <aside id="ui-controls" className="fl-inspector" aria-label="Sketch controls">
        {description && <div className="fl-sketch-summary">{description}</div>}
        <RecordingControls />
        {many && (
          <div className="fl-control-tools-row fl-control-search">
            <label className="fl-search-field">
              <SearchIcon />
              <input
                className="fl-text-input"
                type="search"
                aria-label="Search controls"
                placeholder="Search controls…"
                value={query}
                onChange={(e) => setQuery(e.target.value)}
              />
            </label>
            <button
              type="button"
              className="fl-btn"
              aria-pressed={allCollapsed}
              title={allCollapsed ? 'Expand every group' : 'Collapse every group'}
              onClick={() => setCollapsed(allCollapsed ? new Set() : new Set(groups.map((g) => g.name)))}
            >
              {allCollapsed ? 'Expand all' : 'Collapse all'}
            </button>
          </div>
        )}
        {hasValues && <ControlTools uiElements={uiElements} title={title} runtime={runtime} />}
        {visibleGroups.map((group) => (
          <GroupCard
            key={group.name}
            group={group}
            // A search shows its matches whatever is collapsed.
            expanded={needle !== '' || !collapsed.has(group.name)}
            onToggle={toggleGroup}
            audio={audio}
            runtime={runtime}
          />
        ))}
        {visibleGroups.length === 0 && (
          <div className="fl-control-empty" role="status">
            No control matches “{query.trim()}”
          </div>
        )}
      </aside>
    </>
  );
});
