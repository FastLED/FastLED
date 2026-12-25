/**
 * Strict TypeScript MediaRecorder controller and PNG frame snapshot exporter.
 */

import type { VideoSettings } from './types.ts';

function pickSupportedMimeType(preferred: string): string {
  if (typeof MediaRecorder === 'undefined') {
    return '';
  }
  const candidates = [
    preferred,
    'video/webm;codecs=vp9',
    'video/webm;codecs=vp8',
    'video/mp4;codecs=avc1.42E01E',
    'video/webm',
  ];
  for (const mime of candidates) {
    if (mime && MediaRecorder.isTypeSupported(mime)) {
      return mime;
    }
  }
  return '';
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
      // rather than leave the export without an answer.
      const giveUp = setTimeout(() => resolve(null), 3000);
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
