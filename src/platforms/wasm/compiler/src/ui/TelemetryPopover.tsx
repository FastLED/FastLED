import { useEffect, useLayoutEffect, useRef, useState, useSyncExternalStore } from 'react';
import { fastledRuntime } from '../engine/runtime.ts';
import { engineStore } from '../engine/store.ts';
import { TELEMETRY_SAMPLES, drawSparkline, formatCurrent } from '../engine/telemetry.ts';
import type { EngineState } from '../engine/types.ts';
import { countRender } from './renderCount.ts';

const SPARK_WIDTH = 264;
const SPARK_HEIGHT = 56;

/**
 * The last 60 telemetry samples as two lines. Drawn straight onto the canvas
 * from an animation-frame loop that runs only while the popover is open; a
 * new sample never re-renders React.
 */
function Sparkline() {
  const canvasRef = useRef<HTMLCanvasElement | null>(null);

  useEffect(() => {
    const canvas = canvasRef.current;
    const ctx = canvas?.getContext('2d');
    if (!canvas || !ctx) {
      return undefined;
    }
    const fps = new Float32Array(TELEMETRY_SAMPLES);
    const frameMs = new Float32Array(TELEMETRY_SAMPLES);
    const history = fastledRuntime.telemetry;
    let drawnVersion = -1;
    let drawnRatio = 0;
    let raf = 0;

    const draw = (): void => {
      raf = window.requestAnimationFrame(draw);
      const ratio = window.devicePixelRatio || 1;
      if (history.version === drawnVersion && ratio === drawnRatio) {
        return;
      }
      drawnVersion = history.version;
      if (ratio !== drawnRatio) {
        drawnRatio = ratio;
        canvas.width = Math.round(SPARK_WIDTH * ratio);
        canvas.height = Math.round(SPARK_HEIGHT * ratio);
      }
      const style = getComputedStyle(canvas);
      ctx.setTransform(ratio, 0, 0, ratio, 0, 0);
      drawSparkline(ctx, SPARK_WIDTH, SPARK_HEIGHT, [
        {
          values: frameMs,
          count: history.read('frameMs', frameMs),
          color: style.getPropertyValue('--fl-spark-ms').trim() || '#f59e0b',
        },
        {
          values: fps,
          count: history.read('fps', fps),
          color: style.getPropertyValue('--fl-accent').trim() || '#38bdf8',
        },
      ]);
      canvas.dataset.samples = String(history.length);
      canvas.dataset.version = String(history.version);
    };
    raf = window.requestAnimationFrame(draw);
    return () => window.cancelAnimationFrame(raf);
  }, []);

  return (
    <canvas
      ref={canvasRef}
      className="fl-telemetry-spark"
      style={{ width: SPARK_WIDTH, height: SPARK_HEIGHT }}
      role="img"
      aria-label="Frame rate and frame time over the last 30 seconds"
    />
  );
}

function Metric({ label, value, hint }: { label: string; value: string; hint: string }) {
  return (
    <div className="fl-telemetry-metric" title={hint}>
      <dt>{label}</dt>
      <dd>{value}</dd>
    </div>
  );
}

const ms = (value: number): string => `${value.toFixed(value >= 10 ? 1 : 2)} ms`;

/** The numbers; re-renders twice a second with the telemetry report, and only while open. */
function Metrics() {
  const perf = useSyncExternalStore(engineStore.subscribePerf, engineStore.getPerf);
  countRender('TelemetryMetrics');
  return (
    <>
      <div className="fl-telemetry-legend">
        <span className="fps">{perf.fps.toFixed(0)} fps</span>
        <span className="ms">{perf.frameTimeMs.toFixed(1)} ms / frame</span>
      </div>
      <dl className="fl-telemetry-metrics">
        <Metric label="WASM loop()" value={ms(perf.loopMs)} hint="Average time in the sketch's loop(), per frame" />
        <Metric label="WebGL render" value={ms(perf.renderMs)} hint="Average time drawing a frame" />
        <Metric
          label="Main thread / transfer"
          value={ms(perf.transferMs)}
          hint="Reading the frame out of the sketch, plus how long the worker's report waited for the main thread"
        />
        <Metric
          label="Dropped frames"
          value={String(perf.droppedFrames)}
          hint="loop() ticks the target frame rate called for that were skipped because a frame ran long"
        />
      </dl>
    </>
  );
}

