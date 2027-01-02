# Video Recording in the FastLED Web App

The web app in `src/platforms/wasm/compiler/` can record the LED canvas to a video file and save single frames as PNG. Recording uses the browser's `MediaRecorder` API on `canvas.captureStream()`. The recording is video only: no audio track is captured.

## Usage

- Press `R` (or use the record button) to start and stop recording. The file downloads when recording stops.
- Press `S` to save the current frame as PNG.
- Press `?` to list all keyboard shortcuts.

Files are named `<title>-<timestamp>.mp4` or `.webm`, and frames `<title>-frame-<timestamp>.png`.

## Settings

Defaults (see `DEFAULT_VIDEO_SETTINGS` in `src/platforms/wasm/compiler/src/engine/store.ts`):

| Setting | Default |
|---|---|
| Codec | H.264 Baseline (MP4) |
| Video bitrate | 8 Mbps |
| Frame rate | 60 FPS |

One-click quality presets set bitrate and frame rate: Web 720p (5 Mbps, 30 FPS), High 1080p (12 Mbps, 60 FPS) and Lossless-like (50 Mbps, 60 FPS). The names do not rescale the video: a recording always has the canvas's own resolution.

The codecs offered are H.264 (MP4) and VP8, VP9, AV1 or automatic WebM. If the browser cannot record the chosen codec, the app falls back to VP9, VP8, H.264, then plain WebM.

## Source

- `src/platforms/wasm/compiler/src/engine/videoRecorder.ts`: recorder, codec selection and PNG export
- `src/platforms/wasm/compiler/src/engine/runtime.ts`: `toggleRecording()`
- `src/platforms/wasm/compiler/src/ui/shortcuts.ts`: shortcut list

The separate "Record actions" button records changes to the sketch's UI controls for replay, not video.
