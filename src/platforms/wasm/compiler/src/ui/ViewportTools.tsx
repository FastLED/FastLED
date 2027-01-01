/**
 * The canvas viewport's debugging aids: pan and zoom, the pixel inspector,
 * the ScreenMap overlay and the backdrop switcher.
 *
 * Pan and zoom are a CSS transform on a wrapper around the canvas. The
 * canvas's own size is never touched, and with the default view no transform
 * is set at all.
 */

import { memo, useEffect, useRef, useState, useSyncExternalStore, type RefObject } from 'react';
import {
  IDENTITY_VIEW,
  clampView,
  containRect,
  findNearestLed,
  locateLed,
  rgbToHex,
  zoomAbout,
  type LedLayout,
  type Rgb,
} from '../engine/ledLayout.ts';
import { fastledRuntime } from '../engine/runtime.ts';
import { BACKDROPS, engineStore } from '../engine/store.ts';
import type { Backdrop, StripInfo, ViewportState } from '../engine/types.ts';

export function useViewport(): ViewportState {
  return useSyncExternalStore(engineStore.subscribeViewport, engineStore.getViewport);
}

export function resetViewportZoom(): void {
  engineStore.setViewport(IDENTITY_VIEW);
}

/** The CSS transform for a view, or undefined for the default view. */
export function viewTransformStyle(view: ViewportState): string | undefined {
  if (view.zoom === 1 && view.panX === 0 && view.panY === 0) {
    return undefined;
  }
  return `translate(${view.panX}px, ${view.panY}px) scale(${view.zoom})`;
}

/** Parts of the frame that keep the wheel and pointer for themselves. */
const FRAME_CHROME = '.fl-canvas-hud, .fl-log-hud, .fl-canvas-overlay, .fl-build-error';
const WHEEL_ZOOM_RATE = 0.0015;
const PINCH_ZOOM_RATE = 0.01;
const WHEEL_LINE_PX = 16;
const DRAG_THRESHOLD_PX = 4;

/** When the last pan drag ended, so the click that ends it is not taken for a pick. */
let lastDragEndedAt = Number.NEGATIVE_INFINITY;

function overChrome(target: EventTarget | null): boolean {
  return target instanceof Element && target.closest(FRAME_CHROME) !== null;
}

/**
 * Wheel zooms about the cursor, dragging pans a zoomed-in view, and a
 * double-click goes back to 100%.
 */
export function useViewportGestures(frameRef: RefObject<HTMLDivElement | null>): void {
  useEffect(() => {
    const frame = frameRef.current;
    if (!frame) {
      return undefined;
    }
    let drag: { id: number; x: number; y: number; panX: number; panY: number; moved: boolean } | null = null;

    const onWheel = (event: WheelEvent): void => {
      if (overChrome(event.target)) {
        return; // The log overlay scrolls with the wheel.
      }
      // Pan is measured inside the frame's border, like the layer it moves.
      const rect = frame.getBoundingClientRect();
      const delta = event.deltaMode === WheelEvent.DOM_DELTA_LINE ? event.deltaY * WHEEL_LINE_PX : event.deltaY;
      const factor = Math.exp(-delta * (event.ctrlKey ? PINCH_ZOOM_RATE : WHEEL_ZOOM_RATE));
      const view = engineStore.getViewport();
      const next = zoomAbout(
        view,
        factor,
        event.clientX - rect.left - frame.clientLeft,
        event.clientY - rect.top - frame.clientTop,
        frame.clientWidth,
        frame.clientHeight,
      );
      if (next.zoom === view.zoom) {
        return; // At a zoom limit the wheel scrolls the page as usual.
      }
      event.preventDefault();
      engineStore.setViewport(next);
    };

    const onPointerDown = (event: PointerEvent): void => {
      const view = engineStore.getViewport();
      if (event.button !== 0 || view.zoom <= 1 || overChrome(event.target)) {
        return;
      }
      drag = { id: event.pointerId, x: event.clientX, y: event.clientY, panX: view.panX, panY: view.panY, moved: false };
      frame.setPointerCapture(event.pointerId);
    };

    const onPointerMove = (event: PointerEvent): void => {
      if (!drag || event.pointerId !== drag.id) {
        return;
      }
      const dx = event.clientX - drag.x;
      const dy = event.clientY - drag.y;
      if (!drag.moved && Math.hypot(dx, dy) < DRAG_THRESHOLD_PX) {
        return;
      }
      drag.moved = true;
      frame.dataset.panning = 'true';
      const view = engineStore.getViewport();
      engineStore.setViewport(
        clampView({ zoom: view.zoom, panX: drag.panX + dx, panY: drag.panY + dy }, frame.clientWidth, frame.clientHeight),
      );
    };

    const endDrag = (event: PointerEvent): void => {
      if (!drag || event.pointerId !== drag.id) {
        return;
      }
      if (drag.moved) {
        lastDragEndedAt = performance.now();
      }
      drag = null;
      delete frame.dataset.panning;
      if (frame.hasPointerCapture(event.pointerId)) {
        frame.releasePointerCapture(event.pointerId);
      }
    };

    const onDoubleClick = (event: MouseEvent): void => {
      if (!overChrome(event.target)) {
        resetViewportZoom();
      }
    };

    // A frame that changes size (window resize, fullscreen) re-fits the view.
    const observer = new ResizeObserver(() => {
      const view = engineStore.getViewport();
      engineStore.setViewport(clampView(view, frame.clientWidth, frame.clientHeight));
    });
    observer.observe(frame);

    frame.addEventListener('wheel', onWheel, { passive: false });
    frame.addEventListener('pointerdown', onPointerDown);
    frame.addEventListener('pointermove', onPointerMove);
    frame.addEventListener('pointerup', endDrag);
    frame.addEventListener('pointercancel', endDrag);
    frame.addEventListener('dblclick', onDoubleClick);
    return () => {
      observer.disconnect();
      frame.removeEventListener('wheel', onWheel);
      frame.removeEventListener('pointerdown', onPointerDown);
      frame.removeEventListener('pointermove', onPointerMove);
      frame.removeEventListener('pointerup', endDrag);
      frame.removeEventListener('pointercancel', endDrag);
      frame.removeEventListener('dblclick', onDoubleClick);
    };
  }, [frameRef]);
}

