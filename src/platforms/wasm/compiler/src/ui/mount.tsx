import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';
import { engineStore } from '../engine/store.ts';
import { App } from './App.tsx';

/** FastLED/cli announces itself with a meta tag, a global flag, or ?terminal=1. */
function isCliHosted(): boolean {
  return (
    document.querySelector('meta[name="fastled-terminal"][content="1"]') !== null ||
    Boolean((window as Window & { __fastled_cli_host?: unknown }).__fastled_cli_host) ||
    new URLSearchParams(window.location.search).get('terminal') === '1'
  );
}

export function mountFastLEDApp(): void {
  const container = document.getElementById('root');
  if (!container) {
    throw new Error('FastLED mount target #root not found in document');
  }
  if (isCliHosted()) {
    engineStore.setTerminalAvailable(true);
  }
  createRoot(container).render(
    <StrictMode>
      <App />
    </StrictMode>,
  );
}
