/**
 * Telemetry history and the numbers derived for the telemetry popover.
 *
 * The history is two fixed `Float32Array(60)` rings. Writing a sample is two
 * float stores, so it costs nothing to keep while the popover is closed; the
 * sparkline is drawn only while it is open.
 */

import type { StripFrameData } from './types.ts';

export const TELEMETRY_SAMPLES = 60;

/** Current of one colour channel of a 5 V addressable LED at full brightness. */
export const MILLIAMPS_PER_CHANNEL = 20;

export class TelemetryHistory {
  private readonly fps = new Float32Array(TELEMETRY_SAMPLES);
  private readonly frameMs = new Float32Array(TELEMETRY_SAMPLES);
  private head = 0;
  private filled = 0;
  /** Goes up with every sample, so a drawing loop can skip unchanged frames. */
  version = 0;

  get length(): number {
    return this.filled;
  }

  push(fps: number, frameMs: number): void {
    this.fps[this.head] = Number.isFinite(fps) ? fps : 0;
    this.frameMs[this.head] = Number.isFinite(frameMs) ? frameMs : 0;
    this.head = (this.head + 1) % TELEMETRY_SAMPLES;
    this.filled = Math.min(TELEMETRY_SAMPLES, this.filled + 1);
    this.version += 1;
  }

  clear(): void {
    this.head = 0;
    this.filled = 0;
    this.version += 1;
  }

  /** Copies the samples, oldest first, into `out` and returns how many there are. */
  read(series: 'fps' | 'frameMs', out: Float32Array): number {
    const source = series === 'fps' ? this.fps : this.frameMs;
    const count = Math.min(this.filled, out.length);
    const start = (this.head - count + TELEMETRY_SAMPLES) % TELEMETRY_SAMPLES;
    for (let i = 0; i < count; i += 1) {
      out[i] = source[(start + i) % TELEMETRY_SAMPLES];
    }
    return count;
  }
}

/**
 * What the LEDs of one frame would draw from a 5 V supply, in milliamps.
 *
 * The usual rule of thumb: each colour channel draws 20 mA at full
 * brightness and scales with its value. It leaves out the idle current of
 * the LED controllers and the voltage drop along a strip, so it is an upper
 * estimate for sizing a supply, not a measurement.
 */
export function estimateMilliamps(frame: readonly StripFrameData[]): number {
  let sum = 0;
  for (const strip of frame) {
    const data = strip.pixel_data;
    for (let i = 0; i < data.length; i += 1) {
      sum += data[i];
    }
  }
  return (sum / 255) * MILLIAMPS_PER_CHANNEL;
}

export function formatCurrent(milliamps: number): string {
  if (!Number.isFinite(milliamps) || milliamps <= 0) {
    return '0 mA';
  }
  return milliamps >= 1000 ? `${(milliamps / 1000).toFixed(2)} A` : `${Math.round(milliamps)} mA`;
}

/** `mm:ss`, or `h:mm:ss` from one hour on. */
export function formatElapsed(ms: number): string {
  const total = Math.max(0, Math.floor(ms / 1000));
  const seconds = String(total % 60).padStart(2, '0');
  const minutes = Math.floor(total / 60) % 60;
  const hours = Math.floor(total / 3600);
  if (hours > 0) {
    return `${hours}:${String(minutes).padStart(2, '0')}:${seconds}`;
  }
  return `${String(minutes).padStart(2, '0')}:${seconds}`;
}

export interface SparklineSeries {
  values: Float32Array;
  count: number;
  color: string;
}

/**
 * Draws each series as a line scaled to its own maximum, newest sample at
 * the right edge. With fewer than `TELEMETRY_SAMPLES` samples the line
 * starts part-way across, so the time axis does not stretch as it fills.
 */
export function drawSparkline(
  ctx: CanvasRenderingContext2D,
  width: number,
  height: number,
  series: readonly SparklineSeries[],
): void {
  ctx.clearRect(0, 0, width, height);
  const pad = 2;
  const step = (width - pad * 2) / (TELEMETRY_SAMPLES - 1);
  for (const s of series) {
    if (s.count === 0) {
      continue;
    }
    let max = 0;
    for (let i = 0; i < s.count; i += 1) {
      max = Math.max(max, s.values[i]);
    }
    const scale = max > 0 ? (height - pad * 2) / max : 0;
    ctx.beginPath();
    for (let i = 0; i < s.count; i += 1) {
      const x = width - pad - (s.count - 1 - i) * step;
      const y = height - pad - s.values[i] * scale;
      if (i === 0) {
        ctx.moveTo(x, y);
      } else {
        ctx.lineTo(x, y);
      }
    }
    if (s.count === 1) {
      // One sample has no line to draw; show it as a short tick.
      ctx.lineTo(width - pad - step, height - pad - s.values[0] * scale);
    }
    ctx.strokeStyle = s.color;
    ctx.lineWidth = 1.5;
    ctx.lineJoin = 'round';
    ctx.stroke();
  }
}