const LAYOUT_REFRESH_MS = 2000;
const LAYOUT_RETRY_MS = 300;

function sameFloats(a: Float32Array, b: Float32Array): boolean {
  if (a.length !== b.length) {
    return false;
  }
  for (let i = 0; i < a.length; i += 1) {
    if (a[i] !== b[i]) {
      return false;
    }
  }
  return true;
}

function sameLayout(a: LedLayout | null, b: LedLayout | null): boolean {
  if (!a || !b) {
    return a === b;
  }
  return (
    a.aspect === b.aspect &&
    a.strips.length === b.strips.length &&
    a.strips.every((s, i) => s.id === b.strips[i].id && s.count === b.strips[i].count) &&
    sameFloats(a.u, b.u) &&
    sameFloats(a.v, b.v) &&
    sameFloats(a.x, b.x) &&
    sameFloats(a.y, b.y)
  );
}

/**
 * Where the renderer draws each LED. Fetched only while `active`, and
 * checked again now and then because a sketch can change its ScreenMap.
 * `scene` names the sketch run and renderer; a new value drops the old layout.
 */
export function useLedLayout(active: boolean, scene: string): LedLayout | null {
  const [layout, setLayout] = useState<LedLayout | null>(null);
  useEffect(() => {
    if (!active) {
      setLayout(null);
      return undefined;
    }
    let cancelled = false;
    let timer: ReturnType<typeof setTimeout> | null = null;
    const refresh = (): void => {
      // A renderer that cannot report a layout right now is asked again.
      void fastledRuntime
        .getLedLayout()
        .catch(() => null)
        .then((next) => {
          if (cancelled) {
            return;
          }
          setLayout((prev) => (sameLayout(prev, next) ? prev : next));
          timer = setTimeout(refresh, next ? LAYOUT_REFRESH_MS : LAYOUT_RETRY_MS);
        });
    };
    setLayout(null);
    refresh();
    return () => {
      cancelled = true;
      if (timer !== null) {
        clearTimeout(timer);
      }
    };
  }, [active, scene]);
  return layout;
}

function formatCoord(value: number): string {
  return String(Number(value.toFixed(2)));
}

const STRIP_COLORS = ['#38bdf8', '#f472b6', '#a3e635', '#fbbf24', '#c084fc', '#fb7185', '#2dd4bf', '#f97316'];
const OVERLAY_HEIGHT = 1000;
const OVERLAY_MAX_PATH_POINTS = 4000;
const OVERLAY_LABELS_PER_STRIP = 16;

/**
 * Strip wiring paths, LED indices and the ScreenMap coordinate range, drawn
 * over the canvas. It sits inside the zoomed layer, so it zooms with the LEDs.
 */
