/** True when a key press belongs to a text field or the CLI terminal, not to the app. */
export function isTypingTarget(target: EventTarget | null): boolean {
  if (!(target instanceof Element)) {
    return false;
  }
  if (target instanceof HTMLElement && target.isContentEditable) {
    return true;
  }
  return target.closest('input, textarea, select, [contenteditable=""], [contenteditable="true"], #terminal-dialog, #terminal-container, .xterm') !== null;
}

/** True for a bare key press: no Ctrl, Alt or Meta, and not a held-down repeat. */
export function isPlainKey(event: KeyboardEvent): boolean {
  return !event.ctrlKey && !event.altKey && !event.metaKey && !event.repeat;
}

/**
 * True when the focused element handles this key itself: Space and Enter
 * activate a focused button or link, and arrow keys move within tabs,
 * sliders and resize handles.
 */
export function isWidgetKeyTarget(target: EventTarget | null): boolean {
  if (!(target instanceof Element)) {
    return false;
  }
  // A focused panel scrolls with Space and arrow keys. Its descendants
  // keep their own shortcuts.
  return target.matches('[role="tabpanel"]') ||
    target.closest('button, a[href], summary, [role="tab"], [role="separator"], [role="slider"]') !== null;
}

export interface ShortcutInfo {
  keys: readonly string[];
  action: string;
}

/** Every global shortcut, as listed in the cheat sheet. App.tsx implements them. */
export const SHORTCUTS: readonly ShortcutInfo[] = [
  { keys: ['Space'], action: 'Play or pause the sketch' },
  { keys: ['.', '→'], action: 'Step one frame while paused' },
  { keys: ['R'], action: 'Start or stop recording' },
  { keys: ['S'], action: 'Save the current frame as PNG' },
  { keys: ['F'], action: 'Toggle fullscreen' },
  { keys: ['`'], action: 'Toggle the docked log console' },
  { keys: ['O'], action: 'Toggle the log overlay on the canvas' },
  { keys: ['0'], action: 'Reset the canvas zoom to 100%' },
  { keys: ['I'], action: 'Toggle the pixel inspector' },
  { keys: ['M'], action: 'Toggle the ScreenMap overlay' },
  { keys: ['?'], action: 'Show this list of shortcuts' },
];
