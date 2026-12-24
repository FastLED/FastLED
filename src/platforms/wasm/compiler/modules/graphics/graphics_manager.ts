/**
 * Strict TypeScript 2D WebGL Graphics Manager for FastLED WebAssembly.
 *
 * Uses WebGL NEAREST filtering for crisp pixel-perfect LED grid rendering and
 * never mutates `canvas.style.width/height` (CSS owns display layout).
 */

import type { FrameDataWithMap, ScreenMapDict, ScreenMapStrip, StripFrameData } from '../../src/engine/types.ts';
import { computeScreenMapBounds, type LegacyScreenMap } from './graphics_utils.ts';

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

export interface GraphicsManagerArgs {
  canvasId?: string;
  canvas?: HTMLCanvasElement | OffscreenCanvas;
  usePixelatedRendering?: boolean;
}

interface CachedGlobalBounds {
  minX: number;
  minY: number;
  gridWidth: number;
  gridHeight: number;
}

function asBytes(raw: Uint8Array | number[] | undefined): Uint8Array | null {
  if (!raw) {
    return null;
  }
  if (raw instanceof Uint8Array) {
    return raw;
  }
  if (Array.isArray(raw)) {
    return Uint8Array.from(raw);
  }
  return null;
}

export class GraphicsManager {
  public canvasId: string | HTMLCanvasElement | OffscreenCanvas | undefined;
  public canvas: HTMLCanvasElement | OffscreenCanvas | null = null;
  public gl: WebGLRenderingContext | null = null;
  public program: WebGLProgram | null = null;
  public positionBuffer: WebGLBuffer | null = null;
  public texCoordBuffer: WebGLBuffer | null = null;
  public texture: WebGLTexture | null = null;
  public texData: Uint8Array | null = null;
  public screenMaps: Record<string, LegacyScreenMap> = {};
  public args: { usePixelatedRendering: boolean };
  public texWidth = 0;
  public texHeight = 0;
  public gridWidth = 0;
  public gridHeight = 0;

  private _cachedGlobalBounds: CachedGlobalBounds | null = null;
  private _boundsStale = true;

  constructor(graphicsArgs: GraphicsManagerArgs) {
    const { canvasId, canvas, usePixelatedRendering = true } = graphicsArgs;
    this.canvasId = canvas ?? canvasId;
    this.args = { usePixelatedRendering };
    this.initialize();
  }

  initialize(): boolean {
    const isOffscreenCanvas = typeof OffscreenCanvas !== 'undefined' && this.canvasId instanceof OffscreenCanvas;
    const isHTMLCanvas = typeof HTMLCanvasElement !== 'undefined' && this.canvasId instanceof HTMLCanvasElement;

    if (isOffscreenCanvas || isHTMLCanvas) {
      this.canvas = this.canvasId as HTMLCanvasElement | OffscreenCanvas;
    } else if (typeof this.canvasId === 'string' && typeof document !== 'undefined') {
      const el = document.getElementById(this.canvasId);
      if (!(el instanceof HTMLCanvasElement)) {
        console.error(`Canvas with id ${this.canvasId} not found`);
        return false;
      }
      this.canvas = el;
    } else {
      console.error('Invalid canvas parameter: must be string ID, HTMLCanvasElement, or OffscreenCanvas');
      return false;
    }

    return this.initWebGL();
  }

  updateScreenMap(screenMapsData: ScreenMapDict | Record<string, LegacyScreenMap>): void {
    this.screenMaps = screenMapsData as Record<string, LegacyScreenMap>;
    this._boundsStale = true;

    for (const screenMap of Object.values(this.screenMaps)) {
      if (screenMap?.strips) {
        screenMap._cachedBounds = computeScreenMapBounds(screenMap);
      }
    }
  }

  updateDisplay(frameData: FrameDataWithMap): void {
    if (!this.gl || !this.canvas) {
      console.warn('Graphics manager not properly initialized');
      return;
    }
    this.clearTexture();
    this.processFrameData(frameData);
    this.render();
  }

  clearTexture(): void {
    this.texData?.fill(0);
  }

  processFrameData(frameData: FrameDataWithMap): void {
    this.updateCanvas(frameData);
  }

  render(): void {
    const gl = this.gl;
    if (!gl || !this.program) {
      return;
    }

    gl.viewport(0, 0, gl.canvas.width, gl.canvas.height);
    gl.clearColor(0, 0, 0, 1);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.useProgram(this.program);

    const positionLocation = gl.getAttribLocation(this.program, 'a_position');
    gl.enableVertexAttribArray(positionLocation);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.positionBuffer);
    gl.vertexAttribPointer(positionLocation, 2, gl.FLOAT, false, 0, 0);

