/**
 * Strict TypeScript boundary adapter for @fastled/gfx/core.
 *
 * INVARIANT: Never mutates HTMLCanvasElement.style.width/height so CSS owns
 * display layout on both OffscreenCanvas (Chromium) and main-thread fallback
 * (Linux WebKit2GTK / Tauri).
 */

import { createGfxCore } from '@fastled/gfx/core';
import type {
  FrameDataWithMap,
  RendererBackend,
  ScreenMapDict,
  ScreenMapGroup,
  ScreenMapStrip,
  StripCoordinates,
} from './types.ts';

interface GfxCoreInstance {
  setBloom(config: { mode: 'auto' | 'off' }): void;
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

function stripCoords(strip: ScreenMapStrip | ScreenMapGroup | undefined): StripCoordinates | null {
  if (!strip) {
    return null;
  }
  if (Array.isArray(strip.x) && Array.isArray(strip.y)) {
    const out: StripCoordinates = { x: strip.x, y: strip.y };
    if (typeof strip.diameter === 'number') {
      out.diameter = strip.diameter;
    }
    return out;
  }
  if (strip.map && Array.isArray(strip.map.x) && Array.isArray(strip.map.y)) {
    const out: StripCoordinates = { x: strip.map.x, y: strip.map.y };
    if (typeof strip.diameter === 'number') {
      out.diameter = strip.diameter;
    }
    return out;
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

export interface GraphicsManagerGfxOptions {
  canvas: HTMLCanvasElement | OffscreenCanvas;
  paneSize?: number;
  diameter?: number;
  autoBloom?: boolean;
}

export class GraphicsManagerGfx implements RendererBackend {
  private readonly canvas: HTMLCanvasElement | OffscreenCanvas;
  private readonly paneSize: number;
  private readonly diameter: number;
  private screenMaps: ScreenMapDict = {};
  private lastScreenMapSig = '';
  public core: GfxCoreInstance | null = null;
  private _autoBloom: boolean;

  constructor(options: GraphicsManagerGfxOptions) {
    this.canvas = options.canvas;
    this.paneSize = options.paneSize ?? 800;
    this.diameter = options.diameter ?? 16;
    this._autoBloom = options.autoBloom ?? true;
  }

  get auto_bloom_enabled(): boolean {
    return this._autoBloom;
  }

  set auto_bloom_enabled(value: boolean) {
    this._autoBloom = value !== false;
    this.core?.setBloom(this._autoBloom ? { mode: 'auto' } : { mode: 'off' });
  }

  updateScreenMap(screenMapsData: ScreenMapDict): void {
    if (!screenMapsData || Object.keys(screenMapsData).length === 0) {
      return;
    }
    // Avoid rebuilding GPU screenmap buffers on every frame when the worker
    // re-attaches an unchanged screenMap snapshot.
    const keys = Object.keys(screenMapsData).sort();
    const parts: string[] = [];
    for (const k of keys) {
      const entry = screenMapsData[k];
      const strip = entry?.strips?.[k] ?? entry;
      const xs = strip?.map?.x ?? strip?.x;
      const ys = strip?.map?.y ?? strip?.y;
      const len = xs ? xs.length : 0;
      const x0 = len > 0 ? xs![0] : 0;
      const y0 = ys && ys.length > 0 ? ys[0] : 0;
      const xN = len > 0 ? xs![len - 1] : 0;
      const yN = ys && ys.length > 0 ? ys[ys.length - 1] : 0;
      parts.push(`${k}:${len}:${x0},${y0},${xN},${yN}:${strip?.diameter ?? ''}`);
    }
    const sig = parts.join('|');
    if (sig === this.lastScreenMapSig && this.core) {
      return;
    }
    this.lastScreenMapSig = sig;
    this.screenMaps = screenMapsData;
    if (this.core) {
      this.core.setScreenmap(toGfxScreenmap(this.screenMaps));
      clearInlineCanvasSizing(this.canvas);
    }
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
      this.core = createGfxCore({
        canvas: this.canvas as unknown as HTMLCanvasElement,
        screenmap: toGfxScreenmap(this.screenMaps) as never,
        paneSize: this.paneSize,
        diameter: this.diameter,
        bloom: this._autoBloom ? { mode: 'auto' } : { mode: 'off' },
      }) as unknown as GfxCoreInstance;
      clearInlineCanvasSizing(this.canvas);
    }

    const frame = combineFrame(frameData);
    if (frame.byteLength === 0) {
      return;
    }
    this.core.pushFrame(frame);
  }

  dispose(): void {
    this.core?.dispose();
    this.core = null;
  }
}
