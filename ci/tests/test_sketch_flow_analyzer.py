"""Tests for the sketch-editing perceptual flow & impulse analyzer (#5726)."""

from __future__ import annotations

import importlib.util
import math
import struct
import sys
from pathlib import Path
from typing import Protocol, cast

import pytest


REPO = Path(__file__).resolve().parent.parent.parent
ANALYZER_PATH = (
    REPO / ".agents" / "skills" / "sketch-editing" / "scripts" / "flow_analyzer.py"
)


class _FlowConfigProto(Protocol):
    leds_per_meter: float
    visible_leds: int | None
    max_1frame_ch_step_limit: int | None


class _FlowMetricsProto(Protocol):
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


class _FlowConfigCtor(Protocol):
    def __call__(
        self,
        *,
        leds_per_meter: float = 60.0,
        visible_leds: int | None = None,
        min_fps: float = 50.0,
        max_1frame_ch_step_limit: int | None = 15,
    ) -> _FlowConfigProto: ...


class _AnalyzerModule(Protocol):
    FlowConfig: _FlowConfigCtor

    def analyze_pair(
        self,
        smooth_frames: list[bytes],
        wire_frames: list[bytes],
        n_leds: int,
        fps: float,
        config: _FlowConfigProto | None = None,
    ) -> _FlowMetricsProto: ...

    def main(self, argv: list[str] | None = None) -> int: ...


def _load_analyzer() -> _AnalyzerModule:
    assert ANALYZER_PATH.is_file(), f"Missing analyzer script: {ANALYZER_PATH}"
    spec = importlib.util.spec_from_file_location("sketch_flow_analyzer", ANALYZER_PATH)
    assert spec is not None and spec.loader is not None
    mod = importlib.util.module_from_spec(spec)
    sys.modules["sketch_flow_analyzer"] = mod
    spec.loader.exec_module(mod)
    return cast("_AnalyzerModule", mod)


def _make_flowing_frames(
    n_frames: int = 180,
    n_leds: int = 302,
    fps: float = 60.0,
    speed_leds_per_sec: float = 6.0,
    wavelength_leds: float = 120.0,
    base: float = 70.0,
    amp: float = 45.0,
) -> list[bytes]:
    """Generate a smooth traveling colour wave (~3.9 in/s at 60 LEDs/m)."""
    frames: list[bytes] = []
    two_pi = 2.0 * math.pi
    for t_idx in range(n_frames):
        t = t_idx / fps
        buf = bytearray(n_leds * 3)
        for i in range(n_leds):
            phase = two_pi * ((i - speed_leds_per_sec * t) / wavelength_leds)
            wave = base + amp * math.sin(phase)
            r = int(round(max(0.0, min(255.0, wave * (0.75 + 0.25 * math.sin(phase))))))
            g = int(
                round(
                    max(
                        0.0,
                        min(255.0, wave * (0.70 + 0.30 * math.cos(phase * 0.5))),
                    )
                )
            )
            b = int(round(max(0.0, min(255.0, wave * (0.80 - 0.25 * math.sin(phase))))))
            off = 3 * i
            buf[off] = r
            buf[off + 1] = g
            buf[off + 2] = b
        frames.append(bytes(buf))
    return frames


def _pack_dump(
    modes: list[tuple[str, float, list[bytes], list[bytes]]], n_leds: int
) -> bytes:
    out = bytearray()
    n_frames = len(modes[0][2])
    out.extend(struct.pack("<III", len(modes), n_frames, n_leds))
    for name, fps, smooth_frames, wire_frames in modes:
        name_b = name.encode("utf-8")
        out.extend(struct.pack("<II", len(name_b), int(round(fps * 10.0))))
        out.extend(name_b)
        for sm, wi in zip(smooth_frames, wire_frames, strict=True):
            out.extend(sm)
            out.extend(wi)
    return bytes(out)


def test_smooth_flowing_wave_verdict_is_flowing() -> None:
    mod = _load_analyzer()
    frames = _make_flowing_frames()
    m = mod.analyze_pair(frames, frames, n_leds=302, fps=60.0)
    assert m.verdict == "FLOWING"
    assert m.wjmp99 <= 2.2
    assert m.max_step_1f <= 15
    assert 1.5 <= m.v_ips <= 8.0
    assert m.rev_hz <= 0.35
    assert 16.0 <= m.mean_l <= 65.0


