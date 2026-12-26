/**
 * What a hot reload keeps.
 *
 * FastLED/cli rebuilds a sketch when its source is saved and the page then
 * reloads. `sessionStorage` lasts for the tab, so the reloaded page can put
 * the developer's control values, the open drawer panel and the terminal's
 * place back as they were. (The log mode and the drawer height are in
 * `localStorage` already, with the log view's other settings.)
 */

import type { ControlValues } from './controlPresets.ts';

const KEY = 'fastled.session.v1';

export type SessionPanel = 'inspector' | 'terminal' | null;

export interface SessionState {
  /** Control values that differ from the sketch's defaults, by page path, then control name. */
  controls: Record<string, ControlValues>;
  panel: SessionPanel;
  terminalPlacement: 'dock' | 'dialog';
  terminalDialogOpen: boolean;
}

const EMPTY: SessionState = {
  controls: {},
  panel: null,
  terminalPlacement: 'dock',
  terminalDialogOpen: false,
};

function isRecord(value: unknown): value is Record<string, unknown> {
  return typeof value === 'object' && value !== null && !Array.isArray(value);
}

function readControls(raw: unknown): Record<string, ControlValues> {
  const out: Record<string, ControlValues> = {};
  if (!isRecord(raw)) {
    return out;
  }
  for (const [path, values] of Object.entries(raw)) {
    if (!isRecord(values) || path === '__proto__') {
      continue;
    }
    const kept: ControlValues = {};
    for (const [name, value] of Object.entries(values)) {
      if (name !== '__proto__' && (typeof value === 'boolean' || (typeof value === 'number' && Number.isFinite(value)))) {
        kept[name] = value;
      }
    }
    out[path] = kept;
  }
  return out;
}

export function loadSessionState(): SessionState {
  try {
    const parsed: unknown = JSON.parse(window.sessionStorage.getItem(KEY) ?? 'null');
    if (!isRecord(parsed)) {
      return { ...EMPTY, controls: {} };
    }
    return {
      controls: readControls(parsed.controls),
      panel: parsed.panel === 'inspector' || parsed.panel === 'terminal' ? parsed.panel : null,
      terminalPlacement: parsed.terminalPlacement === 'dialog' ? 'dialog' : 'dock',
      terminalDialogOpen: parsed.terminalDialogOpen === true,
    };
  } catch {
    // Unreadable or forbidden storage: start as a new tab would.
    return { ...EMPTY, controls: {} };
  }
}

export function saveSessionState(patch: Partial<SessionState>): void {
  try {
    window.sessionStorage.setItem(KEY, JSON.stringify({ ...loadSessionState(), ...patch }));
  } catch {
    // Ignore a full or forbidden store; the reload then starts from defaults.
  }
}
