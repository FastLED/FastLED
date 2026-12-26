/**
 * Strict TypeScript WebAudio + AudioWorklet (with ScriptProcessor fallback)
 * engine for FastLED audio-reactive sketches.
 *
 * Streams Int16 PCM buffers directly to the WASM worker without coupling to DOM
 * elements. React UI controls subscribe to `engineStore.getSnapshot().audio`.
 */

import { engineStore } from './store.ts';

const NO_CORS_NOTICE = 'This server does not send CORS headers, so the sketch cannot react to the track.';

/** How long the level meter holds its last value once the input goes silent. */
const LEVEL_HOLD_MS = 300;

export type SampleSink = (samples: Int16Array, timestampMs: number) => void;

export class FastLEDAudioEngine {
  private readonly sink: SampleSink;
  private audioContext: AudioContext | null = null;
  private workletLoaded = false;
  private opGen = 0;
  /** True from when a source is requested until it fails or stop() is called. */
  public inUse = false;
  private workletNode: AudioWorkletNode | null = null;
  private scriptNode: ScriptProcessorNode | null = null;
  private sourceNode: MediaElementAudioSourceNode | MediaStreamAudioSourceNode | null = null;
  /** Who chose the track that is loaded: the sketch (`fl::UIAudio(name, url)`) or the user. */
  sourceOwner: 'sketch' | 'user' | null = null;
  private mediaStream: MediaStream | null = null;
  private audioElement: HTMLAudioElement | null = null;
  private objectUrl: string | null = null;
  private lastLevelEmit = 0;
  private levelResetTimer: ReturnType<typeof setTimeout> | null = null;

  constructor(sink: SampleSink) {
    this.sink = sink;
  }

  private getAudioContext(): AudioContext {
    if (!this.audioContext) {
      const Ctor =
        window.AudioContext ??
        (window as unknown as { webkitAudioContext?: typeof AudioContext }).webkitAudioContext;
      if (!Ctor) {
        throw new Error('Web Audio API is not supported in this browser.');
      }
      this.audioContext = new Ctor();
    }
    return this.audioContext;
  }

  private async ensureAudioContext(): Promise<AudioContext> {
    const ctx = this.getAudioContext();
    if (ctx.state === 'suspended') {
      await ctx.resume();
    }
    return ctx;
  }

  private async attachProcessor(
    ctx: AudioContext,
    source: AudioNode,
    connectToDestination: boolean,
    gen: number,
  ): Promise<void> {
    const handlePacket = (samples: Int16Array, rms: number, timestampMs: number): void => {
      // Packets already queued when the source was stopped still arrive.
      if (gen !== this.opGen) return;
      this.sink(samples, timestampMs);
      const now = performance.now();
      if (now - this.lastLevelEmit >= 80) {
        this.lastLevelEmit = now;
        engineStore.updateAudio({ level: Math.min(1, rms * 3.5) });
        // Both processors send nothing during silence, so no packet will lower
        // the meter again.
        this.clearLevelReset();
        this.levelResetTimer = setTimeout(() => engineStore.updateAudio({ level: 0 }), LEVEL_HOLD_MS);
      }
    };

    // The analysis path carries one channel only, so the source plays directly.
    // The analyser still needs a (silent) route to the speakers to keep running.
    if (connectToDestination) {
      source.connect(ctx.destination);
    }

    if (typeof AudioWorkletNode !== 'undefined' && ctx.audioWorklet) {
      try {
        if (!this.workletLoaded) {
          await ctx.audioWorklet.addModule('./audio_worklet_processor.js');
          this.workletLoaded = true;
        }
        // The node fields belong to whichever source is current now.
        if (gen !== this.opGen) return;
        const worklet = new AudioWorkletNode(ctx, 'fastled-audio-processor');
        worklet.port.onmessage = (event: MessageEvent) => {
          const msg = event.data as {
            type?: string;
            data?: { samples?: Int16Array; rms?: number; timestamp?: number };
          };
          if (msg?.type === 'audioData' && msg.data?.samples) {
            handlePacket(msg.data.samples, msg.data.rms ?? 0, msg.data.timestamp ?? Date.now());
          }
        };
        worklet.port.postMessage({ type: 'init', data: { sampleRate: ctx.sampleRate, bufferSize: 512 } });
        source.connect(worklet);
        const mute = ctx.createGain();
        mute.gain.value = 0;
        worklet.connect(mute).connect(ctx.destination);
        this.workletNode = worklet;
        return;
      } catch {
        // Fall back cleanly to ScriptProcessorNode if AudioWorklet fails to load.
      }
      if (gen !== this.opGen) return;
    }

    const script = ctx.createScriptProcessor(512, 1, 1);
    script.onaudioprocess = (event: AudioProcessingEvent) => {
      const input = event.inputBuffer.getChannelData(0);
      event.outputBuffer.getChannelData(0).fill(0);
      let sum = 0;
      const pcm = new Int16Array(input.length);
      for (let i = 0; i < input.length; i += 1) {
        const s = Math.max(-1, Math.min(1, input[i]));
        sum += s * s;
        pcm[i] = Math.round(s * 32767);
      }
      const rms = Math.sqrt(sum / Math.max(1, input.length));
      if (rms > 0.001) {
        handlePacket(pcm, rms, Math.floor(ctx.currentTime * 1000));
      }
    };
    source.connect(script);
    script.connect(ctx.destination);
    this.scriptNode = script;
  }