def test_localized_white_impulse_caught_even_when_p99_passes() -> None:
    """Regression for FlowRing HeartbeatRipples (#5708):
    A 3-pixel +211 LSB single-frame spike (<1% of strip) leaves WJmp99 <= 2.2%,
    so p99 alone misses it — max_step_1f MUST catch and flag IMPULSE.
    """
    mod = _load_analyzer()
    base_frames = _make_flowing_frames()
    spiked: list[bytes] = [bytes(f) for f in base_frames]

    # Inject a single-frame +211 LSB white flash on 3 pixels (<1% of 302 LEDs)
    mid = len(spiked) // 2
    prev_frame = bytearray(spiked[mid - 1])
    spike_frame = bytearray(spiked[mid])
    for px in (100, 101, 102):
        off = 3 * px
        prev_frame[off] = 40
        prev_frame[off + 1] = 40
        prev_frame[off + 2] = 40
        spike_frame[off] = 251
        spike_frame[off + 1] = 251
        spike_frame[off + 2] = 251
    spiked[mid - 1] = bytes(prev_frame)
    spiked[mid] = bytes(spike_frame)

    # First prove WJmp99 alone would NOT catch this localized flash
    no_impulse_cfg = mod.FlowConfig(max_1frame_ch_step_limit=None)
    m_no_gate = mod.analyze_pair(
        spiked, spiked, n_leds=302, fps=60.0, config=no_impulse_cfg
    )
    assert m_no_gate.wjmp99 <= 2.2
    assert m_no_gate.verdict == "FLOWING"

    # With default impulse gate (<= 15 LSB/frame), it MUST fail with IMPULSE
    m = mod.analyze_pair(spiked, spiked, n_leds=302, fps=60.0)
    assert m.wjmp99 <= 2.2
    assert m.max_step_1f >= 211
    assert "IMPULSE" in m.verdict

    # Wire-only localized flash (smooth_frames spotless, wire_frames spiked)
    # MUST also be caught by max_step_1f so quantizer/dither bugs cannot hide.
    m_wire = mod.analyze_pair(base_frames, spiked, n_leds=302, fps=60.0)
    assert m_wire.wjmp99 <= 2.2
    assert m_wire.max_step_1f >= 211
    assert "IMPULSE" in m_wire.verdict


def test_low_fps_flagged_and_short_clip_computes_rates() -> None:
    mod = _load_analyzer()
    slow_fps_frames = _make_flowing_frames(n_frames=60, fps=20.0)
    m_low = mod.analyze_pair(slow_fps_frames, slow_fps_frames, n_leds=302, fps=20.0)
    assert "LOW_FPS" in m_low.verdict

    # Short clip (4 frames < 0.10 s stride of 6 frames at 60 FPS) must clamp stride
    short = _make_flowing_frames(n_frames=4, fps=60.0)
    m_short = mod.analyze_pair(short, short, n_leds=302, fps=60.0)
    assert m_short.dl_p50 > 0.0
    assert m_short.dc_p50 > 0.0


def test_invalid_inputs_and_malformed_dumps_rejected(tmp_path: Path) -> None:
    mod = _load_analyzer()
    frames = _make_flowing_frames(n_frames=4)

    with pytest.raises(ValueError, match="at least 2 frames"):
        mod.analyze_pair(frames[:1], frames[:1], n_leds=302, fps=60.0)
    with pytest.raises(ValueError, match="equal length"):
        mod.analyze_pair(frames, frames[:2], n_leds=302, fps=60.0)
    with pytest.raises(ValueError, match="fps"):
        mod.analyze_pair(frames, frames, n_leds=302, fps=0.0)
    with pytest.raises(ValueError, match="fps"):
        mod.analyze_pair(frames, frames, n_leds=302, fps=float("nan"))
    with pytest.raises(ValueError, match="fps"):
        mod.analyze_pair(frames, frames, n_leds=302, fps=float("inf"))
    with pytest.raises(ValueError, match="leds_per_meter"):
        mod.FlowConfig(leds_per_meter=float("inf"))
    with pytest.raises(ValueError, match="visible_leds"):
        mod.FlowConfig(visible_leds=0)
    with pytest.raises(ValueError, match="max_1frame_ch_step_limit"):
        mod.FlowConfig(max_1frame_ch_step_limit=-1)

    short_hdr = tmp_path / "short.bin"
    short_hdr.write_bytes(b"\x00" * 8)
    with pytest.raises(ValueError, match="12-byte header"):
        mod.main([str(short_hdr)])

    zero_modes = tmp_path / "zero_modes.bin"
    zero_modes.write_bytes(struct.pack("<III", 0, 10, 302))
    with pytest.raises(ValueError, match="at least 1 mode"):
        mod.main([str(zero_modes), "--strict"])

    one_frame = tmp_path / "one_frame.bin"
    one_frame.write_bytes(struct.pack("<III", 1, 1, 302))
    with pytest.raises(ValueError, match="at least 2 frames"):
        mod.main([str(one_frame)])

    trailing = tmp_path / "trailing.bin"
    trailing.write_bytes(_pack_dump([("Ok", 60.0, frames, frames)], 302) + b"\x00")
    with pytest.raises(ValueError, match="trailing"):
        mod.main([str(trailing)])


