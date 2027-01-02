# MCU Frame-Time, WS2812 Low-End Quality & Perceptual Flow Guide

Companion reference for `.agents/skills/sketch-editing/SKILL.md`. Load this
when designing animations, tuning FPS on a target MCU, eliminating WS2812
low-end banding/shimmer, calibrating physical-strip speed, or triaging flashes.

---

## 1. Frame-time & instruction-budget discipline (MCU reality)

A human graphics programmer budgets frame time before writing a single inner
loop. Always compute the **wire-time floor** and **target MCU instruction
budget** up front:

1. **LED wire-time ceiling:**
   - WS2812B / SK6812 (`800 kHz`): `wire_us ~= N_leds * 30 us + 300 us`.
     - 100 LEDs -> `3.3 ms` (~300 FPS max)
     - 300 LEDs -> `9.3 ms` (~107 FPS max)
     - 512 LEDs -> **`15.66 ms`** (**~63.5 FPS** max)
   - With async DMA/RMT (`FastLED.show()`), the CPU renders frame `k+1` while
     RMT shifts frame `k` onto the wire. If `render + quantize < wire_us`,
     the sketch runs at **full wire-speed FPS for free**. Once CPU work
     exceeds `wire_us`, frame rate drops linearly and animations stutter.

2. **Target MCU compute budget (know whether the chip has an FPU):**
   - **ESP32-C3 / C6 / H2 (RISC-V RV32IMAC, 160 MHz, NO hardware FPU):**
     ~0.75 IPC -> **`~120,000` retired instructions per millisecond**.
     Every `float`/`double` op and `sinf`/`cosf`/`expf`/`fmodf`/`floorf` is
     emulated in software (~200-2,500+ instructions per call!).
     - Budget for 512 WS2812B LEDs (`15 ms`): **`<= 1.8M` instructions/frame**
       total (`<= 3,500` instr/LED). Target **`< 1.0M` instr/frame** so
       crossfades rendering two effects simultaneously still hit 60+ FPS.
   - **ESP32-S3 / ESP32 (Xtensa LX6/LX7, 240 MHz, single-precision FPU):**
     Hardware `float`, software `double` — still avoid `double` and heavy
     `expf`/`atan2f` in per-pixel loops.
   - **AVR / ATtiny (16 MHz, 8-bit):** Pure 8/16-bit integer only.

3. **Inner-loop audit checklist (measured on ESP32-C6, 512 LEDs, FlowRing):**
   - **No software trig/transcendentals per pixel:** Replacing `4x fl::sin()`
     + `hdPal(float)` per pixel in Tidepool with `sin16()` + `hdPalRaw()` cut
     retired instructions from **`7.33M -> 378k`** (**19.4x**, `17 -> 63.3 FPS`).
     Replacing `3x fl::exp()` in Spectral Halo with a 53-entry integer LUT
     cut **`6.48M -> 445k`** (**14.6x**, `18.8 -> 63.3 FPS`). Replacing
     `fl::cos`/`fl::sin`/`fl::fmod` inside 3D ring noise with `cos16`/`sin16`
     + hoisted `zQ16` cut Aurora Veil **`7.81M -> 1.16M`** (**6.8x**, `15.9 -> 63.4 FPS`).
   - **No per-pixel float-to-fixed conversions:** Hoist `hdGainRaw()` outside
     the LED loop, use integer `hdPalRaw`/`hdAddRaw`/`hdLerpRaw`, and
     precompute static 2D->1D bilinear weights (`GridTap`) once in `setup()`
     (`-693k` instr / `-5.5 ms` per 2D mode on C6).
   - **Size 2D engines to the features actually sampled:** Never run a
     `32x32` (`1,024`-cell) or `64x64` (`4,096`-cell `SUPER_SAMPLE_2X`)
     float solver when sampling a 1D strip/ring! A `32x32` `FluidSim` at 12
     iterations burned **`30.72M` instr (`232 ms` = `4.3 FPS`)**; right-sizing
     to `8x8` / `3` iterations cut it **15x** to **`2.04M` instr (`54 FPS`)**.
     Right-sizing `Animartrix` (`32x32 -> 10x10`/`12x12`) cut `Moonlit Water`
     **13.8x** (`17.95M -> 1.30M`, `7.2 -> 63.3 FPS`). Right-sizing `WaveFx`
     (`SUPER_SAMPLE_2X` `32x32 -> 20x20` 1x) cut `5.09M -> 790k` (`22.4 -> 63.3 FPS`).
   - **Account for crossfades (2x CPU):** If the sketch crossfades two modes,
     budget for both rendering in the same frame (e.g. `0+1` dropped from
     `14.93M` / `8.5 FPS` to `1.60M` / `63.3 FPS`).
   - **Verify on hardware with CSR instruction counting:** When targeting
     ESP32-C3/C6/H2, follow `/esp-perf-counters` (`PCER=0x7E0`, `PCMR=0x7E1`,
     `PCCR=0x7E2`; never `minstret`/`mcycle`). Judge per-change wins on
     **retired instruction count**, not wall time (for example, unrolling
     `quantizeFrame` under `-Os` *added* `+3.3k` instructions and was
     rejected immediately by CSR count).

