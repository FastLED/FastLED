/**
 * FastLED WASM Frontend Entry Point (React + Strict TypeScript).
 *
 * Thin wrapper preserving the `app.ts` entry path expected by Vite,
 * `ci/esbuild_frontend.py`, and `FastLED/cli`.
 */

import { mountFastLEDApp } from './src/ui/mount.tsx';

if (document.readyState === 'loading') {
  document.addEventListener('DOMContentLoaded', mountFastLEDApp, { once: true });
} else {
  mountFastLEDApp();
}