  private clearLevelReset(): void {
    if (this.levelResetTimer !== null) {
      clearTimeout(this.levelResetTimer);
      this.levelResetTimer = null;
    }
  }

  private disconnectNodes(): void {
    this.clearLevelReset();
    try {
      this.sourceNode?.disconnect();
    } catch {
      // Ignore already-disconnected errors.
    }
    try {
      this.workletNode?.port.postMessage({ type: 'stop' });
      this.workletNode?.disconnect();
    } catch {
      // Ignore cleanup errors.
    }
    try {
      this.scriptNode?.disconnect();
    } catch {
      // Ignore cleanup errors.
    }
    this.workletNode = null;
    this.scriptNode = null;
  }

  async loadFile(file: File): Promise<void> {
    this.stop();
    const gen = this.opGen;
    this.inUse = true;
    this.sourceOwner = 'user';
    try {
      const ctx = await this.ensureAudioContext();
      if (gen !== this.opGen) return;
      const url = URL.createObjectURL(file);
      this.objectUrl = url;
      await this.playElement(ctx, url, file.name, gen);
    } catch (error) {
      this.reportFileError(error, gen);
    }
  }

  /** Load a track named by the sketch. Runs without a user gesture. */
  async loadUrl(url: string): Promise<void> {
    this.stop();
    const gen = this.opGen;
    this.inUse = true;
    this.sourceOwner = 'sketch';
    console.log(`Auto-loading audio from URL: ${url}`);
    try {
      const target = new URL(url, window.location.href);
      const name = target.pathname.split('/').pop() || url;
      const ctx = this.getAudioContext();
      // Without a user gesture resume() can stay pending until one happens, so
      // do not wait for it: the player must still appear, with a Play button.
      void ctx.resume().catch(() => {});
      await this.playElement(ctx, target.href, name, gen, () => {
        if (target.origin !== window.location.origin) {
          void this.playUrlWithoutCors(target.href, name);
        }
      });
      if (gen === this.opGen) {
        console.log('Audio auto-load from URL complete');
      }
    } catch (error) {
      this.reportFileError(error, gen);
    }
  }

  /**
   * Browsers give WebAudio only silence for media served without CORS headers,
   * so play such a track directly and say why the sketch cannot hear it.
   */
  private async playUrlWithoutCors(url: string, name: string): Promise<void> {
    this.stop();
    const gen = this.opGen;
    this.inUse = true;
    this.sourceOwner = 'sketch'; // Only loadUrl() falls back to this.
    try {
      await this.playElement(null, url, name, gen);
    } catch (error) {
      if (this.audioElement?.error) {
        // On a cross-origin-isolated page (needed for WASM threads) the browser
        // blocks such media outright, with no detail in the media error.
        error = new Error('the track could not be loaded; its server must allow cross-origin use (CORS).');
      }
      this.reportFileError(error, gen);
    }
  }

  private reportFileError(error: unknown, gen: number): void {
    if (gen !== this.opGen) return;
    const blocked = error instanceof DOMException && error.name === 'NotAllowedError';
    this.inUse = blocked;
    const message = error instanceof Error ? error.message : String(error);
    engineStore.updateAudio({
      error: blocked ? 'The browser blocked autoplay. Press Play to start.' : `Audio file failed: ${message}`,
      playing: false,
    });
  }

