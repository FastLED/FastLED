#!/usr/bin/env python3
"""Run a sketch on the host with a fake clock and dump every frame it shows.

Writes the binary format read by flow_analyzer.py, and optionally one
space-time PNG per mode: LED index runs left to right, time runs top to bottom.
In that image a slope is motion, a horizontal line is a flash, and a vertical
line is a pixel that never changes.

The sketch is compiled with the flags the host build already uses, so run
`bash test --examples <Sketch> --full` once first.

A mode is NAME=CODE. CODE is C++ that runs after setup() and can use the
sketch's globals, for example: --mode "Tidepool=mood.setSelectedIndex(0);"

Only the 8-bit buffer given to FastLED is captured, before FastLED's own
brightness, colour correction and dithering. The same bytes are written as the
"smooth" and the "wire" frames.
"""

from __future__ import annotations

import argparse
import json
import os
import shlex
import struct
import sys
import tempfile
import zlib
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

from running_process import RunningProcess, TimeoutExpired


REPO = Path(__file__).resolve().parents[4]
BUILD = REPO / ".build" / "meson-quick"
TIMEOUT_S = 60
WRAPPER = "example_dll_wrapper_template.cpp"

DRIVER = r"""
#include EXAMPLE_INO_PATH
#include "fl/stl/chrono.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
namespace frame_dump {
double gNowMs = 1000.0;
double gFrameMs = 0.0;
double gTickMs = 0.0;  // when the next frame is sampled
int gSkip = 0;
int gFrames = 0;
int gTicks = 0;
int gShows = 0;
fl::vector<CRGB> gHeld;  // what the strip is showing now
FILE *gOut = nullptr;

// Sample the strip at a fixed rate up to the current time.
void sample() {
    while (gTickMs <= gNowMs) {
        gTickMs += gFrameMs;
        if (gTicks++ < gSkip) continue;
        if (gHeld.size()) fwrite(gHeld.data(), 3, gHeld.size(), gOut);
        if (gTicks == gSkip + gFrames) {
            fclose(gOut);
            printf("\nFRAME_DUMP %d %d\n", (int)gHeld.size(), gShows);
            fflush(stdout);
            _Exit(0);
        }
    }
}
struct Capture : public fl::EngineEvents::Listener {
    void onEndShowLeds() override {
        ++gShows;
        gHeld.clear();
        for (CLEDController *c = CLEDController::head(); c; c = c->next())
            for (int i = 0; i < c->size(); ++i) gHeld.push_back(c->leds()[i]);
        // A show blocks for about 30 us per LED plus the reset time.
        gNowMs += gHeld.size() * 0.03 + 0.3;
        sample();
    }
};
}  // namespace frame_dump
int main(int argc, char **argv) {
    using namespace frame_dump;
    if (argc != 6) return 2;
    gFrameMs = 1000.0 / atof(argv[2]);
    gSkip = atoi(argv[3]);
    gFrames = atoi(argv[4]);
    gOut = fopen(argv[5], "wb");
    if (!gOut) return 3;
    fl::inject_time_provider([]() { return (fl::u32)gNowMs; });
    setDelayFunction([](fl::u32 ms) {
        gNowMs += ms;
        if (gTickMs > 0.0) sample();
    });
    setup();
    // The host driver bit-bangs the LED waveform in real time. Only the colours
    // are needed here, so leave it out.
    FastLED.setDriverEnabled("BIT_BANG", false);
    for (CLEDController *c = CLEDController::head(); c; c = c->next())
        for (int i = 0; i < c->size(); ++i) gHeld.push_back(CRGB::Black);
    Capture capture;
    fl::EngineEvents::addListener(&capture);
    switch (atoi(argv[1])) {
@CASES@
    }
    gTickMs = gNowMs + gFrameMs;
    for (;;) {
        // One loop() takes at least the frame time measured on the board, and
        // longer if the sketch waits for longer.
        const double end = gNowMs + gFrameMs;
        loop();
        if (gNowMs < end) gNowMs = end;
        sample();
    }
}
"""


def compile_command(sketch: str) -> tuple[list[str], Path]:
    """Return the host build's compile command for the sketch, without inputs."""
    database = BUILD / "compile_commands.json"
    hint = f"run `bash test --examples {sketch} --full` first"
    if not database.exists():
        raise SystemExit(f"{database} is missing: {hint}")
    for entry in json.loads(database.read_text(encoding="utf-8")):
        command = entry.get("command", "")
        if entry["file"].endswith(WRAPPER) and f"/{sketch}.ino" in command:
            kept: list[str] = []
            args = iter(shlex.split(command))
            for arg in args:
                # The host PCH is built at -O0 and cannot be used at -O2.
                if arg in ("-o", "-c", "-MQ", "-MF", "-include-pch"):
                    next(args)
                elif arg.startswith("-fpch-"):
                    continue
                elif arg in ("-MD", "-Werror", "-DEXAMPLE_DLL_MODE"):
                    continue
                elif arg.startswith("-Werror=") or arg in ("-O0", "-g", "-g0"):
                    continue
                else:
                    kept.append(arg)
            return kept + ["-O2", "-w"], Path(entry["directory"])
    raise SystemExit(f"no host build of {sketch}: {hint}")


