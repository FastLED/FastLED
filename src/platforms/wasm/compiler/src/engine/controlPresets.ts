/**
 * Saved and shared control values: named presets in localStorage and the
 * `#ui=...` share link.
 *
 * Values are keyed by control name, not by id. Ids are handed out in the
 * order a sketch creates its controls, so a name survives an edit to the
 * sketch that an id would not.
 */

import type { UIElement, UIValue } from './types.ts';

export type ControlValue = number | boolean;
export type ControlValues = Record<string, ControlValue>;

type ValueControl = Extract<UIElement, { type: 'slider' | 'number' | 'dropdown' | 'checkbox' }>;

/** Controls that hold a value worth saving. Buttons are momentary. */
export function isValueControl(element: UIElement): element is ValueControl {
  return (
    element.type === 'slider' ||
    element.type === 'number' ||
    element.type === 'dropdown' ||
    element.type === 'checkbox'
  );
}

/**
 * The key each value control is saved under: its name, with the group in
 * front when two controls share a name, and the id as the last resort.
 */
export function controlKeys(elements: ReadonlyArray<UIElement>): Map<string, string> {
  const controls = elements.filter(isValueControl);
  const count = (keys: string[]): Map<string, number> => {
    const seen = new Map<string, number>();
    for (const key of keys) {
      seen.set(key, (seen.get(key) ?? 0) + 1);
    }
    return seen;
  };
  const byName = count(controls.map((el) => el.name));
  const grouped = controls.map((el) => `${el.group ?? ''}/${el.name}`);
  const byGroup = count(grouped);
  const out = new Map<string, string>();
  // A name nobody shares is its own key. Those are taken first, so that a key
  // made from a group cannot take the name of another control ("Motor/Speed").
  const used = new Set(controls.filter((el) => byName.get(el.name) === 1).map((el) => el.name));
  controls.forEach((el, i) => {
    let key = el.name;
    if ((byName.get(el.name) ?? 0) > 1) {
      key = (byGroup.get(grouped[i]) ?? 0) > 1 ? `${grouped[i]}#${el.id}` : grouped[i];
      while (used.has(key)) {
        key = `${key}#${el.id}`;
      }
      used.add(key);
    }
    out.set(String(el.id), key);
  });
  return out;
}

/** `raw` as a value this control can take, or null when it cannot. Numbers are clamped. */
export function coerceControlValue(element: UIElement, raw: unknown): ControlValue | null {
  if (!isValueControl(element)) {
    return null;
  }
  if (element.type === 'checkbox') {
    return typeof raw === 'boolean' ? raw : null;
  }
  if (typeof raw !== 'number' || !Number.isFinite(raw)) {
    return null;
  }
  if (element.type === 'dropdown') {
    const index = Math.round(raw);
    return index >= 0 && index < element.options.length ? index : null;
  }
  const min = typeof element.min === 'number' ? element.min : Number.NEGATIVE_INFINITY;
  const max = typeof element.max === 'number' ? element.max : Number.POSITIVE_INFINITY;
  return Math.min(max, Math.max(min, raw));
}

/**
 * The current value of every value control, by key. With `defaults`, only
 * the controls that differ from their default are included.
 */
export function captureControlValues(
  elements: ReadonlyArray<UIElement>,
  getValue: (id: string | number) => UIValue | undefined,
  defaults?: (id: string | number) => UIValue | undefined,
): ControlValues {
  const keys = controlKeys(elements);
  const out: ControlValues = {};
  for (const element of elements) {
    const key = keys.get(String(element.id));
    if (key === undefined) {
      continue;
    }
    const value = coerceControlValue(element, getValue(element.id));
    if (value === null || (defaults && defaults(element.id) === value)) {
      continue;
    }
    out[key] = value;
  }
  return out;
}

