# WASM Visualizer Auto-Spacer / Auto-Diameter Policy

## Purpose

Prevent visual distortion, false additive WebGL overbloom, and sparse-dot gaps when rendering arbitrary `ScreenMap` layouts (1D strips, rings, 2D matrices, multi-strip parallel arrays, and irregular sculptures) in the FastLED WASM viewer and `@fastled/gfx` engine.

Previously, `GraphicsManagerGfx` passed a hardcoded `diameter = 16` CSS pixels into `createGfxCore(...)`. On dense strips or rings (for example, 300 LEDs @ 60 LEDs/m fitted into an `800×800` pane where neighbor spacing is `7.96 px`), `16 px` LEDs exceeded the available pitch by about `101%`, causing additive bloom to inflate dim pixels into bright glowing ribbons that did not match real hardware brightness. Conversely, on sparse matrices (for example, `16×16` where neighbor spacing is `50.67 px`), `16 px` dots left wide black voids between adjacent pixels.

## Engine Ownership & Core Invariants

1. **Auto-diameter belongs in the rendering engine**, never as ad-hoc magic constants in sketches or UI wrappers:
   - Reference implementation in FastLED WASM viewer engine: [`src/platforms/wasm/compiler/src/engine/autoDiameter.ts`](../src/platforms/wasm/compiler/src/engine/autoDiameter.ts)
   - Wired into [`src/platforms/wasm/compiler/src/engine/graphicsGfx.ts`](../src/platforms/wasm/compiler/src/engine/graphicsGfx.ts) on both `createGfxCore(...)` and `applyScreenmap(...)` (`core.setDiameter(...)`, which also updates bloom geometry).
   - Upstream `@fastled/gfx` (`zackees/ledmapper`) and `FastLED/cli` MUST converge on the same policy contract so `core.setScreenmap(...)` and bloom headroom (`computeDiameterHeadroom`) always share one geometry source of truth.
2. **Exact 1.0× Touching Width (`touching-neighbor-v1`):**
   - Measure the fitted Euclidean nearest-neighbor distance `nearestNeighborPx` across **all** LEDs across **all** strips in pane CSS pixels (`FIT_MARGIN = 0.95`), using an exact divide-and-conquer closest-pair search. Ignore distances of `1e-4 px` or less. If all points coincide, use the single-LED fallback. Otherwise preserve the actual pitch, even below one CSS pixel or above half the pane width.
   - For any two circular LEDs centered `d` apart, exact edge-to-edge touching with **zero space and zero overlap** occurs at **`diameterPx = 1.0 × d`**.
   - On a circular ring of `N` LEDs and fitted radius `R_px`, this yields the exact chord length `2 * R_px * sin(π / N)`.
   - Parallel strips use the cross-strip pitch when it is smaller than the distance between LEDs on a strip. Shape channels use separate geometry. Their vertices and declared diameters do not enter LED sizing.
   - In `@fastled/gfx` 0.1.1 the automatic iris can enlarge point sprites by up to 80%. When that could exceed the closest pitch, the viewer holds point size fixed and adjusts bloom strength through the public manual control. Strength falls linearly from 2 at black to 0.5 at white with average RGB channel intensity. The halo can extend beyond the point. An explicit override can still request overlapping points.
3. **Warn & Auto-Adjust on Web View:**
   - **Overlapping declared diameter** (`declaredDiameter * fitScale > nearestNeighborPx * 1.001`): clamp to `nearestNeighborPx` and emit a deduplicated `console.warn` (`[AutoDiameter:touching-neighbor-v1] Overlapping LED diameter detected...`) once per layout change.
   - **Unset / non-positive diameter** (`diameter <= 0` or omitted): auto-adjust to `nearestNeighborPx` and emit a deduplicated `console.warn` noting the computed touching width (and calling out the overlap percentage if the legacy `16 px` fallback would have overlapped).
   - **Non-overlapping declared diameter** (`0 < declaredDiameter * fitScale <= nearestNeighborPx * 1.001`): preserve the sketch's declared physical package size silently (`reason: 'declared-fit'`).
   - **Explicit constructor override** (`options.diameter`): respected for callers/tests, while still warning if it exceeds `nearestNeighborPx`.
4. **Never fabricate a bogus default diameter in bridge layers:**
   - Workers and bindings (such as `fastled_background_worker.ts`) MUST omit `diameter` when the sketch did not declare a positive diameter rather than injecting a magic number (e.g. `0.2`), allowing the engine policy to run cleanly.

## Policy Contract & Future Expansion Roadmap

On recognized software WebGL renderers, the graphics core targets 30 frames per second to keep input responsive when larger LED sprites increase the rendering cost. This limits the number of distinct frames available for video capture. Sketch timing, LED spacing and the 2048-pixel canvas used for PNG and video capture stay unchanged. Hardware and unidentified renderers retain the graphics library default.

All spacing algorithms implement the versioned `AutoDiameterPolicy` interface in `autoDiameter.ts` and register via `registerAutoDiameterPolicy(policy)`:

```ts
export interface AutoDiameterPolicy {
  readonly id: string;
  resolve(metrics: LayoutSpacingMetrics): AutoDiameterResolution;
}
```

Planned future policy tiers (additive — existing `touching-neighbor-v1` stays stable):

| Policy Tier | Target Capability | Engine Requirement |
|---|---|---|
| `touching-neighbor-v1` *(implemented)* | Global 1.0× Euclidean nearest-neighbor touching width + overlap warning & clamping | Uniform `PointsMaterial.size` (current `@fastled/gfx`) |
| `physical-package-v2` *(planned)* | Real SMD die/lens aspect presets (`WS2812B-5050` 5 mm, `3535`, `2020`, `1010`, `8mm bullet`) + diffuser optical spread model | Optional package metadata on `ScreenMap` / `ChannelConfig` |
| `per-strip-diameter-v3` *(planned)* | Independent auto-spacer per strip in heterogeneous multi-strip installations (e.g. dense 144/m strip + sparse 30/m accent in one canvas) | Per-vertex `aSize` buffer attribute in `@fastled/gfx` `Points` shader |
| `local-voronoi-v4` *(planned)* | Locally varying LED size for non-uniform geometries (Archimedean spirals, perspective trees, radial fans) where inner LEDs are tight and outer LEDs are wide | Per-vertex `aSize` attribute + local Voronoi / k-NN radius |
| `bloom-calibrated-v5` *(planned)* | Jointly couples physical LED dot diameter with `@fastled/gfx` auto-bloom radius/strength so web-view perceived luminance matches physical strip lumens | Shared `AutoDiameterResolution` inside `@fastled/gfx` `createGfxCore` |
