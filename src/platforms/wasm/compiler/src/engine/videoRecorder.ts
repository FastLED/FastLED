/**
 * Strict TypeScript MediaRecorder controller and PNG frame snapshot exporter.
 */

import type { VideoSettings } from './types.ts';

export interface VideoCodec {
  mime: string;
  label: string;
}

/** The codecs offered in Video Settings, in the order they are listed. */
export const VIDEO_CODECS: readonly VideoCodec[] = [
  { mime: 'video/mp4;codecs=avc1.42E01E', label: 'H.264 Baseline (MP4)' },
  { mime: 'video/webm;codecs=vp8', label: 'VP8 (WebM — Fast)' },
  { mime: 'video/webm;codecs=vp9', label: 'VP9 (WebM — Balanced)' },
  { mime: 'video/webm', label: 'WebM (Auto)' },
  { mime: 'video/webm;codecs=av1', label: 'AV1 (WebM — High Quality)' },
];

/** What is tried, in order, when the chosen codec cannot be recorded here. */
const FALLBACK_MIME_TYPES: readonly string[] = [
  'video/webm;codecs=vp9',
  'video/webm;codecs=vp8',
  'video/mp4;codecs=avc1.42E01E',
  'video/webm',
];

export type MimeSupport = (mime: string) => boolean;

/** Asks this browser's MediaRecorder; a browser without one records nothing. */
export const browserMimeSupport: MimeSupport = (mime) => {
  if (typeof MediaRecorder === 'undefined' || typeof MediaRecorder.isTypeSupported !== 'function') {
    return false;
  }
  try {
    return MediaRecorder.isTypeSupported(mime);
  } catch {
    return false;
  }
};

export interface ProbedVideoCodec extends VideoCodec {
  supported: boolean;
}

export function probeVideoCodecs(isSupported: MimeSupport = browserMimeSupport): ProbedVideoCodec[] {
  return VIDEO_CODECS.map((codec) => ({ ...codec, supported: isSupported(codec.mime) }));
}

/** `preferred` when it can be recorded, else the first fallback that can, else ''. */
export function pickSupportedMimeType(preferred: string, isSupported: MimeSupport = browserMimeSupport): string {
  for (const mime of [preferred, ...FALLBACK_MIME_TYPES]) {
    if (mime && isSupported(mime)) {
      return mime;
    }
  }
  return '';
}

export interface QualityPreset {
  id: string;
  label: string;
  hint: string;
  videoBitrate: number;
  audioBitrate: number;
  fps: number;
}

/**
 * One-click bitrate and frame-rate choices. A recording always has the
 * canvas's own resolution; the names say what picture size each bitrate
 * suits, not a size the recording is scaled to.
 */
export const QUALITY_PRESETS: readonly QualityPreset[] = [
  {
    id: 'web-720p',
    label: 'Web 720p',
    hint: '5 Mbps at 30 fps: small files for sharing',
    videoBitrate: 5,
    audioBitrate: 128,
    fps: 30,
  },
  {
    id: 'high-1080p',
    label: 'High 1080p',
    hint: '12 Mbps at 60 fps',
    videoBitrate: 12,
    audioBitrate: 192,
    fps: 60,
  },
  {
    id: 'lossless-like',
    label: 'Lossless-like',
    hint: '50 Mbps at 60 fps: the highest bitrate, large files',
    videoBitrate: 50,
    audioBitrate: 320,
    fps: 60,
  },
];

/** The preset whose values `settings` has, if any. */
export function matchingQualityPreset(settings: VideoSettings): QualityPreset | null {
  return (
    QUALITY_PRESETS.find(
      (p) =>
        p.videoBitrate === settings.videoBitrate && p.audioBitrate === settings.audioBitrate && p.fps === settings.fps,
    ) ?? null
  );
}

export function downloadBlob(blob: Blob, filename: string): void {
  const url = URL.createObjectURL(blob);
  const a = document.createElement('a');
  a.href = url;
  a.download = filename;
  document.body.appendChild(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(url), 5000);
}

export class VideoRecorderController {
  private recorder: MediaRecorder | null = null;
  private stream: MediaStream | null = null;

  isRecording(): boolean {
    return this.recorder !== null && this.recorder.state === 'recording';
  }

  start(canvas: HTMLCanvasElement, settings: VideoSettings, title: string, onStopped: () => void): void {
    if (typeof MediaRecorder === 'undefined' || typeof canvas.captureStream !== 'function') {
      throw new Error('Video recording is not supported in this browser.');
    }
    this.stop();
    const stream = canvas.captureStream(settings.fps);
    const mimeType = pickSupportedMimeType(settings.videoCodec);
    const options: MediaRecorderOptions = {
      videoBitsPerSecond: Math.round(settings.videoBitrate * 1_000_000),
      ...(mimeType ? { mimeType } : {}),
    };
    const recorder = new MediaRecorder(stream, options);
    const localChunks: Blob[] = [];
    const localStream = stream;
    this.stream = localStream;
    this.recorder = recorder;

    recorder.ondataavailable = (event: BlobEvent) => {
      if (event.data && event.data.size > 0) {
        localChunks.push(event.data);
      }
    };

    recorder.onstop = () => {
      const actualMime = recorder.mimeType || mimeType || 'video/webm';
      const ext = actualMime.includes('mp4') ? 'mp4' : 'webm';
      const safeName = title.replace(/[^a-zA-Z0-9_-]+/g, '_').replace(/^_+|_+$/g, '') || 'fastled';
      const blob = new Blob(localChunks, { type: actualMime });
      if (blob.size > 0) {
        downloadBlob(blob, `${safeName}-${Date.now()}.${ext}`);
      }
      for (const track of localStream.getTracks()) {
        track.stop();
      }
      if (this.recorder === recorder) {
        this.stream = null;
        this.recorder = null;
        onStopped();
      }
    };

    recorder.start(250);
  }

  stop(): void {
    if (this.recorder && this.recorder.state !== 'inactive') {
      this.recorder.stop();
    } else {
      this.cleanupStream();
      this.recorder = null;
    }
  }

  private cleanupStream(): void {
    if (this.stream) {
      for (const track of this.stream.getTracks()) {
        track.stop();
      }
      this.stream = null;
    }
  }

  async exportCanvasPng(
    canvas: HTMLCanvasElement,
    title: string,
    workerCapture?: () => Promise<Blob | null>,
  ): Promise<boolean> {
    const safeName = title.replace(/[^a-zA-Z0-9_-]+/g, '_').replace(/^_+|_+$/g, '') || 'fastled';
    const filename = `${safeName}-frame-${Date.now()}.png`;

    if (workerCapture) {
      const workerBlob = await workerCapture().catch(() => null);
      if (workerBlob && workerBlob.size > 0) {
        downloadBlob(workerBlob, filename);
        return true;
      }
    }

    const blob = await new Promise<Blob | null>((resolve) => {
      // A canvas whose control went to a worker may never call back; give up
      // rather than leave the export without an answer. The page's own canvas
      // always answers, and software rendering can take longer than this.
      const giveUp = workerCapture ? setTimeout(() => resolve(null), 3000) : undefined;
      try {
        canvas.toBlob((result) => {
          clearTimeout(giveUp);
          resolve(result);
        }, 'image/png');
      } catch {
        clearTimeout(giveUp);
        resolve(null);
      }
    });
    if (blob && blob.size > 0) {
      downloadBlob(blob, filename);
      return true;
    }
    return false;
  }
}
