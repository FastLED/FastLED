/**
 * Extensible LED Auto-Spacer / Auto-Diameter Engine Policy.
 *
 * Computes the rendered LED diameter (in CSS pane pixels) from the fitted
 * ScreenMap geometry so adjacent LEDs never overlap (preventing false additive
 * WebGL overbloom) and auto-sized layouts sit flush edge-to-edge at exactly
 * 1.0x nearest-neighbor pitch (zero gap, zero overlap).
 *
 * See `docs/WASM_AUTO_DIAMETER_POLICY.md` for the versioning contract and
 * expansion roadmap (per-strip diameters, physical SMD package presets,
 * variable-density Voronoi spacing, and upstream `@fastled/gfx` adoption).
 */

import { collectLayoutStrips } from './ledLayout.ts';
import type { ScreenMapDict } from './types.ts';

export const FIT_MARGIN = 0.95;
export const LEGACY_DEFAULT_DIAMETER_PX = 16;
export const MIN_LED_DIAMETER_PX = 1;
const DUPLICATE_EPSILON_PX = 1e-4;
const OVERLAP_TOLERANCE = 1.001;
const EXACT_ALL_PAIRS_LIMIT = 512;

export type AutoDiameterReason =
  | 'explicit-override'
  | 'declared-fit'
  | 'declared-overlap-clamped'
  | 'auto-touching-neighbor'
  | 'fallback-single-led';

export interface LayoutSpacingMetrics {
  readonly paneSize: number;
  readonly fitScale: number;
  readonly totalPoints: number;
  readonly stripCount: number;
  /** Exact fitted Euclidean nearest-neighbor distance (pane px) across all strips. */
  readonly nearestNeighborPx: number;
  /** Maximum positive physical diameter declared in the ScreenMap (source units), or 0. */
  readonly declaredDiameter: number;
  /** Declared diameter scaled into pane pixels, or null if none declared. */
  readonly declaredDiameterPx: number | null;
}

export interface AutoDiameterResolution {
  readonly policyId: string;
  readonly diameterPx: number;
  readonly reason: AutoDiameterReason;
  readonly warning: string | null;
  readonly metrics: LayoutSpacingMetrics;
}

export interface AutoDiameterPolicy {
  readonly id: string;
  resolve(metrics: LayoutSpacingMetrics): AutoDiameterResolution;
}

interface FlatFittedPoints {
  readonly xs: Float64Array;
  readonly ys: Float64Array;
  readonly count: number;
  readonly fitScale: number;
  readonly stripCount: number;
  readonly seedStepPx: number;
}

function collectFlatFittedPoints(screenMaps: ScreenMapDict, paneSize: number): FlatFittedPoints {
  const strips = collectLayoutStrips(screenMaps);
  let xmin = Infinity;
  let xmax = -Infinity;
  let ymin = Infinity;
  let ymax = -Infinity;
  let total = 0;

  for (const strip of strips) {
    const n = Math.min(strip.xs.length, strip.ys.length);
    for (let i = 0; i < n; i += 1) {
      const x = strip.xs[i];
      const y = strip.ys[i];
      if (!Number.isFinite(x) || !Number.isFinite(y)) {
        continue;
      }
      if (x < xmin) xmin = x;
      if (x > xmax) xmax = x;
      if (y < ymin) ymin = y;
      if (y > ymax) ymax = y;
      total += 1;
    }
  }

  if (total === 0 || !Number.isFinite(xmin) || paneSize <= 0) {
    return { xs: new Float64Array(0), ys: new Float64Array(0), count: 0, fitScale: 1, stripCount: strips.length, seedStepPx: 0 };
  }

  const w = xmax - xmin;
  const h = ymax - ymin;
  const avail = FIT_MARGIN * paneSize;
  const fitScale = Math.min(w > 0 ? avail / w : avail, h > 0 ? avail / h : avail);
  if (!Number.isFinite(fitScale) || fitScale <= 0) {
    return { xs: new Float64Array(0), ys: new Float64Array(0), count: 0, fitScale: 1, stripCount: strips.length, seedStepPx: 0 };
  }

  const xs = new Float64Array(total);
  const ys = new Float64Array(total);
  let cursor = 0;
  let minConsecutiveStep = Infinity;

  for (const strip of strips) {
    const n = Math.min(strip.xs.length, strip.ys.length);
    let prevX = NaN;
    let prevY = NaN;
    for (let i = 0; i < n; i += 1) {
      const x = strip.xs[i];
      const y = strip.ys[i];
      if (!Number.isFinite(x) || !Number.isFinite(y)) {
        continue;
      }
      const px = (x - xmin) * fitScale;
      const py = (y - ymin) * fitScale;
      xs[cursor] = px;
      ys[cursor] = py;
      if (Number.isFinite(prevX)) {
        const d = Math.hypot(px - prevX, py - prevY);
        if (d > DUPLICATE_EPSILON_PX && d < minConsecutiveStep) {
          minConsecutiveStep = d;
        }
      }
      prevX = px;
      prevY = py;
      cursor += 1;
    }
  }

  const fallbackStep = Math.sqrt((avail * avail) / Math.max(total, 1));
  const seedStepPx = Number.isFinite(minConsecutiveStep) ? minConsecutiveStep : fallbackStep;
  return { xs, ys, count: cursor, fitScale, stripCount: strips.length, seedStepPx };
}

