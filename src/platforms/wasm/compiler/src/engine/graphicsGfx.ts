/**
 * Strict TypeScript boundary adapter for @fastled/gfx/core.
 *
 * INVARIANT: Never mutates HTMLCanvasElement.style.width/height so CSS owns
 * display layout on both OffscreenCanvas (Chromium) and main-thread fallback
 * (Linux WebKit2GTK / Tauri).
 */

import { createGfxCore, type BloomConfig } from '@fastled/gfx/core';
import {
  stripCoords,
  computeAutoDiameterPx,
  resolveAutoDiameter,
  type AutoDiameterPolicy,
  type AutoDiameterResolution,
} from './autoDiameter.ts';
import { buildLedLayout, collectLayoutStrips, type LedLayout } from './ledLayout.ts';
import type {
  FrameDataWithMap,
  RendererBackend,
  ScreenMapDict,
  StripCoordinates,
} from './types.ts';

interface GfxCoreInstance {
  /** The layout as drawn: one [x, y] per LED in pane units, y down. */
  readonly screenmap: { points: ReadonlyArray<readonly [number, number]> };
  setBloom(config: BloomConfig): void;
  setDiameter(diameter: number): void;
  getDiameter(): number;
  setScreenmap(screenmap: unknown): void;
  pushFrame(frame: Uint8Array): void;
  getStats(): { framesRendered: number };
  dispose(): void;
}

function asBytes(value: unknown): Uint8Array | null {
  if (value instanceof Uint8Array) {
    return value;
  }
  if (ArrayBuffer.isView(value)) {
    return new Uint8Array(value.buffer, value.byteOffset, value.byteLength);
  }
  if (Array.isArray(value)) {
    return Uint8Array.from(value as number[]);
  }
  return null;
}

export function toGfxScreenmap(screenMaps: ScreenMapDict): Record<string, unknown> {
  if ('map' in screenMaps && screenMaps.map) {
    return screenMaps as unknown as Record<string, unknown>;
  }
  const map: Record<string, StripCoordinates> = {};
  const segments: Array<Record<string, unknown>> = [];
  const groups: Record<string, { color: string }> = {};
  let hasShapes = false;

  for (const [groupId, group] of Object.entries(screenMaps ?? {})) {
    if (group?.strips && typeof group.strips === 'object') {
      for (const [stripId, strip] of Object.entries(group.strips)) {
        if (Array.isArray(strip?.shapes)) {
          hasShapes = true;
          groups[String(groupId)] = { color: '#ffffff' };
          for (const [shapeIndex, shape] of strip.shapes.entries()) {
            segments.push({
              id: `${groupId}:${stripId}:shape${shapeIndex}`,
              type: shape.type,
              pin: String(groupId),
              group: String(groupId),
              x: shape.x ?? [],
              y: shape.y ?? [],
              ...(shape.thickness !== undefined ? { thickness: shape.thickness } : {}),
            });
          }
          continue;
        }
        const coords = stripCoords(strip);
        if (coords) {
          map[`${groupId}:${stripId}`] = coords;
        }
      }
    } else {
      if (Array.isArray(group?.shapes)) {
        hasShapes = true;
        groups[String(groupId)] = { color: '#ffffff' };
        for (const [shapeIndex, shape] of group.shapes.entries()) {
          segments.push({
            id: `${String(groupId)}:shape${shapeIndex}`,
            type: shape.type,
            pin: String(groupId),
            group: String(groupId),
            x: shape.x ?? [],
            y: shape.y ?? [],
            ...(shape.thickness !== undefined ? { thickness: shape.thickness } : {}),
          });
        }
        continue;
      }
      const coords = stripCoords(group);
      if (coords) {
        map[groupId] = coords;
      }
    }
  }

  if (hasShapes) {
    for (const id of Object.keys(map)) {
      groups[id] = { color: '#ffffff' };
    }
    return {
      version: 2,
      groups,
      segments: [
        ...segments,
        ...Object.entries(map).map(([id, value]) => ({
          id,
          type: 'led_strip',
          pin: id,
          group: id,
          x: value.x,
          y: value.y,
          ...(value.diameter !== undefined ? { diameter: value.diameter } : {}),
        })),
      ],
    };
  }

  if (Object.keys(map).length === 0) {
    throw new Error('screenmap: no coordinate strips found');
  }
  return { map };
}

