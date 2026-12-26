# Wave2D performance baselines, 2026 Q4

Baselines for `WaveSimulation2D_Real::update()` on real boards and on a host
(FastLED#3113).
Compare a change against these numbers on the same board. On the ESP32-C6, judge
it by instruction count, because wall time moves with code layout.

All `update()` runs: full duplex and a checkerboard start state. Boards: 100 timed updates
(fewer for the largest grids). Kernel arithmetic does not depend on the cell values, apart
from predictable branches.

## ESP32-C6, 160 MHz, scalar kernel, internal RAM

Repeated runs agreed within 0.1%, and their instruction counts were equal.

| Grid | Stencil | µs per update | µs per cell | Instructions per update | Instructions per cell | IPC |
|---|---|---|---|---|---|---|
| 16x16 | 5-point | 93.5 | 0.365 | 12,031 | 47.0 | 0.81 |
| 16x16 | 9-point | 299.3 | 1.169 | 32,639 | 127.5 | 0.69 |
| 32x32 | 5-point | 340.7 | 0.333 | 43,375 | 42.4 | 0.80 |
| 32x32 | 9-point | 1,163.1 | 1.136 | 126,354 | 123.4 | 0.68 |
| 64x64 | 5-point | 1,299.1 | 0.317 | 164,978 | 40.3 | 0.80 |
| 64x64 | 9-point | 4,587.4 | 1.120 | 496,347 | 121.2 | 0.68 |

The 9-point stencil needs three times the instructions of the 5-point one.

## ESP32-S3, 240 MHz

Chip revision v0.2, environment `esp32s3_opi_psram8` (octal PSRAM). FastLED has
no instruction counter for Xtensa.

**The default grids are in PSRAM on this board.** `wave2dPerf` reports what
the simulation took from each heap: with `storage: "default"` a 64x64 one took
17,928 bytes of PSRAM and 112 of internal RAM, which is the object without grids. FastLED#3117 meant to
move them to internal RAM, but `fl::vector` allocates through `fl::Malloc`, which
tries PSRAM first on ESP32. `WaveSimulation2D_Real::InternalStorage` forces
internal RAM.

µs per update:

| Grid | Stencil | PIE, internal | PIE, PSRAM | Scalar, internal | Scalar, PSRAM |
|---|---|---|---|---|---|
| 64x64 | 5-point | 245 | 245 | 893 | 893 |
| 64x64 | 9-point | 366 | 366 | 2,759 | 2,759 |
| 128x128 | 5-point | 886 | 2,021 | 3,500 | 4,393 |
| 128x128 | 9-point | 1,370 | 2,390 | 10,967 | 11,725 |
| 200x200 | 5-point | does not fit | 5,108 | does not fit | 10,331 |
| 200x200 | 9-point | does not fit | 6,223 | not run | not run |

Up to 64x64 both grids fit in the cache and PSRAM costs nothing. At 128x128 it
makes the PIE kernel 2.3 times slower (5-point) or 1.7 times (9-point), and the
scalar kernel 1.26 or 1.07 times. A 64x64 panel with 2X super-sampling uses a
128x128 grid. "PIE" is the kernel of FastLED#5791, "scalar" is the build before it.

Smaller grids with the PIE kernel, default storage: 16x16 takes 32.4 (5-point)
and 43.7 (9-point), 32x32 takes 83.8 and 119.0. Wider rows cost less per cell,
because each row has a fixed set-up cost.

## Host reference, x86-64

AMD Threadripper 3990X, clang 21, release build (`-O3 -march=native`, AVX2).
µs per update, boundary handling included, best of 25 trials in each of 8 runs.
The median of the 8 runs is within 4% of the best one. "Scalar" is the same step
with `updateWaveRowScalar()`, which clang vectorises by itself in this build.
Both end in the same cells, bit for bit.

| Grid | 5-point, `update()` | 5-point, scalar | 9-point, `update()` | 9-point, scalar |
|---|---|---|---|---|
| 16x16 | 0.32 | 0.42 | 0.39 | 0.48 |
| 32x32 | 0.78 | 1.27 | 1.06 | 1.57 |
| 64x64 | 2.33 | 4.60 | 3.50 | 5.87 |
| 128x128 | 8.09 | 17.66 | 12.46 | 22.63 |
| 200x200 | 19.15 | 43.25 | 30.20 | 56.40 |

Use these numbers to compare changes on one host. They do not predict a board:
at 64x64 the 9-point stencil costs 1.5 times the 5-point one here and 3.5 times
on the ESP32-C6. For other build flags, without boundary handling, see
[wave_pde_alternatives.md](wave_pde_alternatives.md#host-simd-measurements-3106).

## Whole WaveFx frames

`WaveFx::draw()` with the default grayscale map: update, read the grid, write the
LEDs. "Cells" is one `getu8()` call per pixel, as before FastLED#3113; "rows" is
`getu8Row()`, which `WaveFx` uses now. Both write the same LED data. The kernel is
PIE on the ESP32-S3 (PSRAM board, default storage), scalar on the ESP32-C6 and
AVX2 on the host. Unlike the `update()` runs, these are half duplex and start
from one lit pixel. µs per frame:

| Target | Panel | 1X, cells | 1X, rows | 2X, cells | 2X, rows |
|---|---|---|---|---|---|
| ESP32-C6 | 16x16 | 480 | 292 | 2,919 | 2,558 |
| ESP32-C6 | 32x32 | 1,879 | 1,096 | 11,502 | 10,008 |
| ESP32-C6 | 64x64 | 7,442 | 4,310 | 45,467 | 39,491 |
| ESP32-S3 | 16x16 | 237 | 142 | 600 | 362 |
| ESP32-S3 | 32x32 | 888 | 505 | 2,169 | 1,203 |
| ESP32-S3 | 64x64 | 3,474 | 1,923 | 10,968 | 7,144 |
| Host | 64x64 | 64.5 | 44.4 | 110.3 | 78.2 |

At 1X the wave update is still the smaller part: 1.3 of 4.3 ms on the ESP32-C6
and 0.25 of 1.9 ms on the ESP32-S3 at 64x64. The rest reads the grid, looks up
the `XYMap` and writes the LEDs.

## Can the numbers be trusted?

| Probe | Limit in #3113 | ESP32-C6 | ESP32-S3 |
|---|---|---|---|
| Repeat spread, 8 x 50 updates | under 5% | 0.004% | under 0.05% |
| `memcpy`, 4 KB | C6 140, S3 175 MB/s or more | 222 MB/s | 359 MB/s |
| `nop` loop, cycles per pass | 1.0 to 2.5 | 3.0 | 5.0 |

The `nop` limit is missed on both chips. The probe times a whole loop pass, which
has an add and a branch beside the `nop`, so it cannot reach the limit. On the C6
the timer and the cycle counter agree on the wave updates to within 1%, so the
clock is not the cause. On the S3 the `memcpy` buffers come from the same
allocator and were most likely in PSRAM, behind the cache.

`loads_only` is not a memory floor and is left out of the tables. It reads every
cell through the bounds-checked `geti16()`, and on the ESP32-S3 it takes longer
(0.193 µs per cell) than the PIE update.

## Not measured

ESP32-P4 and Teensy 4: no board was available.

## Repeat it

Host: `bash profile wave2d_update --no-generate`.

`bash autoresearch <board> --perf-wave2d 64x64` runs the probes, then both
stencils. For one case, send the `wave2dPerf` RPC with `storage` set to
`default`, `internal` or `psram`. It returns `out_of_memory` when the grids do
not fit and `duration_budget_exceeded` when the run would block for more than 3 s.
For whole frames, send `waveFxPerf` with `W`, `H`, `frames` and `super_sample`.