def test_frozen_stream_flagged_too_slow() -> None:
    mod = _load_analyzer()
    static_frame = bytes([60, 80, 90] * 302)
    frames = [static_frame for _ in range(120)]
    m = mod.analyze_pair(frames, frames, n_leds=302, fps=60.0)
    assert "TOO_SLOW" in m.verdict


def test_frantic_stream_flagged_too_fast() -> None:
    mod = _load_analyzer()
    # 30 LEDs/s * 0.656 in/LED ~= 19.7 in/s (> 9.0 in/s comfort ceiling)
    frames = _make_flowing_frames(speed_leds_per_sec=30.0, wavelength_leds=80.0)
    m = mod.analyze_pair(frames, frames, n_leds=302, fps=60.0)
    assert "TOO_FAST" in m.verdict


def test_oscillating_stream_flagged_blinky() -> None:
    mod = _load_analyzer()
    frames: list[bytes] = []
    fps = 60.0
    for t_idx in range(180):
        t = t_idx / fps
        # 2.5 Hz strobe across the strip (well above 0.45 Hz ceiling)
        v = int(round(90.0 + 70.0 * math.sin(2.0 * math.pi * 2.5 * t)))
        frames.append(bytes([v, v, v] * 302))
    m = mod.analyze_pair(frames, frames, n_leds=302, fps=60.0)
    assert "BLINKY" in m.verdict

    # 5 Hz cycle whose period (12 frames at 60 FPS) is an exact multiple of the
    # 6-frame 0.10 s stride: per-frame reversal tracking must NOT alias it away.
    cycle = [80, 84, 87, 88, 87, 84, 80, 76, 73, 72, 73, 76]
    aliased_frames = [bytes([cycle[i % len(cycle)]] * (302 * 3)) for i in range(180)]
    m_5hz = mod.analyze_pair(aliased_frames, aliased_frames, n_leds=302, fps=60.0)
    assert m_5hz.rev_hz >= 4.0
    assert "BLINKY" in m_5hz.verdict


def test_wire_shimmer_flagged_shimmer_stutter() -> None:
    mod = _load_analyzer()
    smooth = _make_flowing_frames()
    # Inject +/- 40 LSB alternating flicker on wire frames only
    wire: list[bytes] = []
    for idx, f in enumerate(smooth):
        b = bytearray(f)
        delta = 40 if (idx % 2 == 0) else -40
        for j in range(len(b)):
            b[j] = max(0, min(255, b[j] + delta))
        wire.append(bytes(b))
    m = mod.analyze_pair(smooth, wire, n_leds=302, fps=60.0)
    assert "SHIMMER/STUTTER" in m.verdict


def test_dim_stream_flagged_dim() -> None:
    mod = _load_analyzer()
    frames = _make_flowing_frames(base=2.0, amp=1.0)
    m = mod.analyze_pair(frames, frames, n_leds=302, fps=60.0)
    assert "DIM" in m.verdict


def test_cli_round_trip_and_strict_exit_code(
    tmp_path: Path, capsys: pytest.CaptureFixture[str]
) -> None:
    mod = _load_analyzer()
    good = _make_flowing_frames(n_frames=120)
    bad = [bytes([60, 80, 90] * 302) for _ in range(120)]

    good_bin = tmp_path / "good.bin"
    good_bin.write_bytes(_pack_dump([("Tidepool", 60.0, good, good)], 302))
    rc_good = mod.main(
        [str(good_bin), "--leds-per-meter", "60", "--visible-leds", "302", "--strict"]
    )
    out_good = capsys.readouterr().out
    assert rc_good == 0
    assert "Tidepool" in out_good
    assert "MaxStep1f" in out_good
    assert "FLOWING" in out_good

    bad_bin = tmp_path / "bad.bin"
    bad_bin.write_bytes(_pack_dump([("Frozen", 60.0, bad, bad)], 302))
    rc_bad = mod.main([str(bad_bin), "--strict"])
    out_bad = capsys.readouterr().out
    assert rc_bad == 1
    assert "TOO_SLOW" in out_bad

    # CLI --no-impulse-gate and --max-step-1f flags
    spiked = [bytes(f) for f in good]
    f0 = bytearray(spiked[10])
    f1 = bytearray(spiked[11])
    f0[300:303] = bytes([20, 20, 20])
    f1[300:303] = bytes([220, 220, 220])
    spiked[10] = bytes(f0)
    spiked[11] = bytes(f1)
    spike_bin = tmp_path / "spike.bin"
    spike_bin.write_bytes(_pack_dump([("Spike", 60.0, spiked, spiked)], 302))
    assert mod.main([str(spike_bin), "--strict"]) == 1
    assert "IMPULSE" in capsys.readouterr().out
    assert mod.main([str(spike_bin), "--no-impulse-gate", "--strict"]) == 0
    assert "FLOWING" in capsys.readouterr().out
    assert mod.main([str(spike_bin), "--max-step-1f", "250", "--strict"]) == 0
    assert "FLOWING" in capsys.readouterr().out
