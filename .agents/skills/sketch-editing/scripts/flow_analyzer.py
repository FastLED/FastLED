#!/usr/bin/env python3
"""Host Perceptual Flow, Wire-Shimmer & Single-Frame Impulse Analyzer.

Scores rendered RGB frame dumps against the FastLED serene-flowing comfort band
for architectural LED strips (default 60 LEDs/m):

  - FPS       >= 50 FPS (target-MCU measured frame rate)
  - dL/dt p50  1 .. 14 %/s   (p95 <= 45 %/s)
  - dC/dt p50  2 .. 18 %/s
  - RevHz      0.02 .. 0.45 Hz
  - v_phys     1.5 .. 9.0 in/s
  - WJmp99    <= 2.5 %/frame (catches wire shimmer & low-FPS stutter)
  - MaxStep1f <= 15 LSB/frame (catches localized <1% white flashes missed by p99)
  - MeanL     >= 15 %         (avoids crushed-dark low-end WS2812 regimes)

Binary dump format (little-endian):
  header:  <III  (n_modes, n_frames, n_leds)
  per mode:
    <II          (name_len, fps_x10)
    bytes        (name_len UTF-8 bytes)
    n_frames * [
      n_leds * 3 bytes  (smooth pre-dither RGB)
      n_leds * 3 bytes  (quantized wire RGB)
    ]
"""

from __future__ import annotations

import argparse
import math
import struct
from dataclasses import dataclass
from pathlib import Path


@dataclass(frozen=True)
class FlowConfig:
    """Physical strip geometry and perceptual comfort thresholds."""

    leds_per_meter: float = 60.0
    visible_leds: int | None = None
    min_fps: float = 50.0
    max_wjmp99_pct: float = 2.5
    max_rev_hz: float = 0.45
    max_dl_p50_pct: float = 14.0
    max_dl_p95_pct: float = 45.0
    max_dc_p50_pct: float = 18.0
    max_v_ips: float = 9.0
    min_mean_l_pct: float = 15.0
    max_1frame_ch_step_limit: int | None = 15

    def __post_init__(self) -> None:
        if not math.isfinite(self.leds_per_meter) or self.leds_per_meter <= 0.0:
            raise ValueError("leds_per_meter must be finite and positive")
        if self.visible_leds is not None and self.visible_leds <= 0:
            raise ValueError("visible_leds must be positive")
        if not math.isfinite(self.min_fps) or self.min_fps < 0.0:
            raise ValueError("min_fps must be finite and non-negative")
        if (
            self.max_1frame_ch_step_limit is not None
            and self.max_1frame_ch_step_limit < 0
        ):
            raise ValueError("max_1frame_ch_step_limit must be non-negative")

    @property
    def inches_per_led(self) -> float:
        return 1000.0 / self.leds_per_meter / 25.4


@dataclass(frozen=True)
class FlowMetrics:
    """Computed perceptual flow, wire smoothness, and peak-impulse metrics."""

    fps: float
    dl_p50: float
    dl_p95: float
    dc_p50: float
    wjmp99: float
    max_step_1f: int
    rev_hz: float
    v_ips: float
    mean_l: float
    verdict: str


def _percentile(sorted_vals: list[float], p: float) -> float:
    if not sorted_vals:
        return 0.0
    idx = min(len(sorted_vals) - 1, int(len(sorted_vals) * p))
    return sorted_vals[idx]


def _compute_max_1frame_ch_step(frames: list[bytes], n_vis: int) -> int:
    """Return peak single-frame per-channel delta (0..255) across all visible LEDs."""
    max_step = 0
    limit = n_vis * 3
    for t in range(1, len(frames)):
        prev = frames[t - 1]
        curr = frames[t]
        for k in range(limit):
            diff = curr[k] - prev[k]
            if diff < 0:
                diff = -diff
            if diff > max_step:
                max_step = diff
    return max_step