---

## 2. Colour quality & WS2812 low-end compression

Slow, dim animations expose every 8-bit quantization error:

- **Compute in 8.8 fixed point, quantize once:** Keep palette lookups,
  blends, and fades in `fl::CRGB16` / `ColorFromPaletteHD` and convert to
  8-bit `CRGB` once at the end, folding brightness and colour correction into
  that single pass.
- **Respect WS2812B's terrible low-end compression:** WS2812B uses linear
  8-bit PWM (`0..255`), while human vision is roughly power-law (`gamma ~= 2.2`).
  The bottom 8 PWM steps (`0..7`) cover roughly the **entire bottom 30-35% of
  perceived brightness** — `0 -> 1` is a glaring jump and `1..7` band visibly.
- **Use two-tier dithering (not a flat floor of `8`, and not blind temporal
  dither at `1`):**
  - High dither floors (`>= 8`) only existed to hide flicker at 4-17 FPS and
    leave visible staircase banding on PWM `1..7`.
  - Conversely, **temporal** dithering on PWM `1..5` causes `3.8-7.6%/frame`
    perceptual luminance jumps (`1 -> 2` is too big a step in `Y^(1/2.2)`),
    producing visible low-end shimmer even at 63 FPS.
  - **Two-tier rule (once FPS `>= 50`):**
    1. `q == 0` -> solid dark `0` (zero sparkle on black).
    2. `1 <= q < 6` -> **spatial-only** ordered dither (threshold keyed by
       pixel index `i` only — `0%` temporal shimmer, blends smoothly through
       a diffuser).
    3. `q >= 6` -> **spatiotemporal** 60+ Hz ordered dither (single-LSB step
       is `< 1.6%` perceived luminance, invisible at 60 FPS).
- **Use an integer perceptual gamma LUT in 8.8:** Apply a small
  piecewise-linear 8.8 LUT (33 entries = 66 bytes, zero floats — e.g.
  `gamma ~= 1.35` for already-gamma-authored palettes or `gamma ~= 2.2` for
  linear envelopes) *before* brightness scaling and dithering so precision
  goes into the dark end instead of saturating perceived brightness by PWM ~60.

---

## 3. Perceptual Flow Comfort Metric & Peak Impulse Gate

AI-generated effects chronically swing between two extremes: **frozen /
sluggish** (glacial phase rates + low FPS hidden inside a tiny browser
preview) and **jarring / frantic / blinky** (over-correcting speeds or
shrinking a 2D simulation grid without re-scaling cell velocity). Never guess
how an animation "feels" — **measure its perceptual flow and peak impulse
metrics on the actual physical strip dimensions** before flashing.

### Target comfort band (measured on physical strip length & LED pitch)

Capture 6-10 seconds of both **smooth pre-dither RGB** and **quantized wire
RGB** at the measured target-MCU FPS, evaluate perceptual lightness
`L = Y^(1/2.2)` and perceptual RGB `(R, G, B)^(1/2.2)` over the visible LEDs
(e.g. `302` LEDs for a `16.5 ft` strip at `60 LEDs/m`, `0.656 in/LED`):