/** Which controls `values` applies to, and the value each should take. */
export function resolveControlValues(
  elements: ReadonlyArray<UIElement>,
  values: ControlValues,
): Array<{ id: string | number; key: string; value: ControlValue }> {
  const keys = controlKeys(elements);
  const out: Array<{ id: string | number; key: string; value: ControlValue }> = [];
  for (const element of elements) {
    const key = keys.get(String(element.id));
    if (key === undefined || !Object.prototype.hasOwnProperty.call(values, key)) {
      continue;
    }
    const value = coerceControlValue(element, values[key]);
    if (value !== null) {
      out.push({ id: element.id, key, value });
    }
  }
  return out;
}

function sanitizeValues(raw: unknown): ControlValues | null {
  if (!raw || typeof raw !== 'object' || Array.isArray(raw)) {
    return null;
  }
  const out: ControlValues = {};
  for (const [key, value] of Object.entries(raw as Record<string, unknown>)) {
    if (key === '__proto__') {
      continue;
    }
    if (typeof value === 'boolean' || (typeof value === 'number' && Number.isFinite(value))) {
      out[key] = value;
    }
  }
  return out;
}

const SHARE_PARAM = 'ui';

/** `ui=<base64url JSON>`, the fragment of a share link (without the `#`). */
export function encodeShareHash(values: ControlValues): string {
  const bytes = new TextEncoder().encode(JSON.stringify(values));
  let binary = '';
  for (const byte of bytes) {
    binary += String.fromCharCode(byte);
  }
  const b64 = btoa(binary).replace(/\+/g, '-').replace(/\//g, '_').replace(/=+$/, '');
  return `${SHARE_PARAM}=${b64}`;
}

/** The control values in a URL fragment, or null when it carries none. */
export function decodeShareHash(hash: string): ControlValues | null {
  const encoded = new URLSearchParams(hash.replace(/^#/, '')).get(SHARE_PARAM);
  if (!encoded) {
    return null;
  }
  try {
    const binary = atob(encoded.replace(/-/g, '+').replace(/_/g, '/'));
    const bytes = Uint8Array.from(binary, (ch) => ch.charCodeAt(0));
    return sanitizeValues(JSON.parse(new TextDecoder().decode(bytes)));
  } catch {
    return null;
  }
}

const PRESET_STORAGE_PREFIX = 'fastled.presets.v1:';

/**
 * Presets belong to a sketch and its set of controls: the same sketch with
 * a control added or renamed starts a new list.
 */
export function presetStorageKey(title: string, elements: ReadonlyArray<UIElement>): string {
  const keys = controlKeys(elements);
  const signature = elements
    .filter(isValueControl)
    .map((el) => `${el.type}:${keys.get(String(el.id)) ?? ''}`)
    .sort()
    .join('|');
  // FNV-1a, to keep the key short; a collision only shares a preset list.
  let hash = 0x811c9dc5;
  for (let i = 0; i < signature.length; i += 1) {
    hash = Math.imul(hash ^ signature.charCodeAt(i), 0x01000193);
  }
  return `${PRESET_STORAGE_PREFIX}${title}:${(hash >>> 0).toString(16)}`;
}

export type PresetMap = Record<string, ControlValues>;

export function loadPresets(storageKey: string): PresetMap {
  try {
    const raw = JSON.parse(window.localStorage.getItem(storageKey) ?? '{}') as unknown;
    if (!raw || typeof raw !== 'object' || Array.isArray(raw)) {
      return {};
    }
    const out: PresetMap = {};
    for (const [name, values] of Object.entries(raw as Record<string, unknown>)) {
      const clean = sanitizeValues(values);
      if (clean && name !== '__proto__') {
        out[name] = clean;
      }
    }
    return out;
  } catch {
    return {};
  }
}

/** Returns false when the browser refused to store them. */
export function savePresets(storageKey: string, presets: PresetMap): boolean {
  try {
    if (Object.keys(presets).length === 0) {
      window.localStorage.removeItem(storageKey);
    } else {
      window.localStorage.setItem(storageKey, JSON.stringify(presets));
    }
    return true;
  } catch {
    return false;
  }
}
