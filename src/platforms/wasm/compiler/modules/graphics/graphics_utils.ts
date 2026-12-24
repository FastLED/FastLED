/**
 * Strict TypeScript graphics utility functions for FastLED screen maps.
 */

import type { FrameDataWithMap, ScreenMapDict, ScreenMapGroup, ScreenMapStrip } from '../../src/engine/types.ts';

export interface ScreenMapBoundsResult {
  absMin: [number, number];
  absMax: [number, number];
}

export interface LegacyScreenMap {
  absMax?: [number, number];
  absMin?: [number, number];
  strips?: Record<string, ScreenMapStrip>;
  _cachedBounds?: ScreenMapBoundsResult;
}

export function computeScreenMapBounds(screenMap: LegacyScreenMap | ScreenMapGroup | null | undefined): ScreenMapBoundsResult {
  if (!screenMap || typeof screenMap !== 'object' || !screenMap.strips) {
    console.warn('computeScreenMapBounds: Invalid screenMap structure');
    return { absMin: [0, 0], absMax: [0, 0] };
  }

  let minX = Number.POSITIVE_INFINITY;
  let minY = Number.POSITIVE_INFINITY;
  let maxX = Number.NEGATIVE_INFINITY;
  let maxY = Number.NEGATIVE_INFINITY;
  let hasData = false;

  for (const strip of Object.values(screenMap.strips)) {
    const xArray = strip?.map?.x ?? strip?.x;
    const yArray = strip?.map?.y ?? strip?.y;
    if (!xArray || !yArray) {
      continue;
    }

    const len = Math.min(xArray.length, yArray.length);
    for (let i = 0; i < len; i += 1) {
      const x = xArray[i];
      const y = yArray[i];
      if (typeof x === 'number' && typeof y === 'number' && !Number.isNaN(x) && !Number.isNaN(y)) {
        if (x < minX) minX = x;
        if (x > maxX) maxX = x;
        if (y < minY) minY = y;
        if (y > maxY) maxY = y;
        hasData = true;
      }
    }
  }

  if (!hasData) {
    return { absMin: [0, 0], absMax: [0, 0] };
  }

  return {
    absMin: [minX, minY],
    absMax: [maxX, maxY],
  };
}

export function isDenseGrid(screenMap: LegacyScreenMap | null | undefined): boolean {
  if (!screenMap || typeof screenMap !== 'object' || !screenMap.strips || typeof screenMap.strips !== 'object') {
    return false;
  }

  let totalPixels = 0;
  for (const strip of Object.values(screenMap.strips)) {
    if (!strip || typeof strip !== 'object') {
      continue;
    }
    if (strip.diameter !== undefined) {
      return false;
    }
    const xs = strip.map?.x ?? strip.x;
    const ys = strip.map?.y ?? strip.y;
    if (xs && ys) {
      totalPixels += Math.min(xs.length, ys.length);
    }
  }

  const bounds = computeScreenMapBounds(screenMap);
  const width = 1 + (bounds.absMax[0] - bounds.absMin[0]);
  const height = 1 + (bounds.absMax[1] - bounds.absMin[1]);
  const screenArea = width * height;
  if (screenArea <= 0) {
    return false;
  }

  const pixelDensity = totalPixels / screenArea;
  return pixelDensity > 0.9 && pixelDensity < 1.1;
}

export function allPixelDensitiesUndefined(frameData: FrameDataWithMap | { screenMap?: LegacyScreenMap | ScreenMapDict } | null | undefined): boolean {
  if (!frameData || typeof frameData !== 'object') {
    return true;
  }
  const screenMap = (frameData as { screenMap?: LegacyScreenMap }).screenMap;
  if (!screenMap || !screenMap.strips || typeof screenMap.strips !== 'object') {
    return true;
  }
  for (const strip of Object.values(screenMap.strips)) {
    if (strip && strip.diameter !== undefined) {
      return false;
    }
  }
  return true;
}

export function isDenseScreenMap(frameData: unknown): boolean {
  if (!Array.isArray(frameData)) {
    return false;
  }
  for (const strip of frameData) {
    const map = (strip as { map?: { x?: number[]; y?: number[] } } | null)?.map;
    if (map?.x && map?.y) {
      return true;
    }
  }
  return false;
}

export function createScreenBoundsCalculation(
  _frameData: unknown,
): { calcXPosition: (x: number) => number; calcYPosition: (y: number) => number } {
  return {
    calcXPosition: (x: number) => x,
    calcYPosition: (y: number) => y,
  };
}