  /** Play `url`, routed through WebAudio to the sketch when `ctx` is given. */
  private async playElement(
    ctx: AudioContext | null,
    url: string,
    name: string,
    gen: number,
    onLoadError?: () => void,
  ): Promise<void> {
    const audio = new Audio();
    audio.loop = true;
    if (ctx) {
      audio.crossOrigin = 'anonymous';
    }
    audio.src = url;
    audio.className = 'audio-player';
    audio.hidden = true;
    document.body.appendChild(audio);
    this.audioElement = audio;

    // Media events queued before stop() must not reach the next source's state.
    const on = (type: string, handler: () => void): void => {
      audio.addEventListener(type, () => {
        if (gen === this.opGen) handler();
      });
    };
    on('loadedmetadata', () => {
      engineStore.updateAudio({ duration: Number.isFinite(audio.duration) ? audio.duration : 0 });
    });
    on('timeupdate', () => {
      engineStore.updateAudio({ currentTime: audio.currentTime });
    });
    on('play', () => {
      engineStore.updateAudio({ playing: true, error: ctx ? null : NO_CORS_NOTICE });
    });
    on('pause', () => {
      engineStore.updateAudio({ playing: false, level: 0 });
    });

    on('error', () => onLoadError?.());

    if (ctx) {
      const source = ctx.createMediaElementSource(audio);
      this.sourceNode = source;
      await this.attachProcessor(ctx, source, true, gen);
    }
    // stop() already released a superseded element and its object URL.
    if (gen !== this.opGen) return;

    engineStore.updateAudio({
      source: 'file',
      fileName: name,
      playing: false,
      currentTime: 0,
      duration: Number.isFinite(audio.duration) ? audio.duration : 0,
      level: 0,
      error: null,
    });

    await audio.play();
  }

  toggleFilePlayback(): void {
    if (!this.audioElement) {
      return;
    }
    if (this.audioElement.paused) {
      void this.audioContext?.resume().catch(() => {});
      const gen = this.opGen;
      void this.audioElement.play().catch((error) => {
        if (gen !== this.opGen) return;
        const message = error instanceof Error ? error.message : String(error);
        engineStore.updateAudio({ error: `Playback failed: ${message}` });
      });
    } else {
      this.audioElement.pause();
    }
  }

  seekFile(seconds: number): void {
    if (!this.audioElement || !Number.isFinite(seconds)) {
      return;
    }
    this.audioElement.currentTime = Math.max(0, Math.min(this.audioElement.duration || 0, seconds));
    engineStore.updateAudio({ currentTime: this.audioElement.currentTime });
  }

  async startMicrophone(): Promise<void> {
    this.stop();
    const gen = this.opGen;
    this.inUse = true;
    try {
      if (!navigator.mediaDevices || typeof navigator.mediaDevices.getUserMedia !== 'function') {
        throw new Error('Microphone capture requires navigator.mediaDevices.getUserMedia.');
      }
      const ctx = await this.ensureAudioContext();
      if (gen !== this.opGen) return;
      const stream = await navigator.mediaDevices.getUserMedia({
        audio: {
          echoCancellation: false,
          noiseSuppression: false,
          autoGainControl: false,
        },
      });
      if (gen !== this.opGen) {
        for (const track of stream.getTracks()) {
          track.stop();
        }
        return;
      }
      this.mediaStream = stream;
      const source = ctx.createMediaStreamSource(stream);
      this.sourceNode = source;
      await this.attachProcessor(ctx, source, false, gen);
      // stop() already released a superseded stream.
      if (gen !== this.opGen) return;

      engineStore.updateAudio({
        source: 'mic',
        fileName: 'Live Microphone',
        playing: true,
        currentTime: 0,
        duration: 0,
        level: 0,
        error: null,
      });
    } catch (error) {
      if (gen !== this.opGen) return;
      const message = error instanceof Error ? error.message : String(error);
      // Release any track granted before the failure so the device goes inactive.
      this.stop();
      engineStore.updateAudio({
        error: `Microphone unavailable: ${message}`,
      });
    }
  }

  stop(): void {
    this.opGen += 1;
    this.inUse = false;
    this.sourceOwner = null;
    this.disconnectNodes();
    if (this.audioElement) {
      this.audioElement.pause();
      this.audioElement.src = '';
      this.audioElement.remove();
      this.audioElement = null;
    }
    if (this.objectUrl) {
      URL.revokeObjectURL(this.objectUrl);
      this.objectUrl = null;
    }
    if (this.mediaStream) {
      for (const track of this.mediaStream.getTracks()) {
        track.stop();
      }
      this.mediaStream = null;
    }
    this.sourceNode = null;
    engineStore.updateAudio({
      source: 'none',
      playing: false,
      fileName: null,
      currentTime: 0,
      duration: 0,
      level: 0,
      error: null,
    });
  }

  dispose(): void {
    this.stop();
    this.workletLoaded = false;
    if (this.audioContext) {
      void this.audioContext.close().catch(() => {});
      this.audioContext = null;
    }
  }
}