function nearestNeighborsAllPairs(xs: Float64Array, ys: Float64Array, count: number): number[] {
  const epsSq = DUPLICATE_EPSILON_PX * DUPLICATE_EPSILON_PX;
  const out: number[] = [];
  for (let i = 0; i < count; i += 1) {
    const xi = xs[i];
    const yi = ys[i];
    let bestSq = Infinity;
    for (let j = 0; j < count; j += 1) {
      if (i === j) {
        continue;
      }
      const dx = xs[j] - xi;
      const dy = ys[j] - yi;
      const sq = dx * dx + dy * dy;
      if (sq > epsSq && sq < bestSq) {
        bestSq = sq;
      }
    }
    if (Number.isFinite(bestSq)) {
      out.push(Math.sqrt(bestSq));
    }
  }
  return out;
}

function nearestNeighborsSpatialHash(
  xs: Float64Array,
  ys: Float64Array,
  count: number,
  seedStepPx: number,
): number[] {
  const cellSize = Math.max(seedStepPx * 1.25, 1);
  const invCell = 1 / cellSize;
  const grid = new Map<string, number[]>();

  for (let i = 0; i < count; i += 1) {
    const gx = Math.floor(xs[i] * invCell);
    const gy = Math.floor(ys[i] * invCell);
    const key = `${gx},${gy}`;
    const bucket = grid.get(key);
    if (bucket) {
      bucket.push(i);
    } else {
      grid.set(key, [i]);
    }
  }

  const epsSq = DUPLICATE_EPSILON_PX * DUPLICATE_EPSILON_PX;
  const out: number[] = [];
  for (let i = 0; i < count; i += 1) {
    const xi = xs[i];
    const yi = ys[i];
    const gx = Math.floor(xi * invCell);
    const gy = Math.floor(yi * invCell);
    let bestSq = Infinity;

    for (let oy = -1; oy <= 1; oy += 1) {
      for (let ox = -1; ox <= 1; ox += 1) {
        const bucket = grid.get(`${gx + ox},${gy + oy}`);
        if (!bucket) {
          continue;
        }
        for (const j of bucket) {
          if (i === j) {
            continue;
          }
          const dx = xs[j] - xi;
          const dy = ys[j] - yi;
          const sq = dx * dx + dy * dy;
          if (sq > epsSq && sq < bestSq) {
            bestSq = sq;
          }
        }
      }
    }
    if (Number.isFinite(bestSq)) {
      out.push(Math.sqrt(bestSq));
    }
  }
  return out;
}

