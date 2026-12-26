/**
 * Where each LED sits on the canvas, and the pan/zoom math of the viewport.
 *
 * A renderer reports a `LedLayout` for the layout it is drawing. The pixel
 * inspector and the ScreenMap overlay both work from that, so neither needs
 * to know how a renderer fits a ScreenMap into its canvas.
 */

import type { FrameDataWithMap, ScreenMapDict } from './types.ts';

export interface LedLayoutStrip {
  id: number;
  /** Index of the strip's first LED in the layout's flat arrays. */
  offset: number;
  count: number;
}

export interface LedLayout {
  /** Width over height of what the canvas draws. */
  aspect: number;
  /** Per-LED position inside the drawn area, 0..1 from its left edge. */
  u: Float32Array;
  /** Per-LED position inside the drawn area, 0..1 from its top edge. */
  v: Float32Array;
  /** Per-LED ScreenMap coordinates, as the sketch declared them. */
  x: Float32Array;
  y: Float32Array;
  strips: LedLayoutStrip[];
}

export interface LayoutStripSource {
  id: number;
  xs: ArrayLike<number>;
  ys: ArrayLike<number>;
}

/**
 * The strips of a ScreenMap that have LED coordinates, in the order the
 * renderers walk them.
 */
export function collectLayoutStrips(screenMaps: ScreenMapDict | null | undefined): LayoutStripSource[] {
  const out: LayoutStripSource[] = [];
  const add = (key: string, xs: number[] | undefined, ys: number[] | undefined): void => {
    const id = Number(key);
    if (!xs || !ys || !Number.isFinite(id)) {
      return;
    }
    out.push({ id, xs, ys });
  };
  for (const [groupId, group] of Object.entries(screenMaps ?? {})) {
    if (!group || typeof group !== 'object') {
      continue;
    }
    if (group.strips && typeof group.strips === 'object') {
      for (const [stripId, strip] of Object.entries(group.strips)) {
        add(stripId, strip?.map?.x ?? strip?.x, strip?.map?.y ?? strip?.y);
      }
    } else {
      add(groupId, group.map?.x ?? group.x, group.map?.y ?? group.y);
    }
  }
  return out;
}

/** Builds a layout by asking `project` where LED `flat` at (x, y) is drawn. */
export function buildLedLayout(
  strips: LayoutStripSource[],
  aspect: number,
  project: (x: number, y: number, flat: number) => readonly [number, number] | null,
): LedLayout | null {
  let total = 0;
  for (const strip of strips) {
    total += Math.min(strip.xs.length, strip.ys.length);
  }
  if (total === 0 || !Number.isFinite(aspect) || aspect <= 0) {
    return null;
  }
  const layout: LedLayout = {
    aspect,
    u: new Float32Array(total),
    v: new Float32Array(total),
    x: new Float32Array(total),
    y: new Float32Array(total),
    strips: [],
  };
  let flat = 0;
  for (const strip of strips) {
    const count = Math.min(strip.xs.length, strip.ys.length);
    layout.strips.push({ id: strip.id, offset: flat, count });
    for (let i = 0; i < count; i += 1) {
      const uv = project(strip.xs[i], strip.ys[i], flat);
      if (!uv) {
        return null;
      }
      layout.u[flat] = uv[0];
      layout.v[flat] = uv[1];
      layout.x[flat] = strip.xs[i];
      layout.y[flat] = strip.ys[i];
      flat += 1;
    }
  }
  return layout;
}

/**
 * The LED nearest to (u, v), or -1 when none lies within `maxDistance`.
 * Distances are in units of the drawn area's height.
 */
export function findNearestLed(layout: LedLayout, u: number, v: number, maxDistance: number): number {
  let best = -1;
  let bestSq = maxDistance * maxDistance;
  const { aspect } = layout;
  for (let i = 0; i < layout.u.length; i += 1) {
    const dx = (layout.u[i] - u) * aspect;
    const dy = layout.v[i] - v;
    const sq = dx * dx + dy * dy;
    if (sq <= bestSq) {
      bestSq = sq;
      best = i;
    }
  }
  return best;
}

