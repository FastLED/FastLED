/**
 * Core strict TypeScript interfaces for the FastLED WASM engine and UI store.
 */

import type { LedLayout } from './ledLayout.ts';

export type GfxMode = 'bloom' | 'tile';

export interface WorkerCapabilities {
  offscreenCanvas: boolean;
  sharedArrayBuffer: boolean;
  transferableObjects: boolean;
  webgl2: boolean;
}

export interface StripCoordinates {
  x: number[];
  y: number[];
  diameter?: number;
}

export interface ScreenMapShape {
  type: string;
  x?: number[];
  y?: number[];
  thickness?: number;
  electrical_group?: string;
}

export interface ScreenMapStrip {
  map?: { x: number[]; y: number[] };
  x?: number[];
  y?: number[];
  diameter?: number;
  min?: [number, number];
  max?: [number, number];
  shapes?: ScreenMapShape[];
}

export interface ScreenMapBounds {
  absMin: [number, number];
  absMax: [number, number];
  width: number;
  height: number;
}

export interface ScreenMapGroup {
  strips?: Record<string, ScreenMapStrip>;
  map?: { x: number[]; y: number[] };
  x?: number[];
  y?: number[];
  diameter?: number;
  shapes?: ScreenMapShape[];
  absMin?: [number, number];
  absMax?: [number, number];
  _cachedBounds?: ScreenMapBounds;
}

export type ScreenMapDict = Record<string, ScreenMapGroup>;

export interface StripFrameData {
  strip_id: number;
  type?: string;
  pixel_data: Uint8Array;
  length?: number;
}

export interface FrameDataWithMap extends Array<StripFrameData> {
  screenMap?: ScreenMapDict;
}

export interface BaseUIElement {
  id: string | number;
  name: string;
  group?: string;
}

export interface TitleUIElement extends BaseUIElement {
  type: 'title';
  text?: string;
}

export interface DescriptionUIElement extends BaseUIElement {
  type: 'description';
  text?: string;
}

export interface HelpUIElement extends BaseUIElement {
  type: 'help';
  markdownContent?: string;
  text?: string;
}

export interface SliderUIElement extends BaseUIElement {
  type: 'slider';
  value: number;
  min: number;
  max: number;
  step?: number;
}

export interface CheckboxUIElement extends BaseUIElement {
  type: 'checkbox';
  value: boolean;
}

export interface ButtonUIElement extends BaseUIElement {
  type: 'button';
  pressed?: boolean;
  value?: boolean;
}

export interface NumberUIElement extends BaseUIElement {
  type: 'number';
  value: number;
  min?: number;
  max?: number;
  step?: number;
}

export interface DropdownUIElement extends BaseUIElement {
  type: 'dropdown';
  value: number;
  options: string[];
}

export interface AudioUIElement extends BaseUIElement {
  type: 'audio';
  /** Set when the sketch supplies the track: `fl::UIAudio(name, url)`. */
  url?: string;
}

export type UIElement =
  | TitleUIElement
  | DescriptionUIElement
  | HelpUIElement
  | SliderUIElement
  | CheckboxUIElement
  | ButtonUIElement
  | NumberUIElement
  | DropdownUIElement
  | AudioUIElement;

export type UIValue = number | boolean | string;

export interface PerfStats {
  fps: number;
  renderFps: number;
  frameTimeMs: number;
  frameCount: number;
  /** Average time in the sketch's `loop()`, per tick. */
  loopMs: number;
  /** Average time drawing a frame, in the worker or on the main thread. */
  renderMs: number;
  /**
   * Average time reading a frame out of the sketch, plus how long the
   * worker's last report waited for the main thread to pick it up.
   */
  transferMs: number;
  /** `loop()` ticks the target frame rate called for that were skipped. */
  droppedFrames: number;
  /** Estimated current of the last frame at 5 V; see `estimateMilliamps`. */
  currentMilliamps: number;
}

export type ConsoleChannel = 'serial' | 'debug';
export type ConsoleLevel = 'log' | 'warn' | 'error';

