/**
 * Strict TypeScript 2D WebGL tile renderer for FastLED LED visualization (`gfx=0`).
 *
 * Renders LEDs onto a sharp pixelated WebGL texture without mutating
 * `canvas.style.width/height` (CSS owns display layout).
 */

import { buildLedLayout, collectLayoutStrips, type LedLayout } from './ledLayout.ts';
import type { FrameDataWithMap, RendererBackend, ScreenMapBounds, ScreenMapDict, ScreenMapGroup } from './types.ts';

const VERTEX_SHADER_SRC = `
attribute vec2 a_position;
attribute vec2 a_texCoord;
varying vec2 v_texCoord;
void main() {
  gl_Position = vec4(a_position, 0.0, 1.0);
  v_texCoord = a_texCoord;
}
`;

const FRAGMENT_SHADER_SRC = `
precision mediump float;
uniform sampler2D u_image;
varying vec2 v_texCoord;
void main() {
  gl_FragColor = texture2D(u_image, v_texCoord);
}
`;

function nextPow2(value: number): number {
  let n = 1;
  while (n < value) {
    n <<= 1;
  }
  return n;
}

function computeGroupBounds(group: ScreenMapGroup): ScreenMapBounds | null {
  let minX = Number.POSITIVE_INFINITY;
  let minY = Number.POSITIVE_INFINITY;
  let maxX = Number.NEGATIVE_INFINITY;
  let maxY = Number.NEGATIVE_INFINITY;
  let found = false;

  const visit = (xs: number[] | undefined, ys: number[] | undefined): void => {
    if (!xs || !ys) {
      return;
    }
    const len = Math.min(xs.length, ys.length);
    for (let i = 0; i < len; i += 1) {
      const x = xs[i];
      const y = ys[i];
      if (x < minX) minX = x;
      if (x > maxX) maxX = x;
      if (y < minY) minY = y;
      if (y > maxY) maxY = y;
      found = true;
    }
  };

  if (group.strips) {
    for (const strip of Object.values(group.strips)) {
      visit(strip.map?.x ?? strip.x, strip.map?.y ?? strip.y);
    }
  } else {
    visit(group.map?.x ?? group.x, group.map?.y ?? group.y);
  }

  if (!found) {
    return null;
  }
  return {
    absMin: [minX, minY],
    absMax: [maxX, maxY],
    width: Math.max(1, maxX - minX + 1),
    height: Math.max(1, maxY - minY + 1),
  };
}

const MAX_GRID_TEXELS = 2048 * 2048;

export class GraphicsManager2D implements RendererBackend {
  private readonly canvas: HTMLCanvasElement | OffscreenCanvas;
  private gl: WebGLRenderingContext | null = null;
  private program: WebGLProgram | null = null;
  private positionBuffer: WebGLBuffer | null = null;
  private texCoordBuffer: WebGLBuffer | null = null;
  private texture: WebGLTexture | null = null;
  private texData: Uint8Array | null = null;
  private texWidth = 0;
  private texHeight = 0;
  private gridWidth = 0;
  private gridHeight = 0;
  private screenMaps: ScreenMapDict = {};
  private globalBounds: ScreenMapBounds | null = null;
  private maxGridSide = 1024;
  private boundsStale = true;
  /** Scale from ScreenMap units to grid cells in the frame last drawn. */
  private gridScale = 0;

  constructor(canvas: HTMLCanvasElement | OffscreenCanvas) {
    this.canvas = canvas;
    this.initWebGL();
  }

