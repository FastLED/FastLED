"""A constant ChannelConfigOf chipset must bind exactly one pixel encoder (#5753)."""

import re
import shutil
import sys
from pathlib import Path

import pytest
from running_process import RunningProcess


SRC = Path(__file__).resolve().parents[2] / "src"

PROBE = """
#include "FastLED.h"
extern "C" void probe(CRGB* leds) {{
    fl::ChannelConfigOf<fl::ClocklessChipset> config(
        fl::ClocklessChipset(4, fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>(),
                             fl::ClocklessEncoder::{encoder}),
        fl::span<CRGB>(leds, 1), GRB);
    FastLED.add<fl::Bus::BIT_BANG>(config);
}}
"""


@pytest.mark.skipif(not sys.platform.startswith("linux"), reason="ELF assembly probe")
@pytest.mark.parametrize(
    ("encoder", "getter"),
    [
        ("CLOCKLESS_ENCODER_WS2812", "ws2812"),
        ("CLOCKLESS_ENCODER_TM1812_RGBWW", "tm1812"),
        ("CLOCKLESS_ENCODER_UCS7604_16BIT", "ucs7604"),
    ],
)
def test_constant_config_binds_one_encoder(
    tmp_path: Path, encoder: str, getter: str
) -> None:
    # The ESP32 toolchains are GCC, and the missed fold is specific to GCC.
    compiler = shutil.which("g++")
    if compiler is None:
        pytest.skip("host g++ unavailable")
    probe = tmp_path / "probe.cpp"
    probe.write_text(PROBE.format(encoder=encoder), encoding="utf-8")
    assembly = tmp_path / "probe.s"
    RunningProcess.run(
        [
            compiler,
            "-std=gnu++17",
            "-Os",
            "-w",
            "-fno-exceptions",
            "-fno-pic",
            "-DFASTLED_STUB_IMPL",
            "-DFASTLED_FORCE_NAMESPACE=1",
            "-DFASTLED_USE_STUB_ARDUINO",
            f"-I{SRC}",
            f"-I{SRC / 'platforms/stub'}",
            "-S",
            str(probe),
            "-o",
            str(assembly),
        ],
        encoding="utf-8",
        errors="replace",
        check=True,
        timeout=180,
    )

    text = assembly.read_text(encoding="utf-8")
    body = re.search(r"^probe:\n(.*?)^\s*\.size\s+probe,", text, re.S | re.M)
    assert body is not None
    # Factories the call site can pick: one per encoder, plus the shared selector.
    factories = set(re.findall(r"_ZN2fl12TypedChannel\w+", body.group(1)))
    assert len(factories) == 1, sorted(factories)
    assert f"{len(getter)}{getter}" in factories.pop()
