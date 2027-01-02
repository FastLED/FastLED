# Visual analysis of a sketch

Load this to judge how a sketch looks and moves, or to prove that a visual
change worked. A passing build says nothing about looks, and one screenshot says
nothing about motion. Use three kinds of evidence, in this order:

| Question | Tool | Time |
|---|---|---|
| Does it render, and is the layout right? | FastLED CLI screenshots | about 12 s for 6 frames |
| How does it move? | space-time image from `frame_dump.py` | about 4 s for 10 modes |
| Is it within the comfort band? | `flow_analyzer.py` on the same dump | seconds |

Times are from FlowRing (457 LEDs) on a desktop with a warm build.

Use these tools. Do not write your own dumper or screenshot script.

Run every command from the repository root. `out/` below stands for any scratch
folder outside the sketch folder. Create it first (`mkdir -p out`) and never
commit what is in it.

## 1. Screenshots with the FastLED CLI

```bash
uv run fastled examples/<Sketch> --test --no-interactive \
  --test-wait-secs 2 --test-interval-secs 1 --test-count 6 \
  --test-screenshot "out/<Sketch>-{n:03}.png" \
  --test-log out/<Sketch>.log --test-exit-on-error
```

It compiles the sketch, renders it in the real viewer, saves the frames and
exits. Exit codes: `0` success; `1` compile, viewer or file error; `2` page
error (only with `--test-exit-on-error`); `124` total timeout; `125` the page
never became ready; `130` interrupted.

- **Check that the PNG files exist.** `--serve-dir` with `--test` can exit `0`
  without saving any image. Pass the sketch folder, as above, and let the CLI
  compile it.
- Do not add `--fastled-path .`. From the repository root the CLI already builds
  against this checkout, and on some hosts the option fails with "uv completed
  but did not provide python".
- The log holds the sketch's own output and the browser's errors. Read it when a
  frame is black. The CLI appends to it, so delete the old log first.
- Shrink images before you open them. 300 px wide is enough to judge layout.

Screenshots answer: is anything lit, is the screen map right, are the colours
plausible, is the UI complete. They do not answer: is it smooth, is it too fast,
does it flash. The interval between captures is a target, not exact, so never
measure speed from them.

## 2. Space-time images

`frame_dump.py` runs the sketch on the host with a fake clock and samples what
the LEDs show at a fixed frame rate. The sketch must be under `examples/`. Build it
once, then dump. Rebuild with the same command after any library edit:

```bash
bash test --examples <Sketch> --full
uv run --no-sync python .agents/skills/sketch-editing/scripts/frame_dump.py <Sketch> out/<Sketch>.bin \
  --fps 60 --warmup 12 --seconds 8 --png-dir out/flow \
  --mode "Calm=mood.setSelectedIndex(0); reactivity = 0.0f;" \
  --mode "Calm with sound=mood.setSelectedIndex(0);"
```

`--warmup` and `--seconds` are in seconds of sketch time. The warm-up is run
but not recorded.

A mode is `NAME=CODE`. Everything after the first `=` is C++ that runs once
after `setup()`. It can use the sketch's globals, so it can set any UI control.
`mood` and `reactivity` above are FlowRing's globals. Use the names in your
sketch. Without `--mode` the tool records the sketch as it starts, as one mode
named after the sketch.

`--png-dir` gets one PNG per mode, named after the mode with every character
that is not a letter or digit replaced by `_` (`Calm_with_sound.png`). Each PNG
has one column per LED and one row per frame, with time running down:

| You see | It means |
|---|---|
| Sloped bands | Motion. The closer a band is to horizontal, the faster it moves |
| Vertical bands | Light that stays in place |
| Bands that fade in and out without a slope | Breathing, not flowing |
| A thin horizontal line or dash | A jump in a single frame: a flash or an impulse. It is as wide as the LEDs that jumped |
| A zigzag | Motion that bounces back, as in Cylon |
| Many thin, broken streaks | Fast sparks or flicker, as in Fire2012 |
| One flat colour | Saturated or frozen. The effect has lost its content |
| A break at a fixed column | A seam, or the join between two strips |

Settings that change the result:

- **`--fps`: use the rate measured on the target board**, not the preview's.
- **`--warmup`: longer than the longest crossfade or start-up fade.** The
  default is 4 s. FlowRing crossfades for 4.5 s. With a 4 s warm-up the dump
  contained the fade and the numbers described two moods at once.
- **Sound: measure every mode silent and with sound.** In FlowRing all ten moods
  stay below the speed and impulse limits when silent. With the built-in song,
  five of the ten exceed one of them.

Limits:

- Linux and macOS hosts only. Windows exits before compiling.
- `showColor()` and `clear(true)` stop with an error because the host event
  does not expose their output colour. Fill the LED buffer and call `show()`.
- The LED count must stay fixed during recording.
- It records the 8-bit buffer given to FastLED, before FastLED's own brightness,
  correction and dithering. A sketch that does its own dithering, such as
  FlowRing, is recorded after that dithering.
- It writes the same bytes as the "smooth" and the "wire" frame. `WJmp99`
  therefore describes that buffer, not what FastLED's dithering puts on the wire.
- It cannot show signal faults on a real strip, and it does not measure the
  board's frame rate.
- Several strips are recorded side by side, in the order the sketch added them.
- Time is simulated. One `loop()` takes at least the frame time set by `--fps`,
  and longer if the sketch calls `delay()`. A `show()` costs the WS2812 wire
  time of the longest strip, about 30 us per LED plus 0.3 ms reset. This
  models parallel outputs; serial outputs take longer. Clock reads advance
  by 1 us to let refresh waits finish. Delay advances pump tasks each simulated
  millisecond, and tasks also run once per loop. Sampling stays at `--fps`,
  so a sketch that updates more slowly has repeated rows.
- A mode must finish within 60 s of real time. A sketch that never calls
  `FastLED.show()`, or that waits on real time or input, fails with a message.

## 3. Numbers

```bash
uv run python .agents/skills/sketch-editing/scripts/flow_analyzer.py out/<Sketch>.bin \
  --leds-per-meter 60 --strict
```

Pass the real strip density. Add `--visible-leds <M>` only when the visible LEDs
are the first `M` of the dump. With `--strict` the exit code is `1` unless every
mode is `FLOWING`.

The comfort band and every metric are explained in
`perf-and-perceptual-flow.md`, section 3. The band describes calm, ambient
effects. Fire2012, Cylon and Pride2015 all fail it and are not broken, so decide
which metrics apply before you start tuning. For an effect that flashes on
purpose, add `--no-impulse-gate`.

Read the numbers together with the image:

- **`v(in/s)` is unreliable on a nearly flat image.** It looks for the shift
  that best matches two frames, and a flat field matches at any shift.
  FlowRing's Ink in Water reports 9.4 in/s with sound while its image is almost
  solid red.
- `RevHz` near 0 with a high `MeanL` is the sign of that saturation.
- `MaxStep1f` above 15 appears in the image as a horizontal line or dash. Find
  it to find the moment.

## 4. The loop

1. Dump and analyse **before** you change anything, and keep the files.
2. Change one thing.
3. Dump again with the same options and compare both the image and the numbers.
4. When both agree, look at the live preview, and then at the real strip if there
   is one. The developer's eye overrides every metric.

Report the before and after numbers, the options used, and what the image shows.
Say which of these steps you did not do.
