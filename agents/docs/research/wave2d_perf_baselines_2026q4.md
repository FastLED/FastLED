# Wave2D performance baselines, 2026 Q4

Baselines for `WaveSimulation2D_Real::update()` on real boards (FastLED#3113).
Compare a change against these numbers on the same board. On the ESP32-C6, judge
it by instruction count, because wall time moves with code layout.

All runs: grids in internal RAM (the default), full duplex, a checkerboard start
state, 100 timed updates, three runs per row. Kernel arithmetic does not depend
on the cell values, apart from predictable branches.

## ESP32-C6, 160 MHz, scalar kernel

Built from master `011487f094` plus the instruction counter in `wave2dPerf`.
The three runs agreed within 0.01%, and their instruction counts were equal.

| Grid | Stencil | µs per update | µs per cell | Instructions per update | Instructions per cell | IPC |
|---|---|---|---|---|---|---|
| 16x16 | 5-point | 93.5 | 0.365 | 12,030 | 47.0 | 0.81 |
| 16x16 | 9-point | 299.3 | 1.169 | 32,638 | 127.5 | 0.69 |
| 32x32 | 5-point | 340.8 | 0.333 | 43,390 | 42.4 | 0.80 |
| 32x32 | 9-point | 1,163.2 | 1.136 | 126,369 | 123.4 | 0.68 |
| 64x64 | 5-point | 1,299.4 | 0.317 | 165,025 | 40.3 | 0.80 |
| 64x64 | 9-point | 4,587.7 | 1.120 | 496,394 | 121.2 | 0.68 |

The 9-point stencil needs three times the instructions of the 5-point one.

## ESP32-S3, 240 MHz, PIE kernel

Chip revision v0.2, environment `esp32s3_opi_psram8`, built from `6b1f83ae5e`
(FastLED#5791, the PIE kernel). The three runs agreed within 0.1%. There is no
instruction counter for Xtensa in FastLED.

| Grid | Stencil | µs per update | µs per cell |
|---|---|---|---|
| 16x16 | 5-point | 32.4 | 0.127 |
| 16x16 | 9-point | 43.7 | 0.171 |
| 32x32 | 5-point | 83.8 | 0.082 |
| 32x32 | 9-point | 119.0 | 0.116 |
| 64x64 | 5-point | 245.2 | 0.060 |
| 64x64 | 9-point | 366.1 | 0.089 |

Wider rows cost less per cell, because each row has a fixed set-up cost.

## Can the numbers be trusted?

| Probe | Limit in #3113 | ESP32-C6 | ESP32-S3 |
|---|---|---|---|
| Repeat spread, 8 x 50 updates | under 5% | 0.005% | 0.04% |
| `memcpy`, 4 KB in internal RAM | C6 140, S3 175 MB/s or more | 222 MB/s | 359 MB/s |
| `nop` loop, cycles per pass | 1.0 to 2.5 | 3.0 | 5.0 |

The repeat spreads were computed with an older square root that came out too
large for small values, so the real spreads are smaller still.

The `nop` limit is missed on both chips. The probe times a whole loop pass, which
has an add and a branch beside the `nop`, so it cannot reach the limit. On the C6
the timer and the cycle counter agree on the wave updates to within 1%, so the
clock is not the cause.

`loads_only` is not a memory floor and is left out of the tables. It reads every
cell through the bounds-checked `geti16()`, and on the ESP32-S3 it takes longer
(0.193 µs per cell) than the full update.

## Not measured

- ESP32-P4 and Teensy 4: no board was available.
- ESP32-S3 with the grids in PSRAM: `wave2dPerf` has no switch for it.

## Repeat it

`bash autoresearch <board> --perf-wave2d 64x64`. It runs the probes, then both
stencils, and prints `cycles_per_update` and `instructions_per_update` where the
chip has a counter (ESP32-C3, C6, H2).