| Metric | How to measure | Too slow / frozen | **Serene flowing target** | Too fast / blinky / flash |
| --- | --- | --- | --- | --- |
| **FPS** | Target-MCU measured frame rate | `< 30 FPS` (stutters) | **`>= 50 FPS`** | — |
| **`dL/dt` p50 / p95** | Perceptual lightness rate (`%/s`) over `0.10 s` stride | `p50 < 2.0` & `p95 < 10` | **`p50 1-10 %/s`**, **`p95 <= 40 %/s`** | `p50 > 14` or `p95 > 45 %/s` |
| **`dC/dt` p50** | Perceptual RGB RMS velocity (`%/s`) over `0.10 s` stride | `< 3.0 %/s` | **`2-16 %/s`** | `> 18 %/s` |
| **`RevHz`** | Direction reversals/s (`1.5%` lightness deadband) | `< 0.01 Hz` | **`0.02-0.35 Hz`** (3-50 s waves) | `> 0.45 Hz` (blinky / ringing) |
| **`v_phys`** | 1D cross-correlation optical flow (`0.35 s` lag) x `in/LED` | `< 1.2 in/s` (unless swirling) | **`1.5-8.0 in/s`** (`4-20 cm/s`) | `> 9.0 in/s` (zips end-to-end) |
| **`WJmp99`** | 99th-pct single-frame **wire** lightness jump (`%/frame`) | — | **`<= 2.2 %/frame`** (`<= 1.6%` ideal) | `> 2.5 %/frame` (shimmer or stutter) |
| **`MaxStep1f`** | **Peak** single-frame per-channel jump (`0..255` LSB) across *all* visible LEDs | — | **`<= 15 LSB/frame`** | **`> 15 LSB/frame`** (`IMPULSE` flash!) |
| **`MeanL`** | Mean perceptual lightness across visible LEDs | `< 15%` (crushed dark) | **`16-65%`** | `> 80%` (washed out) |