  private initWebGL(): void {
    // Save PNG reads the canvas at any time, also while the sketch is paused.
    const keep = { preserveDrawingBuffer: true };
    const gl = (this.canvas.getContext('webgl2', keep) ??
      this.canvas.getContext('webgl', keep)) as WebGLRenderingContext | null;
    if (!gl) {
      return;
    }
    this.gl = gl;
    // The grid sizes both the texture and the canvas. Texture sides are rounded
    // up to a power of two, so the limit must be one.
    const viewport = gl.getParameter(gl.MAX_VIEWPORT_DIMS) as Int32Array;
    const maxSide = Math.min(
      gl.getParameter(gl.MAX_TEXTURE_SIZE) as number,
      gl.getParameter(gl.MAX_RENDERBUFFER_SIZE) as number,
      viewport[0],
      viewport[1],
    );
    this.maxGridSide = 2 ** Math.floor(Math.log2(maxSide));

    const vs = this.compileShader(gl, gl.VERTEX_SHADER, VERTEX_SHADER_SRC);
    const fs = this.compileShader(gl, gl.FRAGMENT_SHADER, FRAGMENT_SHADER_SRC);
    if (!vs || !fs) {
      return;
    }

    const program = gl.createProgram();
    if (!program) {
      return;
    }
    gl.attachShader(program, vs);
    gl.attachShader(program, fs);
    gl.linkProgram(program);
    gl.deleteShader(vs);
    gl.deleteShader(fs);

    if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
      gl.deleteProgram(program);
      return;
    }
    this.program = program;

