/**
 * Core strict TypeScript interfaces for the FastLED WASM engine and UI store.
 */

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
}

export interface ConsoleEntry {
  id: number;
  channel: 'serial' | 'debug';
  level: 'log' | 'warn' | 'error';
  text: string;
  timestamp: number;
}

export interface JsonInspectorEvent {
  id: number;
  direction: 'in' | 'out';
  timestamp: number;
  payload: unknown;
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

export interface EngineState {
  status: 'booting' | 'ready' | 'error';
  errorMessage: string | null;
  running: boolean;
  title: string;
  description: string;
  gfxMode: GfxMode;
  autoBloom: boolean;
  renderOnMainThread: boolean;
  capabilities: WorkerCapabilities;
  strips: StripInfo[];
  uiElements: UIElement[];
  uiValues: Record<string, UIValue>;
  perf: PerfStats;
  serialLines: ConsoleEntry[];
  debugLines: ConsoleEntry[];
  inspectorEvents: JsonInspectorEvent[];
  inspectorPaused: boolean;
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
  updateScreenMap(screenMaps: ScreenMapDict): void;
  updateCanvas(frameData: FrameDataWithMap): void;
  dispose(): void;
}
