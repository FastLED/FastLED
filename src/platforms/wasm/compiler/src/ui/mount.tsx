import { StrictMode } from 'react';
import { createRoot } from 'react-dom/client';
import { App } from './App.tsx';

export function mountFastLEDApp(): void {
  const container = document.getElementById('root');
  if (!container) {
    throw new Error('FastLED mount target #root not found in document');
  }
  createRoot(container).render(
    <StrictMode>
      <App />
    </StrictMode>,
  );
}