export const ScreenMapOverlay = memo(function ScreenMapOverlay({ layout }: { layout: LedLayout }) {
  const width = OVERLAY_HEIGHT * layout.aspect;
  const px = (flat: number): number => layout.u[flat] * width;
  const py = (flat: number): number => layout.v[flat] * OVERLAY_HEIGHT;
  const total = layout.u.length;

  let left = 0;
  let right = 0;
  let top = 0;
  let bottom = 0;
  for (let i = 1; i < total; i += 1) {
    if (layout.u[i] < layout.u[left]) left = i;
    if (layout.u[i] > layout.u[right]) right = i;
    if (layout.v[i] < layout.v[top]) top = i;
    if (layout.v[i] > layout.v[bottom]) bottom = i;
  }
  const pad = 14;
  const box = {
    x: px(left) - pad,
    y: py(top) - pad,
    width: px(right) - px(left) + 2 * pad,
    height: py(bottom) - py(top) + 2 * pad,
  };

  return (
    <svg
      className="fl-map-overlay"
      role="img"
      aria-label={`ScreenMap overlay: ${total} LEDs on ${layout.strips.length} strips`}
      data-leds={total}
      viewBox={`0 0 ${width} ${OVERLAY_HEIGHT}`}
      preserveAspectRatio="xMidYMid meet"
    >
      <rect className="fl-map-bounds" x={box.x} y={box.y} width={box.width} height={box.height} />
      <text className="fl-map-axis" x={box.x} y={box.y + box.height + 26}>
        x {formatCoord(layout.x[left])}
      </text>
      <text className="fl-map-axis" x={box.x + box.width} y={box.y + box.height + 26} textAnchor="end">
        x {formatCoord(layout.x[right])}
      </text>
      <text className="fl-map-axis" x={box.x - 8} y={box.y + 18} textAnchor="end">
        y {formatCoord(layout.y[top])}
      </text>
      <text className="fl-map-axis" x={box.x - 8} y={box.y + box.height} textAnchor="end">
        y {formatCoord(layout.y[bottom])}
      </text>

      {layout.strips.map((strip, stripIndex) => {
        if (strip.count === 0) {
          return null;
        }
        const color = STRIP_COLORS[stripIndex % STRIP_COLORS.length];
        const pathStep = Math.max(1, Math.ceil(strip.count / OVERLAY_MAX_PATH_POINTS));
        const points: string[] = [];
        for (let i = 0; i < strip.count; i += pathStep) {
          points.push(`${px(strip.offset + i).toFixed(1)},${py(strip.offset + i).toFixed(1)}`);
        }
        const labelStep = Math.max(1, Math.ceil(strip.count / OVERLAY_LABELS_PER_STRIP));
        const labels: number[] = [];
        for (let i = 0; i < strip.count; i += labelStep) {
          labels.push(i);
        }
        if (labels[labels.length - 1] !== strip.count - 1) {
          labels.push(strip.count - 1);
        }
        return (
          <g key={strip.id} data-strip={strip.id} style={{ color }}>
            <polyline className="fl-map-path" points={points.join(' ')} />
            {labels.map((i) => (
              <g key={i}>
                <circle className="fl-map-dot" cx={px(strip.offset + i)} cy={py(strip.offset + i)} r={4} />
                <text className="fl-map-index" x={px(strip.offset + i) + 7} y={py(strip.offset + i) - 7}>
                  {i}
                </text>
              </g>
            ))}
            <text className="fl-map-strip" x={px(strip.offset)} y={py(strip.offset) + 30}>
              Strip #{strip.id}
            </text>
          </g>
        );
      })}
    </svg>
  );
});

/** How close, in CSS pixels, the pointer must be to an LED to pick it. */
const PICK_RADIUS_PX = 28;
const COLOR_REFRESH_MS = 150;
const CHIP_OFFSET_PX = 14;

interface PixelHit {
  flat: number;
  /** The pointer and the frame's size; the chip opens toward the roomier side. */
  pointerX: number;
  pointerY: number;
  frameWidth: number;
  frameHeight: number;
  /** The picked LED's position, relative to the frame. */
  ledLeft: number;
  ledTop: number;
}

/**
 * Hover an LED to read which strip and index it is and what colour the
 * sketch last gave it; click to copy the colour. Mounted only while the
 * inspector is on, so nothing here runs otherwise.
 */