def build(sketch: str, modes: list[tuple[str, str]], work: Path) -> Path:
    command, directory = compile_command(sketch)
    cases = "\n".join(
        f"    case {i}: {{ {code} }} break;" for i, (_, code) in enumerate(modes)
    )
    driver = work / "driver.cpp"
    driver.write_text(DRIVER.replace("@CASES@", cases), encoding="utf-8")
    found = list((REPO / "examples").rglob(f"{sketch}.ino"))
    if len(found) != 1:
        raise SystemExit(f"found {len(found)} files named {sketch}.ino in examples/")
    sketch_dir = found[0].parent
    siblings = [
        str(p)
        for p in sorted(sketch_dir.rglob("*.cpp"))
        # Skip generated web builds (fastled_js/, .build/).
        if not any(
            part == "fastled_js" or part.startswith(".")
            for part in p.relative_to(sketch_dir).parts
        )
    ]
    library = BUILD / "ci" / "meson" / "native" / "fastled.so"
    program = work / "frame_dump"
    compiled = RunningProcess.run(
        command
        + [str(driver), *siblings, str(library)]
        + [f"-Wl,-rpath,{library.parent}", "-o", str(program)],
        cwd=directory,
    )
    if compiled.returncode:
        raise SystemExit(f"{sketch} did not compile; check the --mode code")
    return program


def write_png(path: Path, rows: list[bytes], width: int) -> None:
    def chunk(tag: bytes, data: bytes) -> bytes:
        crc = zlib.crc32(tag + data)
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    header = struct.pack(">IIBBBBB", width, len(rows), 8, 2, 0, 0, 0)
    pixels = zlib.compress(b"".join(b"\0" + row for row in rows), 9)
    path.write_bytes(
        b"\x89PNG\r\n\x1a\n"
        + chunk(b"IHDR", header)
        + chunk(b"IDAT", pixels)
        + chunk(b"IEND", b"")
    )


def run_mode(
    program: Path,
    index: int,
    name: str,
    fps: float,
    warmup: int,
    frames: int,
    work: Path,
) -> tuple[int, bytes]:
    """Render one mode and return its LED count and raw RGB frames."""
    raw = work / f"{index}.rgb"
    try:
        run = RunningProcess.run(
            [str(program), str(index), str(fps), str(warmup), str(frames), str(raw)],
            cwd=REPO,
            capture_output=True,
            text=True,
            encoding="utf-8",
            errors="replace",
            timeout=TIMEOUT_S,
        )
    except TimeoutExpired:
        raise SystemExit(
            f"{name}: did not show {warmup + frames} frames in {TIMEOUT_S} s. Check "
            "that loop() calls FastLED.show() and does not wait on real time or input."
        ) from None
    report = [
        line for line in run.stdout.splitlines() if line.startswith("FRAME_DUMP ")
    ]
    if run.returncode or not report:
        sys.stderr.write(run.stdout[-2000:] + run.stderr[-2000:])
        raise SystemExit(f"{name}: the sketch exited with {run.returncode}")
    leds, shows = (int(value) for value in report[0].split()[1:])
    if not leds or not shows:
        raise SystemExit(f"{name}: {leds} LEDs and {shows} FastLED.show() calls")
    return leds, raw.read_bytes()


def png_name(mode: str) -> str:
    return "".join(c if c.isalnum() else "_" for c in mode) + ".png"


def parse_mode(text: str) -> tuple[str, str]:
    name, separator, code = text.partition("=")
    if not separator or not name:
        raise argparse.ArgumentTypeError("a mode is NAME=CODE")
    return name, code


class _Args(argparse.Namespace):
    sketch: str = ""
    out: Path = Path()
    fps: float = 60.0
    seconds: float = 8.0
    warmup: float = 4.0
    mode: list[tuple[str, str]] | None = None
    png_dir: Path | None = None


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("sketch", help="Example name, e.g. FlowRing")
    parser.add_argument("out", type=Path, help="Dump file to write")
    parser.add_argument("--fps", type=float, default=60.0, help="FPS measured on the MCU")
    parser.add_argument("--seconds", type=float, default=8.0)
    parser.add_argument("--warmup", type=float, default=4.0, help="Seconds to skip")
    parser.add_argument("--mode", type=parse_mode, action="append", help="NAME=CODE")
    parser.add_argument("--png-dir", type=Path, help="Write one space-time PNG per mode")
    args = parser.parse_args(argv, namespace=_Args())
    if args.fps <= 0 or args.seconds * args.fps < 2 or args.warmup < 0:
        parser.error("need a positive --fps, at least two frames and --warmup >= 0")

    modes = args.mode or [(args.sketch, "")]
    names = [png_name(name) for name, _ in modes]
    if len(set(names)) != len(names):
        parser.error("two modes would write the same PNG; rename one")
    args.out.parent.mkdir(parents=True, exist_ok=True)
    frames = int(args.seconds * args.fps)
    warmup = int(args.warmup * args.fps)
    dumps: list[bytes] = []
    n_leds = 0
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        program = build(args.sketch, modes, work)
        # One process per mode, so modes are independent and can run in parallel.
        with ThreadPoolExecutor(max_workers=min(4, os.cpu_count() or 1)) as pool:
            jobs = [
                pool.submit(
                    run_mode, program, index, name, args.fps, warmup, frames, work
                )
                for index, (name, _) in enumerate(modes)
            ]
            for job in jobs:
                leds, data = job.result()
                if n_leds not in (0, leds):
                    raise SystemExit(
                        f"modes have {n_leds} and {leds} LEDs; dump them separately"
                    )
                n_leds = leds
                dumps.append(data)

    stride = n_leds * 3
    with args.out.open("wb") as out:
        out.write(struct.pack("<III", len(modes), frames, n_leds))
        for (name, _), data in zip(modes, dumps):
            label = name.encode("utf-8")
            out.write(struct.pack("<II", len(label), round(args.fps * 10)) + label)
            rows = [data[i * stride : (i + 1) * stride] for i in range(frames)]
            for row in rows:
                out.write(row + row)
            if args.png_dir:
                args.png_dir.mkdir(parents=True, exist_ok=True)
                write_png(args.png_dir / png_name(name), rows, n_leds)
    print(f"{args.out}: {len(modes)} mode(s), {frames} frames, {n_leds} LEDs")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