/** Which strip a flat LED index belongs to, and its index on that strip. */
export function locateLed(layout: LedLayout, flat: number): { stripId: number; index: number } | null {
  for (const strip of layout.strips) {
    if (flat >= strip.offset && flat < strip.offset + strip.count) {
      return { stripId: strip.id, index: flat - strip.offset };
    }
  }
  return null;
}

export interface Rect {
  left: number;
  top: number;
  width: number;
  height: number;
}

/** The rectangle `object-fit: contain` draws into, for a box and an aspect ratio. */
export function containRect(box: Rect, aspect: number): Rect {
  if (box.width <= 0 || box.height <= 0 || aspect <= 0) {
    return box;
  }
  const boxAspect = box.width / box.height;
  if (boxAspect > aspect) {
    const width = box.height * aspect;
    return { left: box.left + (box.width - width) / 2, top: box.top, width, height: box.height };
  }
  const height = box.width / aspect;
  return { left: box.left, top: box.top + (box.height - height) / 2, width: box.width, height };
}

export type Rgb = [number, number, number];

export function rgbToHex(rgb: Rgb): string {
  return `#${rgb.map((c) => c.toString(16).padStart(2, '0')).join('').toUpperCase()}`;
}

/**
 * Reads LED colours out of the most recent frame. It keeps a frame only
 * while enabled, so an idle inspector costs nothing.
 */
export class PixelProbe {
  private frame: FrameDataWithMap | null = null;
  private on = false;

  get enabled(): boolean {
    return this.on;
  }

  setEnabled(enabled: boolean): void {
    this.on = enabled;
    if (!enabled) {
      this.frame = null;
    }
  }

  retain(frame: FrameDataWithMap): void {
    if (this.on) {
      this.frame = frame;
    }
  }

  read(stripId: number, index: number): Rgb | null {
    const strip = this.frame?.find((s) => s.strip_id === stripId);
    const pixels = strip?.pixel_data;
    if (!pixels || index < 0 || index * 3 + 2 >= pixels.length) {
      return null;
    }
    return [pixels[index * 3], pixels[index * 3 + 1], pixels[index * 3 + 2]];
  }
}

export const VIEW_MIN_ZOOM = 0.5;
export const VIEW_MAX_ZOOM = 8;
/** A zoom this close to 100% becomes exactly 100%. */
const VIEW_SNAP = 0.03;

export interface ViewTransform {
  zoom: number;
  panX: number;
  panY: number;
}

export const IDENTITY_VIEW: ViewTransform = { zoom: 1, panX: 0, panY: 0 };

function clampZoom(zoom: number): number {
  if (!Number.isFinite(zoom)) {
    return 1;
  }
  const clamped = Math.min(VIEW_MAX_ZOOM, Math.max(VIEW_MIN_ZOOM, zoom));
  return Math.abs(clamped - 1) < VIEW_SNAP ? 1 : clamped;
}

/**
 * Keeps a view inside its frame: zoomed in, the picture always covers the
 * frame; zoomed out, it stays centred.
 */
export function clampView(view: ViewTransform, width: number, height: number): ViewTransform {
  const zoom = clampZoom(view.zoom);
  const fit = (pan: number, size: number): number => {
    const slack = size * (1 - zoom);
    if (zoom <= 1) {
      return slack / 2;
    }
    return Math.min(0, Math.max(slack, Number.isFinite(pan) ? pan : 0));
  };
  return { zoom, panX: fit(view.panX, width), panY: fit(view.panY, height) };
}

/** Zooms by `factor`, keeping the frame point (px, py) over the same picture point. */
export function zoomAbout(
  view: ViewTransform,
  factor: number,
  px: number,
  py: number,
  width: number,
  height: number,
): ViewTransform {
  const zoom = clampZoom(view.zoom * factor);
  const k = zoom / view.zoom;
  return clampView({ zoom, panX: px - (px - view.panX) * k, panY: py - (py - view.panY) * k }, width, height);
}