function maxDeclaredStripDiameter(screenMaps: ScreenMapDict): number {
  let declared = 0;
  const consider = (value: unknown): void => {
    if (typeof value === 'number' && Number.isFinite(value) && value > declared) {
      declared = value;
    }
  };
  for (const group of Object.values(screenMaps ?? {})) {
    if (!group || typeof group !== 'object') {
      continue;
    }
    if (group.strips && typeof group.strips === 'object') {
      for (const strip of Object.values(group.strips)) {
        consider(strip?.diameter);
      }
    } else {
      consider(group.diameter);
    }
  }
  return declared;
}

/**
 * Measures the fitted geometry and exact Euclidean nearest-neighbor spacing
 * (in pane CSS pixels) across all strips in `screenMaps`.
 */
export function measureLayoutSpacing(screenMaps: ScreenMapDict, paneSize: number): LayoutSpacingMetrics {
  const flat = collectFlatFittedPoints(screenMaps, paneSize);
  const declaredDiameter = maxDeclaredStripDiameter(screenMaps);
  const declaredDiameterPx = declaredDiameter > 0 ? declaredDiameter * flat.fitScale : null;

  if (flat.count < 2) {
    return {
      paneSize,
      fitScale: flat.fitScale,
      totalPoints: flat.count,
      stripCount: flat.stripCount,
      nearestNeighborPx: Infinity,
      declaredDiameter,
      declaredDiameterPx,
    };
  }

  const distances =
    flat.count <= EXACT_ALL_PAIRS_LIMIT
      ? nearestNeighborsAllPairs(flat.xs, flat.ys, flat.count)
      : nearestNeighborsSpatialHash(flat.xs, flat.ys, flat.count, flat.seedStepPx);

  let nearestNeighborPx = flat.seedStepPx;
  if (distances.length > 0) {
    distances.sort((a, b) => a - b);
    // Use the tight non-degenerate pitch (5th percentile, clamped to index 0 for small N)
    // so mixed-density layouts stay overlap-free at their tightest neighbor pair while
    // remaining exact for uniform strips, rings, and 2D grids.
    const idx = Math.floor((distances.length - 1) * 0.05);
    nearestNeighborPx = distances[idx];
  }

  return {
    paneSize,
    fitScale: flat.fitScale,
    totalPoints: flat.count,
    stripCount: flat.stripCount,
    nearestNeighborPx,
    declaredDiameter,
    declaredDiameterPx,
  };
}

/**
 * Default v1 policy (`touching-neighbor-v1`):
 * - Sets auto-sized LEDs to exact 1.0x nearest-neighbor pitch (`diameterPx = nearestNeighborPx`),
 *   giving zero gap and zero overlap between adjacent LEDs.
 * - Clamps any declared diameter exceeding `nearestNeighborPx` down to exact touching width
 *   and emits an actionable web-view warning.
 */