export function PixelInspector({
  layout,
  frameRef,
  canvasRef,
}: {
  layout: LedLayout | null;
  frameRef: RefObject<HTMLDivElement | null>;
  canvasRef: RefObject<HTMLCanvasElement | null>;
}) {
  const [hit, setHit] = useState<PixelHit | null>(null);
  const [rgb, setRgb] = useState<Rgb | null>(null);
  const rgbRef = useRef<Rgb | null>(null);
  rgbRef.current = rgb;
  // Kept across layout changes, so a pointer already resting on an LED is
  // picked up as soon as the layout arrives.
  const pointerRef = useRef<{ x: number; y: number } | null>(null);
  const picked = hit && layout ? locateLed(layout, hit.flat) : null;
  const stripId = picked?.stripId;
  const ledIndex = picked?.index;

  useEffect(() => {
    fastledRuntime.setPixelProbe(true);
    return () => fastledRuntime.setPixelProbe(false);
  }, []);

  useEffect(() => {
    const frame = frameRef.current;
    if (!frame) {
      return undefined;
    }
    let raf: number | null = null;

    const pick = (): void => {
      raf = null;
      const pointer = pointerRef.current;
      const canvas = canvasRef.current;
      // The pointer is tracked before the layout arrives, so an LED it is
      // already resting on is picked as soon as there is a layout.
      if (!pointer || !canvas || !layout) {
        setHit(null);
        return;
      }
      // The canvas's box already includes the pan and zoom transform.
      const content = containRect(canvas.getBoundingClientRect(), layout.aspect);
      const u = (pointer.x - content.left) / content.width;
      const v = (pointer.y - content.top) / content.height;
      const flat = findNearestLed(layout, u, v, PICK_RADIUS_PX / content.height);
      if (flat < 0) {
        setHit(null);
        return;
      }
      const box = frame.getBoundingClientRect();
      const next: PixelHit = {
        flat,
        pointerX: pointer.x - box.left,
        pointerY: pointer.y - box.top,
        frameWidth: box.width,
        frameHeight: box.height,
        ledLeft: content.left + layout.u[flat] * content.width - box.left,
        ledTop: content.top + layout.v[flat] * content.height - box.top,
      };
      setHit(next);
    };

    const onMove = (event: PointerEvent): void => {
      pointerRef.current = overChrome(event.target) ? null : { x: event.clientX, y: event.clientY };
      if (raf === null) {
        raf = requestAnimationFrame(pick);
      }
    };
    const onLeave = (): void => {
      pointerRef.current = null;
      setHit(null);
    };
    const onClick = (event: MouseEvent): void => {
      const color = rgbRef.current;
      if (!color || overChrome(event.target) || performance.now() - lastDragEndedAt < 80) {
        return;
      }
      const hex = rgbToHex(color);
      const clipboard = navigator.clipboard;
      if (!clipboard) {
        engineStore.showToast('Clipboard unavailable');
        return;
      }
      void clipboard.writeText(hex).then(
        () => engineStore.showToast(`Copied ${hex}`),
        () => engineStore.showToast('Clipboard unavailable'),
      );
    };

    // A zoom, pan or resize moves the LEDs under a pointer that stays still.
    const repick = (): void => {
      if (raf === null) {
        raf = requestAnimationFrame(pick);
      }
    };
    const unsubscribe = engineStore.subscribeViewport(repick);
    const observer = new ResizeObserver(repick);
    observer.observe(frame);

    frame.addEventListener('pointermove', onMove);
    frame.addEventListener('pointerleave', onLeave);
    frame.addEventListener('click', onClick);
    repick();
    return () => {
      unsubscribe();
      observer.disconnect();
      if (raf !== null) {
        cancelAnimationFrame(raf);
      }
      frame.removeEventListener('pointermove', onMove);
      frame.removeEventListener('pointerleave', onLeave);
      frame.removeEventListener('click', onClick);
    };
  }, [frameRef, canvasRef, layout]);

  // The colour follows the sketch for as long as the LED stays picked.
  useEffect(() => {
    setRgb(null);
    if (stripId === undefined || ledIndex === undefined) {
      return undefined;
    }
    let cancelled = false;
    const read = (): void => {
      void fastledRuntime.readPixel(stripId, ledIndex).then((next) => {
        if (cancelled) {
          return;
        }
        // Null when the frame no longer has this LED: its last colour is not its colour now.
        setRgb((prev) =>
          prev && next && prev[0] === next[0] && prev[1] === next[1] && prev[2] === next[2] ? prev : next,
        );
      });
    };
    read();
    const timer = setInterval(read, COLOR_REFRESH_MS);
    return () => {
      cancelled = true;
      clearInterval(timer);
    };
  }, [stripId, ledIndex]);

  if (!hit || !layout || stripId === undefined || ledIndex === undefined) {
    return null;
  }
  const hex = rgb ? rgbToHex(rgb) : null;
  const openLeft = hit.pointerX > hit.frameWidth / 2;
  const openUp = hit.pointerY > hit.frameHeight / 2;
  const chipStyle = {
    ...(openLeft
      ? { right: hit.frameWidth - hit.pointerX + CHIP_OFFSET_PX }
      : { left: hit.pointerX + CHIP_OFFSET_PX }),
    ...(openUp
      ? { bottom: hit.frameHeight - hit.pointerY + CHIP_OFFSET_PX }
      : { top: hit.pointerY + CHIP_OFFSET_PX }),
    maxWidth: Math.max(120, (openLeft ? hit.pointerX : hit.frameWidth - hit.pointerX) - CHIP_OFFSET_PX - 4),
  };
  return (
    <>
      <div className="fl-pixel-marker" style={{ left: hit.ledLeft, top: hit.ledTop }} aria-hidden="true" />
      <div
        className="fl-pixel-chip"
        role="status"
        data-strip={stripId}
        data-led={ledIndex}
        data-hex={hex ?? ''}
        style={chipStyle}
      >
        <span className="fl-pixel-swatch" style={{ background: hex ?? 'transparent' }} />
        <span>
          Strip #{stripId} · LED {ledIndex} · ({formatCoord(layout.x[hit.flat])}, {formatCoord(layout.y[hit.flat])})
          {rgb && hex ? ` · rgb(${rgb[0]}, ${rgb[1]}, ${rgb[2]}) ${hex}` : ' · …'}
        </span>
      </div>
    </>
  );
}