function combineFrame(frameData: FrameDataWithMap): Uint8Array {
  const strips = Array.isArray(frameData) ? frameData : [frameData];
  const chunks: Uint8Array[] = [];
  let totalLength = 0;

  for (const strip of strips) {
    const raw = (strip as unknown as { pixel_data?: unknown; pixels?: unknown })?.pixel_data ??
      (strip as unknown as { pixels?: unknown })?.pixels;
    const bytes = asBytes(raw);
    if (!bytes) {
      throw new Error(`frame-data: strip ${strip?.strip_id ?? 'unknown'} has no RGB8 bytes`);
    }
    chunks.push(bytes);
    totalLength += bytes.byteLength;
  }

  const output = new Uint8Array(totalLength);
  let offset = 0;
  for (const bytes of chunks) {
    output.set(bytes, offset);
    offset += bytes.byteLength;
  }
  return output;
}

function clearInlineCanvasSizing(canvas: HTMLCanvasElement | OffscreenCanvas): void {
  // Defensively ensure @fastled/gfx / Three.js cannot lock canvas.style.width/height
  // to backing-buffer pixels on main-thread HTMLCanvasElement fallback (#302, #5731).
  if (typeof HTMLCanvasElement !== 'undefined' && canvas instanceof HTMLCanvasElement) {
    if (canvas.style.width) {
      canvas.style.width = '';
    }
    if (canvas.style.height) {
      canvas.style.height = '';
    }
  }
}

export {
  computeAutoDiameterPx,
  resolveAutoDiameter,
  type AutoDiameterPolicy,
  type AutoDiameterResolution,
};

// gfx 0.1.1 couples auto strength to an iris that enlarges bright points.
// Use its manual strength API when the iris could grow past the closest pair.
// The upstream iris adds at most 80% to the base diameter.
function boundedBloom(resolution: AutoDiameterResolution | null, brightness: number): BloomConfig {
  if (!resolution || resolution.diameterPx * 1.8 <= resolution.metrics.nearestNeighborPx) {
    return { mode: 'auto' };
  }
  // Reduce the glow as the average channel approaches full brightness.
  return { mode: 'manual', strength: 0.5 + 1.5 * (1 - brightness) };
}

export interface GraphicsManagerGfxOptions {
  canvas: HTMLCanvasElement | OffscreenCanvas;
  paneSize?: number;
  diameter?: number;
  autoBloom?: boolean;
  autoDiameterPolicy?: string | AutoDiameterPolicy;
}

export class GraphicsManagerGfx implements RendererBackend {
  private readonly canvas: HTMLCanvasElement | OffscreenCanvas;
  private readonly paneSize: number;
  private readonly explicitDiameter: number | undefined;
  private readonly autoDiameterPolicy: string | AutoDiameterPolicy | undefined;
  private screenMaps: ScreenMapDict = {};
  private appliedLayout = '';
  private lastWarnedKey = '';
  public lastDiameterResolution: AutoDiameterResolution | null = null;
  public core: GfxCoreInstance | null = null;
  private _autoBloom: boolean;
  private lastBrightness = 0;

  constructor(options: GraphicsManagerGfxOptions) {
    this.canvas = options.canvas;
    this.paneSize = options.paneSize ?? 800;
    this.explicitDiameter =
      typeof options.diameter === 'number' && Number.isFinite(options.diameter) && options.diameter > 0
        ? options.diameter
        : undefined;
    this.autoDiameterPolicy = options.autoDiameterPolicy;
    this._autoBloom = options.autoBloom ?? true;
  }

  private resolveDiameterPx(layoutKey: string): number {
    const resolution = resolveAutoDiameter(this.screenMaps, this.paneSize, {
      policy: this.autoDiameterPolicy,
      explicitDiameterPx: this.explicitDiameter,
    });
    this.lastDiameterResolution = resolution;
    if (resolution.warning && layoutKey !== this.lastWarnedKey) {
      this.lastWarnedKey = layoutKey;
      console.warn(resolution.warning);
    }
    return resolution.diameterPx;
  }

  get auto_bloom_enabled(): boolean {
    return this._autoBloom;
  }

  set auto_bloom_enabled(value: boolean) {
    this._autoBloom = value !== false;
    this.core?.setBloom(this._autoBloom ? boundedBloom(this.lastDiameterResolution, this.lastBrightness) : { mode: 'off' });
  }