> **Why `MaxStep1f` is mandatory alongside `WJmp99` (FlowRing #5708 lesson):**
> A 99th-percentile metric is **structurally blind to localized glitches**
> affecting `< 1%` of the strip. `Heartbeat Ripples` passed `WJmp99 = 0.64%`
> while still producing sudden white flashes because `drop()` injected a raw
> `+211` LSB step across 3 pixels in 1 frame. Never inject raw step impulses
> into wave, ripple, or fluid solvers — ramp injections smoothly over several
> frames and enforce `MaxStep1f <= 15` LSB/frame for serene moods.

> **Calibration anchor (16.5 ft / 302 LED FlowRing on ESP32-C6):**
> - *Original ("way too slow"):* `4.3-24.3 FPS`, `WJmp99 = 5.7-7.5%`
>   stutter on FluidSim, `dL50 = 0.0-1.1%/s` on Tidepool/Aurora/Heartbeat.
> - *First 63 FPS pass ("way too fast"):* `Polar Drift` hit `v_phys = 57 in/s`
>   (`RevHz = 2.55 Hz`), `Moonlit Water` hit `103.8 in/s` (`RevHz = 2.69 Hz`).
> - *Calibrated serene flow (10/10 `FLOWING`):* `54-63.4 FPS`, `WJmp99 =
>   0.44-1.59%`, `MaxStep1f <= 15`, `RevHz = 0.02-0.20 Hz`, `v_phys = 0.0-5.7 in/s`,
>   `MeanL = 16.5-50.7%`.
> - *Sound changes the result, so calibrate both:* re-measured with the built-in
>   simulated song playing at 60 FPS, five of the ten moods leave the comfort
>   band on speed or impulse, while with reactivity at 0 none exceeds the speed
>   or impulse limits and three are only below the brightness floor.

### Three speed traps to avoid

1. **Compound speed-multiplier trap:** Raising global `flowSpeed`, per-mode
   `pace()`, inner phase constants, and audio drive together multiplies
   velocity by `3x-6x`. Tune **one** lever at a time and re-measure.
2. **2D-grid-shrink velocity & stability trap:** Shrinking `FluidSim`
   (`32x32 -> 8x8`, `4x` smaller) or `WaveFx` (`64x64 -> 20x20`, `3.2x`
   smaller) multiplies physical velocity proportionally because solver
   `speed`/`jetSpeed` is in **grid cells/second**, not ring turns/second.
   Lowering `WaveFx::Args::dampening` on a small grid also triggers
   numerical ringing (`RevHz = 2.0 Hz`, `WJmp99 = 13.9%`). Scale solver
   speed down with grid size and keep `dampening` well-damped (`>= 1.5`).
3. **Fast built-in library clocks:** Presets such as `fl::Animartrix`
   `POLAR_WAVES` and `WATER` have fast internal clocks; they typically need
   `pace ~= 0.20` (not `1.0+`) to glide calmly at `3-6 in/s` on a real strip.

---

## 4. Fast host verification loop (before touching hardware)

You do not need to flash a board on every tuning pass, and you do not need to
write a dumper. `visual-analysis.md` has the full procedure and how to read the
results.

1. Build the sketch on the host once: `bash test --examples <Sketch> --full`.
2. Dump each mode with `scripts/frame_dump.py` at its **measured MCU FPS** (not
   a made-up 60 FPS), after a warm-up longer than the longest crossfade:
   ```bash
   uv run python .agents/skills/sketch-editing/scripts/frame_dump.py <Sketch> out/<Sketch>.bin \
       --fps <measured> --warmup 12 --seconds 8 --png-dir out/flow \
       --mode "Calm=mood.setSelectedIndex(0);" --mode "Storm=mood.setSelectedIndex(1);"
   ```
   Each `--mode` is `NAME=CODE`, where the code selects that mode in your sketch.
   Without one, only the start-up mode is recorded.
3. Score every mode with the bundled analyzer:
   ```bash
   uv run python .agents/skills/sketch-editing/scripts/flow_analyzer.py \
       out/<Sketch>.bin --leds-per-meter 60 --strict
   ```
4. For serene/ambient flowing moods, iterate until every mode passes `FLOWING`
   (exit code `0`), then verify on hardware. For intentionally static, strobe,
   or beat-flash modes, inspect the individual metrics relevant to the effect
   (e.g., `FPS`, `WJmp99`, or `--no-impulse-gate`).

Dump format, for other dumpers: little-endian `u32 n_modes, n_frames, n_leds`;
then per mode `u32 name_len, u32 fps_x10`, the name bytes, and `n_frames`
pairs of `n_leds*3` smooth RGB bytes and `n_leds*3` wire RGB bytes.

---

## 5. Two-step software-vs-hardware flash triage

When a user reports random white flashes or pixel glitches on physical LEDs,
**do not guess** between color math and signal integrity — isolate in two
minutes:

1. **Step 1 — Audit the rendered frame buffer on host (`MaxStep1f`):**
   Run `scripts/flow_analyzer.py` on the exact modes and parameters running on
   the board.
   - If `MaxStep1f > 15` (e.g., `+211` LSB in `HeartbeatRipples::drop()`), you
     found a **software impulse bug**. Fix the renderer first.
2. **Step 2 — If software frames are 100% clean, suspect wire-level timing /
   ISR contention:**
   - On Wi-Fi-active ESP32 boards, random single-frame white flashes on long
     WS2812B strips are the classic signature of an **RMT TX buffer underrun**
     (stretched high pulse decoded as `11111111` = white).
   - Check the active bus (`fl::Bus::RMT` vs `fl::Bus::FLEX_IO` (PARLIO on C6/H2) vs `fl::Bus::SPI`)
     and RMT memory-block allocation (single-strip ESP32-C3/C6/H2 needs `2x` =
     `96` words / `60 us` half-buffer under Wi-Fi, landed in FastLED#5706 /
     PR #5710).
   - Validate wire integrity directly on bench hardware via `bash autoresearch`
     loopback with active Wi-Fi traffic — never assume a software color fix
     alone cured a hardware underrun (FlowRing had **both** stacked together).
