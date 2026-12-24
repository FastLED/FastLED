/**
 * Strict TypeScript virtual filesystem bridge helpers for streaming assets into
 * the Emscripten WASM module before setup().
 */

import type { AssetManifestEntry } from './types.ts';

export interface EmscriptenFsModule {
  ccall: (ident: string, returnType: string | null, argTypes: string[], args: unknown[]) => unknown;
  lengthBytesUTF8: (str: string) => number;
  stringToUTF8: (str: string, outPtr: number, maxBytesToWrite: number) => void;
  _malloc: (size: number) => number;
  _free: (ptr: number) => void;
  HEAPU8: Uint8Array;
}

export function jsAppendFileRaw(
  moduleInstance: EmscriptenFsModule,
  pathCstr: number,
  dataBytes: number,
  lenInt: number,
): void {
  const ok = moduleInstance.ccall(
    'jsAppendFile',
    'number',
    ['number', 'number', 'number'],
    [pathCstr, dataBytes, lenInt],
  );
  if (!ok) {
    throw new Error('WASM filesystem rejected the file append');
  }
}

export function jsAppendFileUint8(moduleInstance: EmscriptenFsModule, path: string, blob: Uint8Array): void {
  const byteLen = moduleInstance.lengthBytesUTF8(path) + 1;
  const pathCstr = moduleInstance._malloc(byteLen);
  const dataPtr = moduleInstance._malloc(blob.length);
  try {
    moduleInstance.stringToUTF8(path, pathCstr, byteLen);
    moduleInstance.HEAPU8.set(blob, dataPtr);
    jsAppendFileRaw(moduleInstance, pathCstr, dataPtr, blob.length);
  } finally {
    moduleInstance._free(dataPtr);
    moduleInstance._free(pathCstr);
  }
}

export function partitionFiles(
  files: ReadonlyArray<AssetManifestEntry>,
  immediateExtensions: ReadonlyArray<string>,
): [AssetManifestEntry[], AssetManifestEntry[]] {
  const immediate: AssetManifestEntry[] = [];
  const streaming: AssetManifestEntry[] = [];
  const lowerExts = immediateExtensions.map((ext) => ext.toLowerCase());

  for (const file of files) {
    const pathLower = file.path.toLowerCase();
    if (lowerExts.some((ext) => pathLower.endsWith(ext))) {
      immediate.push(file);
    } else {
      streaming.push(file);
    }
  }
  return [immediate, streaming];
}

export function buildFileManifest(files: ReadonlyArray<AssetManifestEntry>, frameRate: number): {
  files: Array<{ path: string; size?: number }>;
  frameRate: number;
} {
  return {
    files: files.map((file) => ({ path: file.path, size: file.size })),
    frameRate,
  };
}
