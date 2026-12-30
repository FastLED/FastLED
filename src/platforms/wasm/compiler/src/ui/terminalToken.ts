/**
 * The token that FastLED/cli requires before it starts a shell.
 *
 * `fastled` prints a link that carries it in the fragment, which browsers never
 * send to a server. It moves to this tab's sessionStorage, so it leaves the
 * address bar and a reload keeps working. FastLED/cli's loading page does the
 * same in `crates/fastled-cli/src/run_token.js`.
 */

const FIELD = 'fastled-terminal';
const STORAGE_KEY = 'fastled.terminal.run';

// Used when sessionStorage is restricted.
let current: string | null = null;

function takeFromAddress(): void {
  const fields = new URLSearchParams(window.location.hash.slice(1));
  const token = fields.get(FIELD);
  if (!token) {
    return;
  }
  current = token;
  try {
    window.sessionStorage.setItem(STORAGE_KEY, token);
  } catch {
    // Restricted sessionStorage: leave the token in the fragment for a reload.
    return;
  }
  fields.delete(FIELD);
  const rest = fields.toString();
  window.history.replaceState(
    window.history.state,
    '',
    window.location.pathname + window.location.search + (rest ? `#${rest}` : ''),
  );
}

takeFromAddress();
// Pasting the link into a tab that already shows the page does not reload it.
window.addEventListener('hashchange', takeFromAddress);

export function terminalRunToken(): string | null {
  if (current !== null) {
    return current;
  }
  try {
    return window.sessionStorage.getItem(STORAGE_KEY);
  } catch {
    return null;
  }
}