export interface ConsoleEntry {
  id: number;
  channel: ConsoleChannel;
  level: ConsoleLevel;
  /** The line as the sketch printed it, ANSI escapes included. */
  text: string;
  /** The line without escape sequences, for search, copy and export. */
  plain: string;
  /** When the line last arrived. */
  timestamp: number;
  /** How many times in a row the line arrived. */
  count: number;
}

export interface ConsoleSnapshot {
  entries: readonly ConsoleEntry[];
  serialCount: number;
  warnCount: number;
  errorCount: number;
  /** Warnings and errors that arrived while no log view was showing. */
  unreadWarn: number;
  unreadError: number;
}

export type LogMode = 'hidden' | 'dock' | 'hud';
export type LogFilter = 'all' | 'serial' | 'warn' | 'error' | 'engine';
export type LogTimestampMode = 'off' | 'relative' | 'clock';

export interface LogViewState {
  mode: LogMode;
  /** Height of the docked pane in CSS pixels. */
  dockHeight: number;
  /** Background opacity of the canvas overlay, 0.25 to 0.95. */
  hudOpacity: number;
  /** Lines the canvas overlay shows. */
  hudLines: number;
  /** Fade the overlay out while the sketch is quiet. */
  hudAutoFade: boolean;
  /** A pinned overlay takes pointer input instead of passing it to the canvas. */
  hudPinned: boolean;
  timestamps: LogTimestampMode;
  filter: LogFilter;
  query: string;
  regex: boolean;
}

export interface JsonInspectorEvent {
  id: number;
  direction: 'in' | 'out';
  timestamp: number;
  payload: unknown;
}

export interface InspectorState {
  events: readonly JsonInspectorEvent[];
  paused: boolean;
}

export interface VideoSettings {
  videoCodec: string;
  videoBitrate: number;
  audioCodec: string;
  audioBitrate: number;
  fps: number;
}

export interface StripInfo {
  id: number;
  numLeds: number;
}

export interface AudioState {
  source: 'none' | 'file' | 'mic';
  playing: boolean;
  fileName: string | null;
  currentTime: number;
  duration: number;
  level: number;
  error: string | null;
}

export type Theme = 'dark' | 'contrast' | 'light';

/** Window chrome the user arranges: the controls sidebar and the colour theme. */
export interface ChromeState {
  inspectorWidth: number;
  inspectorCollapsed: boolean;
  theme: Theme;
}

export type Backdrop = 'black' | 'studio' | 'grid' | 'ambient';

/** The canvas viewport: pan and zoom, and the opt-in debugging aids. */
export interface ViewportState {
  zoom: number;
  panX: number;
  panY: number;
  /** Pixel inspector: hover an LED to read its strip, index and colour. */
  inspector: boolean;
  /** ScreenMap overlay: strip outlines, LED indices and coordinate range. */
  overlay: boolean;
  backdrop: Backdrop;
}

export interface EngineState {
  status: 'booting' | 'ready' | 'error';
  errorMessage: string | null;
  running: boolean;
  /** Target loop() rate in frames per second; 0 is uncapped. */
  frameRate: number;
  /** Raised by each sketch reset; the canvas element is replaced when it changes. */
  canvasEpoch: number;
  title: string;
  description: string;
  gfxMode: GfxMode;
  autoBloom: boolean;
  renderOnMainThread: boolean;
  capabilities: WorkerCapabilities;
  strips: StripInfo[];
  uiElements: UIElement[];
  uiValues: Record<string, UIValue>;
  recording: boolean;
  recordingSupported: boolean;
  videoSettings: VideoSettings;
  audio: AudioState;
  terminalAvailable: boolean;
  toast: string | null;
}

export interface AssetManifestEntry {
  path: string;
  size?: number;
  data?: Uint8Array;
}

export interface RendererBackend {
  auto_bloom_enabled?: boolean;
  /** Where each LED is drawn, or null before the first frame of a layout. */
  getLedLayout?(): LedLayout | null;
  updateScreenMap(screenMaps: ScreenMapDict): void;
  updateCanvas(frameData: FrameDataWithMap): void;
  dispose(): void;
}