export const TOUCHING_NEIGHBOR_POLICY: AutoDiameterPolicy = {
  id: 'touching-neighbor-v1',
  resolve(metrics: LayoutSpacingMetrics): AutoDiameterResolution {
    if (metrics.totalPoints < 2 || !Number.isFinite(metrics.nearestNeighborPx) || metrics.nearestNeighborPx <= 0) {
      const fallbackPx =
        metrics.declaredDiameterPx !== null
          ? Math.max(MIN_LED_DIAMETER_PX, Math.min(metrics.paneSize * 0.5, metrics.declaredDiameterPx))
          : LEGACY_DEFAULT_DIAMETER_PX;
      return {
        policyId: this.id,
        diameterPx: fallbackPx,
        reason: 'fallback-single-led',
        warning: null,
        metrics,
      };
    }

    const maxSanityPx = Math.max(MIN_LED_DIAMETER_PX, metrics.paneSize * 0.5);
    const touchingPx = Math.max(MIN_LED_DIAMETER_PX, Math.min(maxSanityPx, metrics.nearestNeighborPx));

    if (metrics.declaredDiameterPx !== null) {
      if (metrics.declaredDiameterPx > touchingPx * OVERLAP_TOLERANCE) {
        const overlapPct = Math.round(((metrics.declaredDiameterPx / touchingPx) - 1) * 100);
        return {
          policyId: this.id,
          diameterPx: touchingPx,
          reason: 'declared-overlap-clamped',
          warning:
            `[AutoDiameter:${this.id}] Overlapping LED diameter detected: declared ` +
            `${metrics.declaredDiameterPx.toFixed(2)}px exceeds nearest-neighbor spacing ` +
            `${touchingPx.toFixed(2)}px (+${overlapPct}% overlap). Auto-adjusting to exact ` +
            `touching width ${touchingPx.toFixed(2)}px.`,
          metrics,
        };
      }
      return {
        policyId: this.id,
        diameterPx: Math.max(MIN_LED_DIAMETER_PX, metrics.declaredDiameterPx),
        reason: 'declared-fit',
        warning: null,
        metrics,
      };
    }

    const legacyOverlaps = LEGACY_DEFAULT_DIAMETER_PX > touchingPx * OVERLAP_TOLERANCE;
    const legacyNote = legacyOverlaps
      ? ` (legacy ${LEGACY_DEFAULT_DIAMETER_PX}px default would overlap by +${Math.round(
          ((LEGACY_DEFAULT_DIAMETER_PX / touchingPx) - 1) * 100,
        )}%)`
      : '';
    return {
      policyId: this.id,
      diameterPx: touchingPx,
      reason: 'auto-touching-neighbor',
      warning:
        `[AutoDiameter:${this.id}] No valid LED diameter declared; auto-adjusting to exact ` +
        `touching neighbor width ${touchingPx.toFixed(2)}px${legacyNote}.`,
      metrics,
    };
  },
};

export const DEFAULT_AUTO_DIAMETER_POLICY: AutoDiameterPolicy = TOUCHING_NEIGHBOR_POLICY;

const policyRegistry = new Map<string, AutoDiameterPolicy>([
  [TOUCHING_NEIGHBOR_POLICY.id, TOUCHING_NEIGHBOR_POLICY],
]);

export function registerAutoDiameterPolicy(policy: AutoDiameterPolicy): void {
  policyRegistry.set(policy.id, policy);
}

export function getAutoDiameterPolicy(idOrPolicy?: string | AutoDiameterPolicy): AutoDiameterPolicy {
  if (!idOrPolicy) {
    return DEFAULT_AUTO_DIAMETER_POLICY;
  }
  if (typeof idOrPolicy !== 'string') {
    return idOrPolicy;
  }
  return policyRegistry.get(idOrPolicy) ?? DEFAULT_AUTO_DIAMETER_POLICY;
}

export function resolveAutoDiameter(
  screenMaps: ScreenMapDict,
  paneSize: number,
  options?: {
    policy?: string | AutoDiameterPolicy;
    explicitDiameterPx?: number;
  },
): AutoDiameterResolution {
  const metrics = measureLayoutSpacing(screenMaps, paneSize);
  const policy = getAutoDiameterPolicy(options?.policy);

  const explicit = options?.explicitDiameterPx;
  if (typeof explicit === 'number' && Number.isFinite(explicit) && explicit > 0) {
    const touchingPx =
      Number.isFinite(metrics.nearestNeighborPx) && metrics.nearestNeighborPx > 0
        ? Math.max(MIN_LED_DIAMETER_PX, metrics.nearestNeighborPx)
        : null;
    const warning =
      touchingPx !== null && explicit > touchingPx * OVERLAP_TOLERANCE
        ? `[AutoDiameter:${policy.id}] Explicit diameter override ${explicit.toFixed(2)}px ` +
          `exceeds nearest-neighbor spacing ${touchingPx.toFixed(2)}px and will overlap.`
        : null;
    return {
      policyId: policy.id,
      diameterPx: explicit,
      reason: 'explicit-override',
      warning,
      metrics,
    };
  }

  return policy.resolve(metrics);
}

export function computeAutoDiameterPx(
  screenMaps: ScreenMapDict,
  paneSize: number,
  policy?: string | AutoDiameterPolicy,
): number {
  return resolveAutoDiameter(screenMaps, paneSize, { policy }).diameterPx;
}
