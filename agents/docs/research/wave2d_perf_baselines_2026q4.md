# Wave2D performance baselines, 2026 Q4

Baselines for `WaveSimulation2D_Real::update()` on real boards (FastLED#3113).
Compare a change against these numbers on the same board. On the ESP32-C6, judge
it by instruction count, because wall time moves with code layout.

All runs: full duplex, a checkerboard start state, 100 timed updates (fewer for
the largest grids). Kernel arithmetic does not depend on the cell values, apart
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
128x128 grid. "PIE" is this branch with FastLED#5791 merged, "scalar" is without.

Smaller grids with the PIE kernel, default storage: 16x16 takes 32.4 (5-point)
and 43.7 (9-point), 32x32 takes 83.8 and 119.0. Wider rows cost less per cell,
because each row has a fixed set-up cost.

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

`bash autoresearch <board> --perf-wave2d 64x64` runs the probes, then both
stencils. For one case, send the `wave2dPerf` RPC with `storage` set to
`default`, `internal` or `psram`. It returns `out_of_memory` when the grids do
not fit and `duration_budget_exceeded` when the run would block for more than 3 s.
