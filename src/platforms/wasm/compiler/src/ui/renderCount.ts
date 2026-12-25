/**
 * Render accounting for the browser tests.
 *
 * A test installs `globalThis.__fastledRenderCounts = {}` before the app
 * loads and then reads how often each component rendered, which is how the
 * suite proves that log lines and telemetry do not re-render the controls.
 * Without that object this is one failed property lookup per render.
 */
export function countRender(name: string): void {
  const counts = (globalThis as { __fastledRenderCounts?: Record<string, number> }).__fastledRenderCounts;
  if (counts) {
    counts[name] = (counts[name] ?? 0) + 1;
  }
}