/** `N LEDs · M strips`, from what the sketch has registered. */
export function LedBadge({ strips }: { strips: StripInfo[] }) {
  if (strips.length === 0) {
    return null;
  }
  const leds = strips.reduce((sum, strip) => sum + strip.numLeds, 0);
  return (
    <div className="fl-led-badge">
      {leds} {leds === 1 ? 'LED' : 'LEDs'} · {strips.length} {strips.length === 1 ? 'strip' : 'strips'}
    </div>
  );
}

/** Zoom readout, inspector and overlay toggles, and the backdrop picker. */
export function ViewportControls({ view }: { view: ViewportState }) {
  const percent = `${Math.round(view.zoom * 100)}%`;
  return (
    <>
      <button
        type="button"
        className="fl-hud-btn fl-zoom-readout"
        aria-label={`Zoom ${percent}. Reset zoom`}
        title="Reset zoom (0 or double-click). Scroll to zoom, drag to pan."
        onClick={resetViewportZoom}
      >
        {percent}
      </button>
      <button
        type="button"
        className="fl-hud-btn"
        aria-label="Pixel inspector"
        aria-pressed={view.inspector}
        title="Pixel inspector: hover an LED to read it, click to copy its colour (I)"
        onClick={() => engineStore.setViewport({ inspector: !view.inspector })}
      >
        <svg
          width="16"
          height="16"
          viewBox="0 0 24 24"
          fill="none"
          stroke="currentColor"
          strokeWidth="2"
          strokeLinecap="round"
          strokeLinejoin="round"
          aria-hidden="true"
        >
          <path d="m2 22 1-1h3l9-9" />
          <path d="M3 21v-3l9-9" />
          <path d="m15 6 3.4-3.4a2.1 2.1 0 1 1 3 3L18 9l.4.4a2.1 2.1 0 1 1-3 3l-3.8-3.8a2.1 2.1 0 1 1 3-3z" />
        </svg>
      </button>
      <button
        type="button"
        className="fl-hud-btn"
        aria-label="ScreenMap overlay"
        aria-pressed={view.overlay}
        title="ScreenMap overlay: strip paths, LED indices and coordinates (M)"
        onClick={() => engineStore.setViewport({ overlay: !view.overlay })}
      >
        <svg
          width="16"
          height="16"
          viewBox="0 0 24 24"
          fill="none"
          stroke="currentColor"
          strokeWidth="2"
          strokeLinecap="round"
          strokeLinejoin="round"
          aria-hidden="true"
        >
          <path d="M3 3v18h18" />
          <path d="m7 15 4-5 4 3 5-7" />
        </svg>
      </button>
      <select
        className="fl-hud-select"
        aria-label="Backdrop"
        title="Backdrop behind the LEDs"
        value={view.backdrop}
        onChange={(e) => engineStore.setViewport({ backdrop: e.target.value as Backdrop })}
      >
        {BACKDROPS.map((b) => (
          <option key={b.id} value={b.id}>
            {b.label}
          </option>
        ))}
      </select>
    </>
  );
}
