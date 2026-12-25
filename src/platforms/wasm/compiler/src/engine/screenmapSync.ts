/**
 * Pure screen map synchronization helpers (ported from FastLED/cli #250).
 *
 * FastLED creates default screenmap layouts lazily on the C++ side on the first
 * exported frame. This module detects strip IDs referenced in frame data that
 * lack a cached screenmap layout so the worker refreshes them before rendering.
 */

import type { ScreenMapDict, StripFrameData } from './types.ts';

export function stripHasLayout(screenMaps: ScreenMapDict | null | undefined, stripId: string | number): boolean {
  const key = String(stripId);
  if (!screenMaps || typeof screenMaps !== 'object') {
    return false;
  }
  const group = screenMaps[key];
  if (!group || typeof group !== 'object' || !group.strips || typeof group.strips !== 'object') {
    return false;
  }
  return Object.prototype.hasOwnProperty.call(group.strips, key);
}

export function findStripsMissingLayout(
  frameData: ReadonlyArray<Pick<StripFrameData, 'strip_id'>> | null | undefined,
  screenMaps: ScreenMapDict | null | undefined,
): string[] {
  if (!Array.isArray(frameData)) {
    return [];
  }

  const missing: string[] = [];
  const seen = new Set<string>();

  for (const entry of frameData) {
    if (!entry || entry.strip_id === undefined || entry.strip_id === null) {
      continue;
    }
    const key = String(entry.strip_id);
    if (seen.has(key)) {
      continue;
    }
    if (!stripHasLayout(screenMaps, key)) {
      seen.add(key);
      missing.push(key);
    }
  }

  return missing;
}

export function frameNeedsScreenMapRefresh(
  frameData: ReadonlyArray<Pick<StripFrameData, 'strip_id'>> | null | undefined,
  screenMaps: ScreenMapDict | null | undefined,
): boolean {
  return findStripsMissingLayout(frameData, screenMaps).length > 0;
}