    this.positionBuffer = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.positionBuffer);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STATIC_DRAW);

    this.texCoordBuffer = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.texCoordBuffer);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STATIC_DRAW);

    this.texture = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, this.texture);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
  }

  private compileShader(gl: WebGLRenderingContext, type: number, source: string): WebGLShader | null {
    const shader = gl.createShader(type);
    if (!shader) {
      return null;
    }
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
      gl.deleteShader(shader);
      return null;
    }
    return shader;
  }

  updateScreenMap(screenMaps: ScreenMapDict): void {
    if (!screenMaps || Object.keys(screenMaps).length === 0) {
      return;
    }
    this.screenMaps = screenMaps;
    this.boundsStale = true;
  }

  private recomputeBounds(): ScreenMapBounds | null {
    if (!this.boundsStale && this.globalBounds) {
      return this.globalBounds;
    }
    let minX = Number.POSITIVE_INFINITY;
    let minY = Number.POSITIVE_INFINITY;
    let maxX = Number.NEGATIVE_INFINITY;
    let maxY = Number.NEGATIVE_INFINITY;
    let found = false;

    for (const group of Object.values(this.screenMaps)) {
      const bounds = computeGroupBounds(group);
      if (!bounds) {
        continue;
      }
      if (bounds.absMin[0] < minX) minX = bounds.absMin[0];
      if (bounds.absMin[1] < minY) minY = bounds.absMin[1];
      if (bounds.absMax[0] > maxX) maxX = bounds.absMax[0];
      if (bounds.absMax[1] > maxY) maxY = bounds.absMax[1];
      found = true;
    }

    this.boundsStale = false;
    if (!found) {
      this.globalBounds = null;
      return null;
    }
    this.globalBounds = {
      absMin: [minX, minY],
      absMax: [maxX, maxY],
      width: Math.max(1, Math.ceil(maxX - minX) + 1),
      height: Math.max(1, Math.ceil(maxY - minY) + 1),
    };
    return this.globalBounds;
  }

  private ensureTexture(gridW: number, gridH: number): void {
    const targetW = nextPow2(Math.max(1, gridW));
    const targetH = nextPow2(Math.max(1, gridH));
    if (
      this.texWidth === targetW &&
      this.texHeight === targetH &&
      this.gridWidth === gridW &&
      this.gridHeight === gridH &&
      this.texData
    ) {
      return;
    }
    this.texWidth = targetW;
    this.texHeight = targetH;
    this.gridWidth = gridW;
    this.gridHeight = gridH;
    this.texData = new Uint8Array(targetW * targetH * 4);

    // Keep backing buffer crisp at 512px scale while NEVER touching canvas.style.
    // Larger grids get one pixel per cell so NEAREST sampling skips no LED.
    const aspect = gridW / Math.max(1, gridH);
    const backingBase = Math.max(512, gridW, gridH);
    this.canvas.width = aspect >= 1 ? backingBase : Math.max(64, Math.round(backingBase * aspect));
    this.canvas.height = aspect >= 1 ? Math.max(64, Math.round(backingBase / aspect)) : backingBase;

    if (this.gl && this.texCoordBuffer) {
      const u = gridW / targetW;
      const v = gridH / targetH;
      this.gl.bindBuffer(this.gl.ARRAY_BUFFER, this.texCoordBuffer);
      this.gl.bufferData(this.gl.ARRAY_BUFFER, new Float32Array([0, 0, u, 0, 0, v, u, v]), this.gl.STATIC_DRAW);
    }
  }

  updateCanvas(frameData: FrameDataWithMap): void {
    if (!this.gl || !this.program || !this.texture) {
      return;
    }
    if (frameData.screenMap) {
      this.updateScreenMap(frameData.screenMap);
    }
    const bounds = this.recomputeBounds();
    if (!bounds) {
      return;
    }

    const spanX = Math.max(0, bounds.absMax[0] - bounds.absMin[0]);
    const spanY = Math.max(0, bounds.absMax[1] - bounds.absMin[1]);
    // One texel per coordinate, so long strips keep every LED distinct. Shrink
    // only past the GPU's limits, or, by halving the longer texture side, for
    // sparse 2D layouts whose per-frame upload would be too large.
    let scale = Math.min(1, (this.maxGridSide - 1) / Math.max(1, spanX, spanY));
    let gridW = 1;
    let gridH = 1;
    for (;;) {
      // The epsilon keeps a rescaled span from rounding back up a whole cell.
      gridW = Math.max(1, Math.ceil(spanX * scale - 1e-6) + 1);
      gridH = Math.max(1, Math.ceil(spanY * scale - 1e-6) + 1);
      const texW = nextPow2(gridW);
      const texH = nextPow2(gridH);
      if (texW * texH <= MAX_GRID_TEXELS) {
        break;
      }
      scale = (Math.max(texW, texH) / 2 - 1) / (texW >= texH ? spanX : spanY);
    }
    this.ensureTexture(gridW, gridH);
    this.gridScale = scale;

    const tex = this.texData;
    if (!tex) {
      return;
    }
    tex.fill(0);
    // Set alpha channel to opaque black background.
    for (let i = 3; i < tex.length; i += 4) {
      tex[i] = 255;
    }

    for (const strip of frameData) {
      const group = this.screenMaps[String(strip.strip_id)];
      const stripMap = group?.strips?.[String(strip.strip_id)] ?? group;
      const xs = stripMap?.map?.x ?? stripMap?.x;
      const ys = stripMap?.map?.y ?? stripMap?.y;
      const pixels = strip.pixel_data;
      if (!xs || !ys || !pixels) {
        continue;
      }
      const rawDiameter = stripMap?.diameter;
      const diameter =
        typeof rawDiameter === 'number' && Number.isFinite(rawDiameter) && rawDiameter > 0
          ? rawDiameter
          : 1.0;
      const radius = Math.floor(diameter / 2);
      const count = Math.min(xs.length, ys.length, Math.floor(pixels.length / 3));
      for (let i = 0; i < count; i += 1) {
        const cx = Math.max(0, Math.min(gridW - 1, Math.round((xs[i] - bounds.absMin[0]) * scale)));
        const cy = Math.max(0, Math.min(gridH - 1, Math.round((ys[i] - bounds.absMin[1]) * scale)));
        const r = pixels[i * 3];
        const g = pixels[i * 3 + 1];
        const b = pixels[i * 3 + 2];
        for (let dy = -radius; dy <= radius; dy += 1) {
          for (let dx = -radius; dx <= radius; dx += 1) {
            const px = cx + dx;
            const py = cy + dy;
            if (px >= 0 && px < gridW && py >= 0 && py < gridH) {
              const idx = (py * this.texWidth + px) * 4;
              tex[idx] = r;
              tex[idx + 1] = g;
              tex[idx + 2] = b;
              tex[idx + 3] = 255;
            }
          }
        }
      }
    }

    const gl = this.gl;
    // Reset WebGL2 state left dirty by Three.js / UnrealBloomPass when switching
    // live from Bloom -> Tile on the same canvas context (#5732).
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    if ('bindVertexArray' in gl && typeof (gl as WebGL2RenderingContext).bindVertexArray === 'function') {
      (gl as WebGL2RenderingContext).bindVertexArray(null);
    }
    gl.disable(gl.BLEND);
    gl.disable(gl.DEPTH_TEST);
    gl.disable(gl.SCISSOR_TEST);
    gl.disable(gl.CULL_FACE);

    gl.viewport(0, 0, this.canvas.width, this.canvas.height);
    gl.clearColor(0, 0, 0, 1);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.useProgram(this.program);

    const posLoc = gl.getAttribLocation(this.program, 'a_position');
    gl.bindBuffer(gl.ARRAY_BUFFER, this.positionBuffer);
    gl.enableVertexAttribArray(posLoc);
    gl.vertexAttribPointer(posLoc, 2, gl.FLOAT, false, 0, 0);

    const texLoc = gl.getAttribLocation(this.program, 'a_texCoord');
    gl.bindBuffer(gl.ARRAY_BUFFER, this.texCoordBuffer);
    gl.enableVertexAttribArray(texLoc);
    gl.vertexAttribPointer(texLoc, 2, gl.FLOAT, false, 0, 0);

    gl.activeTexture(gl.TEXTURE0);
    gl.bindTexture(gl.TEXTURE_2D, this.texture);
    const samplerLoc = gl.getUniformLocation(this.program, 'u_image');
    if (samplerLoc) {
      gl.uniform1i(samplerLoc, 0);
    }
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, this.texWidth, this.texHeight, 0, gl.RGBA, gl.UNSIGNED_BYTE, tex);
    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }

  getLedLayout(): LedLayout | null {
    const bounds = this.globalBounds;
    const gridW = this.gridWidth;
    const gridH = this.gridHeight;
    if (!bounds || this.gridScale <= 0 || gridW <= 0 || gridH <= 0) {
      return null;
    }
    const scale = this.gridScale;
    const cell = (value: number, min: number, cells: number): number =>
      Math.max(0, Math.min(cells - 1, Math.round((value - min) * scale)));
    // Grid row 0 is drawn at the bottom of the canvas.
    return buildLedLayout(collectLayoutStrips(this.screenMaps), this.canvas.width / this.canvas.height, (x, y) => [
      (cell(x, bounds.absMin[0], gridW) + 0.5) / gridW,
      1 - (cell(y, bounds.absMin[1], gridH) + 0.5) / gridH,
    ]);
  }

  dispose(): void {
    const gl = this.gl;
    if (!gl) {
      return;
    }
    if (this.program) {
      const posLoc = gl.getAttribLocation(this.program, 'a_position');
      if (posLoc >= 0) gl.disableVertexAttribArray(posLoc);
      const texLoc = gl.getAttribLocation(this.program, 'a_texCoord');
      if (texLoc >= 0) gl.disableVertexAttribArray(texLoc);
    }
    if (this.texture) gl.deleteTexture(this.texture);
    if (this.positionBuffer) gl.deleteBuffer(this.positionBuffer);
    if (this.texCoordBuffer) gl.deleteBuffer(this.texCoordBuffer);
    if (this.program) gl.deleteProgram(this.program);
    this.texture = null;
    this.positionBuffer = null;
    this.texCoordBuffer = null;
    this.program = null;
    this.gl = null;
  }
}
