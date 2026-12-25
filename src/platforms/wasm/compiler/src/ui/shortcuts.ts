/** True when a key press belongs to a text field or the CLI terminal, not to the app. */
export function isTypingTarget(target: EventTarget | null): boolean {
  if (!(target instanceof Element)) {
    return false;
  }
  if (target instanceof HTMLElement && target.isContentEditable) {
    return true;
  }
  return target.closest('input, textarea, select, [contenteditable=""], [contenteditable="true"], #terminal-dialog, .xterm') !== null;
}

/** True for a bare key press: no Ctrl, Alt or Meta, and not a held-down repeat. */
export function isPlainKey(event: KeyboardEvent): boolean {
  return !event.ctrlKey && !event.altKey && !event.metaKey && !event.repeat;
}