  updateScreenMap(screenMapsData: ScreenMapDict): void {
    if (!screenMapsData || Object.keys(screenMapsData).length === 0) {
      return;
    }
    // The worker re-attaches the same map object to every frame, and replaces it
    // (never mutates it) on a layout update, so identity is the per-frame check.
    if (screenMapsData === this.screenMaps) {
      return;
    }
    this.screenMaps = screenMapsData;
    if (this.core) {
      this.applyScreenmap(this.core);
    }
  }

  /** Rebuild GPU geometry, unless a new map object describes the same layout. */
  private applyScreenmap(core: GfxCoreInstance): void {
    const screenmap = toGfxScreenmap(this.screenMaps);
    const layout = JSON.stringify(screenmap);
    if (layout === this.appliedLayout) {
      return;
    }
    core.setScreenmap(screenmap);
    core.setDiameter(this.resolveDiameterPx(layout));
    if (this._autoBloom) core.setBloom(boundedBloom(this.lastDiameterResolution, this.lastBrightness));
    this.appliedLayout = layout;
    clearInlineCanvasSizing(this.canvas);
  }

  updateCanvas(frameData: FrameDataWithMap): void {
    if (!frameData) {
      return;
    }
    if (frameData.screenMap) {
      this.updateScreenMap(frameData.screenMap);
    }
    if (!this.core) {
      if (Object.keys(this.screenMaps).length === 0) {
        return;
      }
      const screenmap = toGfxScreenmap(this.screenMaps);
      const layout = JSON.stringify(screenmap);
      // Software WebGL can stall input for seconds when large, auto-sized
      // sprites fill a supersampled bloom buffer. Pace the renderer separately
      // from the sketch and keep the full canvas resolution for PNG and video.
      const gl = this.canvas.getContext('webgl2', {
        alpha: true, antialias: false, preserveDrawingBuffer: true,
      }) as WebGL2RenderingContext | null;
      const info = gl?.getExtension('WEBGL_debug_renderer_info');
      const software = gl && info &&
        /swiftshader|llvmpipe|softpipe|software rasterizer/i.test(
          String(gl.getParameter(info.UNMASKED_RENDERER_WEBGL)),
        );
      const diameter = this.resolveDiameterPx(layout);
      this.core = createGfxCore({
        canvas: this.canvas as unknown as HTMLCanvasElement,
        screenmap: screenmap as never,
        paneSize: this.paneSize,
        ...(software ? { targetFPS: 30 } : {}),
        diameter,
        bloom: this._autoBloom ? boundedBloom(this.lastDiameterResolution, this.lastBrightness) : { mode: 'off' },
        // Save PNG reads the canvas at any time, also while the sketch is paused.
        preserveDrawingBuffer: true,
      }) as unknown as GfxCoreInstance;
      this.appliedLayout = layout;
      clearInlineCanvasSizing(this.canvas);
    }

    const frame = combineFrame(frameData);
    if (frame.byteLength === 0) {
      return;
    }
    // A paused viewer can toggle bloom without receiving another frame.
    // Cache only the mean, including when bloom is off.
    let sum = 0;
    for (let i = 0; i < frame.length; i += 1) {
      sum += frame[i];
    }
    this.lastBrightness = sum / (255 * frame.length);
    if (this._autoBloom) {
      const bloom = boundedBloom(this.lastDiameterResolution, this.lastBrightness);
      if (bloom.mode === 'manual') this.core.setBloom(bloom);
    }
    this.core.pushFrame(frame);
  }

  getLedLayout(): LedLayout | null {
    const points = this.core?.screenmap.points;
    if (!points) {
      return null;
    }
    const strips = collectLayoutStrips(this.screenMaps);
    let total = 0;
    for (const strip of strips) {
      total += Math.min(strip.xs.length, strip.ys.length);
    }
    // A layout with shapes, or one the core has not taken yet, cannot be matched up.
    if (total !== points.length) {
      return null;
    }
    const pane = this.paneSize;
    return buildLedLayout(strips, 1, (_x, _y, flat) => [points[flat][0] / pane, points[flat][1] / pane]);
  }

  dispose(): void {
    this.core?.dispose();
    this.core = null;
  }
}