function Badges({ state }: { state: EngineState }) {
  const perf = useSyncExternalStore(engineStore.subscribePerf, engineStore.getPerf);
  const leds = state.strips.reduce((n, strip) => n + strip.numLeds, 0);
  return (
    <ul className="fl-telemetry-badges" aria-label="Environment">
      <li data-badge="mode">{state.renderOnMainThread ? 'Main-Thread Fallback' : 'OffscreenCanvas Worker'}</li>
      <li data-badge="webgl" className={state.capabilities.webgl2 ? '' : 'off'}>
        {state.capabilities.webgl2 ? 'WebGL2' : 'No WebGL2'}
      </li>
      <li data-badge="renderer">{state.gfxMode === 'tile' ? 'Tile' : 'Bloom'}</li>
      <li data-badge="leds">{leds === 1 ? '1 LED' : `${leds} LEDs`}</li>
      <li
        data-badge="current"
        title="Estimate for 5 V LEDs: 20 mA per colour channel at full brightness, scaled by this frame's values. An upper estimate, not a measurement."
      >
        ≈ {formatCurrent(perf.currentMilliamps)} at 5 V
      </li>
    </ul>
  );
}

interface PopoverProps {
  state: EngineState;
  anchor: HTMLElement;
  onClose: (returnFocus: boolean) => void;
}

function Popover({ state, anchor, onClose }: PopoverProps) {
  const ref = useRef<HTMLDivElement | null>(null);
  const [position, setPosition] = useState<{ top: number; left: number; maxHeight: number } | null>(null);

  // Fixed to the viewport under the pill, and kept inside the window.
  useLayoutEffect(() => {
    const place = (): void => {
      const el = ref.current;
      if (!el) {
        return;
      }
      const pill = anchor.getBoundingClientRect();
      if (pill.width === 0) {
        // The pill is hidden at phone width; with nothing to hang from, close.
        onClose(false);
        return;
      }
      const margin = 8;
      const width = el.offsetWidth;
      const left = Math.max(margin, Math.min(pill.left, window.innerWidth - width - margin));
      const top = pill.bottom + 6;
      setPosition({ top, left, maxHeight: Math.max(80, window.innerHeight - top - margin) });
    };
    place();
    window.addEventListener('resize', place);
    return () => window.removeEventListener('resize', place);
  }, [anchor, onClose]);

  useEffect(() => {
    const isInside = (node: EventTarget | null): boolean =>
      node instanceof Node && (ref.current?.contains(node) === true || anchor.contains(node));
    const onKeyDown = (event: KeyboardEvent): void => {
      if (event.key !== 'Escape') {
        return;
      }
      // Escape is this popover's only while nothing else has the focus: an
      // editor or the terminal that does keeps its own Escape.
      const active = document.activeElement;
      if (active === null || active === document.body || isInside(active)) {
        event.stopPropagation();
        onClose(true);
      }
    };
    // A click or a keyboard move to anything else closes it; that control still gets the event.
    const onOutside = (event: Event): void => {
      if (!isInside(event.target)) {
        onClose(false);
      }
    };
    document.addEventListener('keydown', onKeyDown, true);
    document.addEventListener('pointerdown', onOutside, true);
    document.addEventListener('focusin', onOutside, true);
    return () => {
      document.removeEventListener('keydown', onKeyDown, true);
      document.removeEventListener('pointerdown', onOutside, true);
      document.removeEventListener('focusin', onOutside, true);
    };
  }, [anchor, onClose]);

  return (
    <div
      ref={ref}
      id="fl-telemetry-popover"
      className="fl-telemetry-popover"
      role="dialog"
      aria-label="Performance telemetry"
      style={position ?? { visibility: 'hidden' }}
    >
      <Sparkline />
      <Metrics />
      <Badges state={state} />
    </div>
  );
}

/**
 * The toolbar's `fps | ms` pill. Click it for the telemetry popover.
 *
 * Telemetry arrives twice a second; only the pill, and the popover while it
 * is open, re-render for it.
 */
export function PerfPill({ state }: { state: EngineState }) {
  const perf = useSyncExternalStore(engineStore.subscribePerf, engineStore.getPerf);
  const [open, setOpen] = useState(false);
  const buttonRef = useRef<HTMLButtonElement | null>(null);
  const closeRef = useRef((returnFocus: boolean): void => {
    setOpen(false);
    if (returnFocus) {
      buttonRef.current?.focus();
    }
  });

  return (
    <>
      <button
        ref={buttonRef}
        type="button"
        className={`fl-perf-pill${open ? ' open' : ''}`}
        aria-label="Performance telemetry"
        aria-haspopup="dialog"
        aria-expanded={open}
        aria-controls={open ? 'fl-telemetry-popover' : undefined}
        title="Show frame timing and environment details"
        onClick={() => setOpen((was) => !was)}
      >
        <span>{perf.fps.toFixed(0)} fps</span>
        <span aria-hidden="true">|</span>
        <span>{perf.frameTimeMs.toFixed(1)} ms</span>
      </button>
      {open && buttonRef.current && <Popover state={state} anchor={buttonRef.current} onClose={closeRef.current} />}
    </>
  );
}