    const texCoordLocation = gl.getAttribLocation(this.program, 'a_texCoord');
    gl.enableVertexAttribArray(texCoordLocation);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.texCoordBuffer);
    gl.vertexAttribPointer(texCoordLocation, 2, gl.FLOAT, false, 0, 0);

    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }

  reset(): void {
    if (this.gl) {
      this.gl.deleteBuffer(this.positionBuffer);
      this.gl.deleteBuffer(this.texCoordBuffer);
      this.gl.deleteTexture(this.texture);
      this.gl.deleteProgram(this.program);
    }
    this.texWidth = 0;
    this.texHeight = 0;
    this.gl = null;
  }

  dispose(): void {
    this.reset();
  }

  initWebGL(): boolean {
    if (!this.canvas) {
      return false;
    }
    const gl = this.canvas.getContext('webgl') as WebGLRenderingContext | null;
    if (!gl) {
      console.error('WebGL not supported');
      return false;
    }
    this.gl = gl;

    const vertexShader = this.createShader(gl.VERTEX_SHADER, VERTEX_SHADER_SRC);
    const fragmentShader = this.createShader(gl.FRAGMENT_SHADER, FRAGMENT_SHADER_SRC);
    if (!vertexShader || !fragmentShader) {
      return false;
    }

    this.program = this.createProgram(vertexShader, fragmentShader);
    if (!this.program) {
      return false;
    }

    this.positionBuffer = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.positionBuffer);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([-1, -1, 1, -1, -1, 1, 1, 1]), gl.STREAM_DRAW);

    this.texCoordBuffer = gl.createBuffer();
    gl.bindBuffer(gl.ARRAY_BUFFER, this.texCoordBuffer);
    gl.bufferData(gl.ARRAY_BUFFER, new Float32Array([0, 0, 1, 0, 0, 1, 1, 1]), gl.STREAM_DRAW);

    this.texture = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, this.texture);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
    return true;
  }

  createShader(type: number, source: string): WebGLShader | null {
    const gl = this.gl;
    if (!gl) {
      return null;
    }
    const shader = gl.createShader(type);
    if (!shader) {
      return null;
    }
    gl.shaderSource(shader, source);
    gl.compileShader(shader);
    if (!gl.getShaderParameter(shader, gl.COMPILE_STATUS)) {
      console.error('Shader compile error:', gl.getShaderInfoLog(shader));
      gl.deleteShader(shader);
      return null;
    }
    return shader;
  }

  createProgram(vertexShader: WebGLShader, fragmentShader: WebGLShader): WebGLProgram | null {
    const gl = this.gl;
    if (!gl) {
      return null;
    }
    const program = gl.createProgram();
    if (!program) {
      return null;
    }
    gl.attachShader(program, vertexShader);
    gl.attachShader(program, fragmentShader);
    gl.linkProgram(program);
    if (!gl.getProgramParameter(program, gl.LINK_STATUS)) {
      console.error('Program link error:', gl.getProgramInfoLog(program));
      gl.deleteProgram(program);
      return null;
    }
    return program;
  }

  updateCanvas(frameData: FrameDataWithMap | StripFrameData[]): void {
    if (!Array.isArray(frameData) || frameData.length === 0) {
      return;
    }
    if (!this.gl && !this.initWebGL()) {
      return;
    }
    const gl = this.gl;
    if (!gl || !this.program || !this.canvas) {
      return;
    }

    if (Object.keys(this.screenMaps).length > 0) {
      if (this._boundsStale || !this._cachedGlobalBounds) {
        let globalMinX = Number.POSITIVE_INFINITY;
        let globalMinY = Number.POSITIVE_INFINITY;
        let globalMaxX = Number.NEGATIVE_INFINITY;
        let globalMaxY = Number.NEGATIVE_INFINITY;

        for (const screenMap of Object.values(this.screenMaps)) {
          const bounds = screenMap._cachedBounds ?? computeScreenMapBounds(screenMap);
          globalMinX = Math.min(globalMinX, bounds.absMin[0]);
          globalMinY = Math.min(globalMinY, bounds.absMin[1]);
          globalMaxX = Math.max(globalMaxX, bounds.absMax[0]);
          globalMaxY = Math.max(globalMaxY, bounds.absMax[1]);
        }

        this._cachedGlobalBounds = {
          minX: globalMinX,
          minY: globalMinY,
          gridWidth: globalMaxX - globalMinX + 1,
          gridHeight: globalMaxY - globalMinY + 1,
        };
        this._boundsStale = false;
      }

      this.gridWidth = this._cachedGlobalBounds.gridWidth;
      this.gridHeight = this._cachedGlobalBounds.gridHeight;

      const MIN_CANVAS_DIM = 640;
      const maxDim = Math.max(this.gridWidth, this.gridHeight);
      const displayScale = maxDim > 0 ? Math.max(1, Math.ceil(MIN_CANVAS_DIM / maxDim)) : 1;
      const displayWidth = this.gridWidth * displayScale;
      const displayHeight = this.gridHeight * displayScale;

      if (this.canvas.width !== displayWidth || this.canvas.height !== displayHeight) {
        try {
          this.canvas.width = displayWidth;
          this.canvas.height = displayHeight;
        } catch {
          return;
        }
        gl.viewport(0, 0, displayWidth, displayHeight);
      }
    }

    const canvasWidth = gl.canvas.width;
    const canvasHeight = gl.canvas.height;
    const texBaseWidth = this.gridWidth || canvasWidth;
    const texBaseHeight = this.gridHeight || canvasHeight;
    const newTexWidth = 2 ** Math.ceil(Math.log2(Math.max(1, texBaseWidth)));
    const newTexHeight = 2 ** Math.ceil(Math.log2(Math.max(1, texBaseHeight)));

    if (this.texWidth !== newTexWidth || this.texHeight !== newTexHeight || !this.texData) {
      this.texWidth = newTexWidth;
      this.texHeight = newTexHeight;

      gl.bindTexture(gl.TEXTURE_2D, this.texture);
      gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGB, this.texWidth, this.texHeight, 0, gl.RGB, gl.UNSIGNED_BYTE, null);
      this.texData = new Uint8Array(this.texWidth * this.texHeight * 3);
    }

    if (Object.keys(this.screenMaps).length === 0 || !this._cachedGlobalBounds) {
      return;
    }

    const texData = this.texData;
    texData.fill(0);

    const minX = this._cachedGlobalBounds.minX;
    const minY = this._cachedGlobalBounds.minY;

    for (const strip of frameData) {
      if (!strip) {
        continue;
      }
      const data = asBytes(strip.pixel_data as Uint8Array | number[] | undefined);
      if (!data) {
        continue;
      }
      const stripKey = String(strip.strip_id);
      const screenMap = this.screenMaps[stripKey];
      const stripData: ScreenMapStrip | undefined = screenMap?.strips?.[stripKey];
      const xArray = stripData?.map?.x ?? stripData?.x;
      const yArray = stripData?.map?.y ?? stripData?.y;
      if (!stripData || !xArray || !yArray) {
        continue;
      }

      const pixelCount = Math.floor(data.length / 3);
      const len = Math.min(xArray.length, yArray.length);
      const rawDiameter = stripData.diameter;
      const diameter = typeof rawDiameter === 'number' && Number.isFinite(rawDiameter) && rawDiameter > 0 ? rawDiameter : 1.0;
      const radius = Math.floor(diameter / 2);

      for (let i = 0; i < pixelCount; i += 1) {
        if (i >= len) {
          continue;
        }
        const x = (xArray[i] - minX) | 0;
        const y = (yArray[i] - minY) | 0;
        if (x < 0 || x >= this.gridWidth || y < 0 || y >= this.gridHeight) {
          continue;
        }

        const srcIndex = i * 3;
        const r = data[srcIndex] & 0xff;
        const g = data[srcIndex + 1] & 0xff;
        const b = data[srcIndex + 2] & 0xff;

        for (let dy = -radius; dy <= radius; dy += 1) {
          for (let dx = -radius; dx <= radius; dx += 1) {
            const px = x + dx;
            const py = y + dy;
            if (px >= 0 && px < this.gridWidth && py >= 0 && py < this.gridHeight) {
              const destIndex = (py * this.texWidth + px) * 3;
              texData[destIndex] = r;
              texData[destIndex + 1] = g;
              texData[destIndex + 2] = b;
            }
          }
        }
      }
    }

    gl.bindTexture(gl.TEXTURE_2D, this.texture);
    gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, this.texWidth, this.texHeight, gl.RGB, gl.UNSIGNED_BYTE, texData);

    gl.viewport(0, 0, canvasWidth, canvasHeight);
    gl.clearColor(0, 0, 0, 1);
    gl.clear(gl.COLOR_BUFFER_BIT);
    gl.useProgram(this.program);

    const positionLocation = gl.getAttribLocation(this.program, 'a_position');
    gl.enableVertexAttribArray(positionLocation);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.positionBuffer);
    gl.vertexAttribPointer(positionLocation, 2, gl.FLOAT, false, 0, 0);

    const texCoordLocation = gl.getAttribLocation(this.program, 'a_texCoord');
    gl.enableVertexAttribArray(texCoordLocation);

    const gridW = this.gridWidth || canvasWidth;
    const gridH = this.gridHeight || canvasHeight;
    const texCoords = new Float32Array([
      0,
      0,
      gridW / this.texWidth,
      0,
      0,
      gridH / this.texHeight,
      gridW / this.texWidth,
      gridH / this.texHeight,
    ]);
    gl.bindBuffer(gl.ARRAY_BUFFER, this.texCoordBuffer);
    gl.bufferData(gl.ARRAY_BUFFER, texCoords, gl.STREAM_DRAW);
    gl.vertexAttribPointer(texCoordLocation, 2, gl.FLOAT, false, 0, 0);

    gl.drawArrays(gl.TRIANGLE_STRIP, 0, 4);
  }
}