def analyze_pair(
    smooth_frames: list[bytes],
    wire_frames: list[bytes],
    n_leds: int,
    fps: float,
    config: FlowConfig | None = None,
) -> FlowMetrics:
    """Score a mode from paired (smooth pre-dither, quantized wire) RGB frames."""
    cfg = config if config is not None else FlowConfig()
    if not math.isfinite(fps) or fps <= 0.0:
        raise ValueError("fps must be finite and positive")
    if n_leds <= 0:
        raise ValueError("n_leds must be positive")
    if len(smooth_frames) < 2 or len(smooth_frames) != len(wire_frames):
        raise ValueError(
            "smooth_frames and wire_frames must have at least 2 frames and equal length"
        )

    n_vis = n_leds if cfg.visible_leds is None else min(cfg.visible_leds, n_leds)
    n_frames = len(smooth_frames)
    min_bytes = n_vis * 3
    for frame in smooth_frames:
        if len(frame) < min_bytes:
            raise ValueError(f"smooth frame shorter than {min_bytes} bytes")
    for frame in wire_frames:
        if len(frame) < min_bytes:
            raise ValueError(f"wire frame shorter than {min_bytes} bytes")

    dt = 1.0 / fps
    inv255 = 1.0 / 255.0
    inv_gamma = 1.0 / 2.2
    lut_p = [(i * inv255) ** inv_gamma for i in range(256)]

    def to_lum_rgb(
        frames: list[bytes],
    ) -> tuple[list[list[float]], list[list[tuple[float, float, float]]]]:
        lum: list[list[float]] = []
        prgb: list[list[tuple[float, float, float]]] = []
        for raw in frames:
            rl = [0.0] * n_vis
            rc = [(0.0, 0.0, 0.0)] * n_vis
            for i in range(n_vis):
                off = 3 * i
                r, g, b = raw[off], raw[off + 1], raw[off + 2]
                y = (0.2126 * r + 0.7152 * g + 0.0722 * b) * inv255
                rl[i] = y**inv_gamma if y > 0.0 else 0.0
                rc[i] = (lut_p[r], lut_p[g], lut_p[b])
            lum.append(rl)
            prgb.append(rc)
        return lum, prgb

    lum, prgb = to_lum_rgb(smooth_frames)
    wlum, _ = to_lum_rgb(wire_frames)

    # Smooth flow metrics evaluated over ~0.10 s sliding window (step=1 avoids
    # subsampling alias blind spots on higher-frequency oscillations)
    stride = min(n_frames - 1, max(1, int(round(0.10 * fps))))
    dt_s = stride * dt
    dl_rates: list[float] = []
    dc_rates: list[float] = []
    for t in range(stride, n_frames):
        lp, lc = lum[t - stride], lum[t]
        cp, cc = prgb[t - stride], prgb[t]
        for i in range(n_vis):
            dl_rates.append((abs(lc[i] - lp[i]) / dt_s) * 100.0)
            dr = cc[i][0] - cp[i][0]
            dg = cc[i][1] - cp[i][1]
            db = cc[i][2] - cp[i][2]
            dc_rates.append(
                (math.sqrt((dr * dr + dg * dg + db * db) / 3.0) / dt_s) * 100.0
            )

    # Wire frame-to-frame jump across all visible LEDs (shimmer & low-FPS stutter)
    wire_jumps: list[float] = []
    for t in range(1, n_frames):
        wp, wc = wlum[t - 1], wlum[t]
        for i in range(n_vis):
            wire_jumps.append(abs(wc[i] - wp[i]) * 100.0)

    # Peak single-frame per-channel jump across BOTH smooth and wire frames
    # (catches localized <1% flashes in either renderer or quantizer/ditherer)
    max_step_1f = max(
        _compute_max_1frame_ch_step(smooth_frames, n_vis),
        _compute_max_1frame_ch_step(wire_frames, n_vis),
    )

    dl_rates.sort()
    dc_rates.sort()
    wire_jumps.sort()

    # Smooth direction reversals/sec evaluated on every frame (1.5% lightness
    # deadband ignores 1-LSB quantization while catching oscillations up to
    # Nyquist fps/2 without stride-aliasing blind spots)
    total_revs = 0
    deadband = 0.015
    for i in range(0, n_vis, 3):
        direction = 0
        anchor = lum[0][i]
        revs = 0
        for t in range(1, n_frames):
            v = lum[t][i]
            if v - anchor > deadband:
                if direction == -1:
                    revs += 1
                direction = 1
                anchor = v
            elif anchor - v > deadband:
                if direction == 1:
                    revs += 1
                direction = -1
                anchor = v
            elif (direction == 1 and v > anchor) or (direction == -1 and v < anchor):
                anchor = v
        total_revs += revs
    n_sampled = len(range(0, n_vis, 3))
    duration_s = (n_frames - 1) * dt
    rev_hz = (
        (total_revs / (2.0 * n_sampled * duration_s))
        if (n_sampled > 0 and duration_s > 0.0)
        else 0.0
    )

    # 1D optical flow velocity (in/s) over 0.35 s lag
    lag = max(1, int(round(0.35 * fps)))
    max_shift = min(45, max(1, n_vis // 4))
    speeds_ips: list[float] = []
    step_t = max(1, int(round(0.35 * fps)))
    in_per_led = cfg.inches_per_led
    for t in range(0, n_frames - lag, step_t):
        a, b = lum[t], lum[t + lag]
        ma, mb = sum(a) / n_vis, sum(b) / n_vis
        za = [v - ma for v in a]
        zb = [v - mb for v in b]
        va = sum(v * v for v in za)
        vb = sum(v * v for v in zb)
        if va < 1e-4 or vb < 1e-4:
            speeds_ips.append(0.0)
            continue
        best_s = 0
        best_c = -1e9
        for s in range(-max_shift, max_shift + 1):
            acc = 0.0
            lo = max(0, -s)
            hi = min(n_vis, n_vis - s)
            for i in range(lo, hi):
                acc += za[i] * zb[i + s]
            if acc > best_c:
                best_c = acc
                best_s = s
        speeds_ips.append(abs(best_s) / (lag * dt) * in_per_led)
    speeds_ips.sort()

    dl_p50 = _percentile(dl_rates, 0.50)
    dl_p95 = _percentile(dl_rates, 0.95)
    dc_p50 = _percentile(dc_rates, 0.50)
    wjmp99 = _percentile(wire_jumps, 0.99)
    v_ips = _percentile(speeds_ips, 0.50)
    mean_l = sum(sum(r) for r in lum) / (n_frames * n_vis) * 100.0

    flags: list[str] = []
    if fps < cfg.min_fps:
        flags.append("LOW_FPS")
    if wjmp99 > cfg.max_wjmp99_pct:
        flags.append("SHIMMER/STUTTER")
    if (
        cfg.max_1frame_ch_step_limit is not None
        and max_step_1f > cfg.max_1frame_ch_step_limit
    ):
        flags.append("IMPULSE")
    if rev_hz > cfg.max_rev_hz:
        flags.append("BLINKY")
    if (
        dc_p50 > cfg.max_dc_p50_pct
        or dl_p50 > cfg.max_dl_p50_pct
        or dl_p95 > cfg.max_dl_p95_pct
        or v_ips > cfg.max_v_ips
    ):
        flags.append("TOO_FAST")
    elif dc_p50 < 3.0 and dl_p50 < 2.0 and dl_p95 < 10.0 and v_ips < 1.2:
        flags.append("TOO_SLOW")
    if mean_l < cfg.min_mean_l_pct:
        flags.append("DIM")
    verdict = "FLOWING" if not flags else "+".join(flags)

    return FlowMetrics(
        fps=round(fps, 1),
        dl_p50=round(dl_p50, 1),
        dl_p95=round(dl_p95, 1),
        dc_p50=round(dc_p50, 1),
        wjmp99=round(wjmp99, 2),
        max_step_1f=max_step_1f,
        rev_hz=round(rev_hz, 2),
        v_ips=round(v_ips, 1),
        mean_l=round(mean_l, 1),
        verdict=verdict,
    )


class _Args(argparse.Namespace):
    dump_path: str = ""
    leds_per_meter: float = 60.0
    visible_leds: int | None = None
    max_step_1f: int = 15
    no_impulse_gate: bool = False
    strict: bool = False


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=(
            "Analyze FastLED host frame dumps for perceptual flow, "
            "wire shimmer, and single-frame impulses."
        )
    )
    parser.add_argument("dump_path", help="Path to binary frame dump (.bin)")
    parser.add_argument(
        "--leds-per-meter",
        type=float,
        default=60.0,
        help="Physical LED pitch in LEDs/meter (default: 60)",
    )
    parser.add_argument(
        "--visible-leds",
        type=int,
        default=None,
        help="Number of visible LEDs to score (default: all LEDs in dump)",
    )
    parser.add_argument(
        "--max-step-1f",
        type=int,
        default=15,
        help="Max allowed single-frame channel jump in LSB (default: 15)",
    )
    parser.add_argument(
        "--no-impulse-gate",
        action="store_true",
        help="Report MaxStep1f without failing verdict on single-frame impulses",
    )
    parser.add_argument(
        "--strict",
        action="store_true",
        help="Exit 1 if any mode verdict is not FLOWING",
    )
    args = parser.parse_args(argv, namespace=_Args())

    cfg = FlowConfig(
        leds_per_meter=args.leds_per_meter,
        visible_leds=args.visible_leds,
        max_1frame_ch_step_limit=None if args.no_impulse_gate else args.max_step_1f,
    )

    data = Path(args.dump_path).read_bytes()
    if len(data) < 12:
        raise ValueError("Dump file truncated before 12-byte header")
    pos = 0
    n_modes, n_frames, n_leds = struct.unpack_from("<III", data, pos)
    pos += 12
    if n_modes == 0:
        raise ValueError("Dump header must contain at least 1 mode")
    if n_frames < 2:
        raise ValueError("Dump header must contain at least 2 frames")
    if n_leds == 0:
        raise ValueError("Dump header must contain at least 1 LED")

    vis = n_leds if cfg.visible_leds is None else min(cfg.visible_leds, n_leds)
    strip_ft = (vis * cfg.inches_per_led) / 12.0
    print(
        f"Modes={n_modes} Frames={n_frames} LEDs={n_leds} "
        f"(visible={vis} LEDs, {strip_ft:.1f} ft @ {cfg.leds_per_meter:g}/m)"
    )
    print(
        f"{'Mode':20s} | {'FPS':>4s} | {'dL50':>5s} | {'dL95':>5s} | {'dC50':>5s} | "
        f"{'WJmp99':>6s} | {'MaxStep1f':>9s} | {'RevHz':>5s} | {'v(in/s)':>7s} | "
        f"{'MeanL':>5s} | Verdict"
    )
    print("-" * 117)

    all_flowing = True
    fb = n_leds * 3
    for _ in range(n_modes):
        if pos + 8 > len(data):
            raise ValueError("Dump file truncated in mode header")
        name_len, fps_x10 = struct.unpack_from("<II", data, pos)
        pos += 8
        if pos + name_len > len(data):
            raise ValueError("Dump file truncated in mode name")
        name = data[pos : pos + name_len].decode("utf-8")
        pos += name_len
        fps = fps_x10 / 10.0
        needed = n_frames * 2 * fb
        if pos + needed > len(data):
            raise ValueError(f"Dump file truncated in frames for mode '{name}'")
        sm: list[bytes] = []
        wi: list[bytes] = []
        for _f in range(n_frames):
            sm.append(data[pos : pos + fb])
            pos += fb
            wi.append(data[pos : pos + fb])
            pos += fb
        m = analyze_pair(sm, wi, n_leds, fps, config=cfg)
        if m.verdict != "FLOWING":
            all_flowing = False
        print(
            f"{name:20s} | {m.fps:4.1f} | {m.dl_p50:4.1f}% | {m.dl_p95:4.1f}% | "
            f"{m.dc_p50:4.1f}% | {m.wjmp99:5.2f}% | {m.max_step_1f:9d} | "
            f"{m.rev_hz:5.2f} | {m.v_ips:7.1f} | {m.mean_l:4.1f}% | {m.verdict}"
        )

    if pos != len(data):
        raise ValueError(f"Dump file has {len(data) - pos} unexpected trailing byte(s)")

    return 0 if (not args.strict or all_flowing) else 1


if __name__ == "__main__":
    raise SystemExit(main())
