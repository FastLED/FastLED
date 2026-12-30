/*
Wave-PDE-specific performance bench helpers. The wave simulator owns
this code; AutoResearch (or any other RPC layer) is an *external
binder* that calls into these helpers and translates results into its
preferred wire format. The simulator side does not know about RPC
topology, JSON, or any specific transport.

Used by meta #3113 — see `agents/docs/research/wave_pde_alternatives.md`
for the broader motivation. The RPC binder for these helpers lives in
`examples/AutoResearch/AutoResearchRemote.cpp`.
*/

#pragma once

#include "fl/math/math.h"
#include "fl/math/wave/wave_simulation_real.h"
#include "fl/stl/chrono.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"
#include "fl/stl/unique_ptr.h"
#include "fl/system/heap.h"
#include "fl/system/instruction_counter.h"
#include "platforms/cpu_frequency.h"

namespace fl {

namespace wave_perf {

// Result of a single-shot wave-PDE perf measurement.
struct WavePerfResult {
    bool success = false;
    const char* error = "";  // Set when success is false.
    // Bytes the simulation (grids and object) took from each heap; 0 where the
    // heap cannot be read.
    u32 sim_sram_bytes = 0;
    u32 sim_psram_bytes = 0;
    u32 total_us = 0;
    double us_per_update = 0.0;
    double us_per_cell_per_update = 0.0;
    double fps_at_one_update_per_frame = 0.0;
    // CPU cycles and retired instructions of one update(); 0 where the target
    // has no counter. Unlike time, instructions do not move with code layout.
    u32 cycles_per_update = 0;
    u32 instructions_per_update = 0;
};

// Result of a multi-repeat stability check.
struct WavePerfRepeatResult {
    bool success = false;
    const char* error = "";  // Set when success is false.
    u32 repeats = 0;
    double mean_us_per_update = 0.0;
    double std_dev_us_per_update = 0.0;
    double std_dev_pct = 0.0;
};

// Where the grids go. Default is what a sketch gets.
enum class GridStorage : u8 { Default, Internal, Psram };

// Longest time a bench may block. AutoResearch's loop watchdog resets the board
// after 5 s.
constexpr u32 kMaxBenchUs = 3000000;

// `spent_us`: what the bench has used so far, set-up and warm-up included.
inline bool fitsTimeBudget(u32 spent_us, u32 us_per_pass,
                           u32 passes) FL_NO_EXCEPT {
    return spent_us + static_cast<u64>(us_per_pass) * passes <= kMaxBenchUs;
}

// Bench config range gates. Tight enough to refuse pathological RPC
// payloads (e.g. accidentally requesting a 256-MB grid) without
// constraining real experiments.
inline bool isValidGrid(u32 W, u32 H) FL_NO_EXCEPT {
    return W >= 4 && H >= 4 && W <= 1024 && H <= 1024;
}
inline bool isValidIterations(u32 iterations) FL_NO_EXCEPT {
    return iterations >= 1 && iterations <= 100000;
}
inline bool isValidRepeats(u32 repeats) FL_NO_EXCEPT {
    return repeats >= 2 && repeats <= 64;
}

// Build a wave simulator seeded with a deterministic +/-0.5 checkerboard.
// Bench helpers below use this so every run starts from the same state.
// The +/-0.5 amplitude is deliberate — avoids the +/-1.0 float_to_fixed
// asymmetry noted in #3083's audit. Null when the grids do not fit in memory.
inline fl::unique_ptr<WaveSimulation2D_Real> makeBenchSim(
    u32 W, u32 H, LaplacianStencil stencil,
    GridStorage storage = GridStorage::Default) FL_NO_EXCEPT {
    using Sim = WaveSimulation2D_Real;
    fl::unique_ptr<Sim> sim;
    switch (storage) {
    case GridStorage::Default:
        sim = fl::make_unique<Sim>(W, H, 0.16f, 6.0f);
        break;
    case GridStorage::Internal:
        sim = fl::make_unique<Sim>(Sim::InternalStorage{}, W, H, 0.16f, 6.0f);
        break;
    case GridStorage::Psram:
        sim = fl::make_unique<Sim>(Sim::PsramStorage{}, W, H, 0.16f, 6.0f);
        break;
    }
    if (!sim || !sim->valid()) return nullptr;
    sim->setHalfDuplex(false);
    sim->setStencil(stencil);
    for (u32 y = 0; y < H; ++y) {
        for (u32 x = 0; x < W; ++x) {
            sim->setf(static_cast<fl::size>(x),
                      static_cast<fl::size>(y),
                      ((x + y) & 1u) ? -0.5f : 0.5f);
        }
    }
    sim->update();  // warm-up: prime caches, get past init quirks
    return sim;
}

// makeBenchSim(), and record in `r` what it took from each heap. PSRAM is a
// wish: without enough of it the grids go to internal RAM.
inline fl::unique_ptr<WaveSimulation2D_Real> makeMeasuredSim(
    u32 W, u32 H, LaplacianStencil stencil, GridStorage storage,
    WavePerfResult& r) FL_NO_EXCEPT {
    const HeapInfo before = getFreeHeap();
    auto sim = makeBenchSim(W, H, stencil, storage);
    if (!sim) {
        r.error = "out_of_memory";
        return sim;
    }
    const HeapInfo after = getFreeHeap();
    if (before.free_sram > after.free_sram) {
        r.sim_sram_bytes = static_cast<u32>(before.free_sram - after.free_sram);
    }
    if (before.free_psram > after.free_psram) {
        r.sim_psram_bytes = static_cast<u32>(before.free_psram - after.free_psram);
    }
    return sim;
}

// Smallest cycle and instruction count of one update() in `rounds` tries: an
// interrupt only ever adds. One counter serves both events, so each takes its
// own update.
inline void countUpdate(WaveSimulation2D_Real& sim, u32 rounds,
                        WavePerfResult& r) FL_NO_EXCEPT {
    if (!InstructionCounter::kSupported) {
        return;
    }
    const u32 cycles_per_us = cpuFrequencyHz() / 1000000u;
    // Instructions of a window with 0 or 1 updates in it. stop() needs the
    // length of the window, and reading the clock is counted too.
    const auto window = [&](u32 updates) -> u32 {
        const u32 t0 = fl::micros();
        InstructionCounter counter;
        counter.start();
        for (u32 i = 0; i < updates; ++i) {
            sim.update();
        }
        const u32 elapsed_us = fl::micros() - t0;
        return counter.stop(elapsed_us * cycles_per_us);
    };
    u32 empty = 0;
    for (u32 i = 0; i < rounds; ++i) {
        const u32 start = InstructionCounter::readCycles();
        sim.update();
        const u32 cycles = InstructionCounter::readCycles() - start;
        const u32 one = window(1);
        const u32 none = window(0);
        if (i == 0 || cycles < r.cycles_per_update) {
            r.cycles_per_update = cycles;
        }
        if (i == 0 || one < r.instructions_per_update) {
            r.instructions_per_update = one;
        }
        if (i == 0 || none < empty) {
            empty = none;
        }
    }
    r.instructions_per_update -= empty;
}

// Single-shot: time `iterations` calls to update() and report
// per-cell-per-update cost.
inline WavePerfResult runWavePerf(
    u32 W, u32 H, u32 iterations, LaplacianStencil stencil,
    GridStorage storage = GridStorage::Default) FL_NO_EXCEPT {
    WavePerfResult r;
    if (!isValidGrid(W, H) || !isValidIterations(iterations)) {
        r.error = "out_of_range";
        return r;
    }
    const u32 begin = fl::micros();
    auto sim = makeMeasuredSim(W, H, stencil, storage, r);
    if (!sim) {
        return r;
    }
    // Two updates each.
    constexpr u32 kCountRounds = InstructionCounter::kSupported ? 8 : 0;
    const u32 trial = fl::micros();
    sim->update();
    const u32 now = fl::micros();
    if (!fitsTimeBudget(now - begin, now - trial,
                        iterations + 2 * kCountRounds)) {
        r.error = "duration_budget_exceeded";
        return r;
    }
    const u32 t0 = fl::micros();
    for (u32 i = 0; i < iterations; ++i) {
        sim->update();
    }
    const u32 t1 = fl::micros();
    countUpdate(*sim, kCountRounds, r);
    r.success = true;
    r.total_us = t1 - t0;
    const double cells_per_update = static_cast<double>(W) * H;
    r.us_per_update = static_cast<double>(r.total_us)
                       / static_cast<double>(iterations);
    r.us_per_cell_per_update = r.us_per_update / cells_per_update;
    r.fps_at_one_update_per_frame = (r.us_per_update > 0.0)
        ? (1.0e6 / r.us_per_update) : 0.0;
    return r;
}

// Read every inner cell once per iteration into a volatile sink. This is not a
// memory floor for update(): the reads go through the bounds-checked geti16(),
// visit each cell once whatever the stencil, and write nothing. On an ESP32-S3
// it takes longer than the vector update().
inline WavePerfResult runWavePerfLoadsOnly(
    u32 W, u32 H, u32 iterations, LaplacianStencil stencil,
    GridStorage storage = GridStorage::Default) FL_NO_EXCEPT {
    WavePerfResult r;
    if (!isValidGrid(W, H) || !isValidIterations(iterations)) {
        r.error = "out_of_range";
        return r;
    }
    const u32 begin = fl::micros();
    auto sim = makeMeasuredSim(W, H, stencil, storage, r);
    if (!sim) {
        return r;
    }
    volatile fl::i32 sink = 0;
    const u32 t0 = fl::micros();
    for (u32 i = 0; i < iterations; ++i) {
        fl::i32 acc = 0;
        for (u32 y = 0; y < H; ++y) {
            for (u32 x = 0; x < W; ++x) {
                acc += sim->geti16(static_cast<fl::size>(x),
                                   static_cast<fl::size>(y));
            }
        }
        sink += acc;
        if (i == 0) {
            const u32 now = fl::micros();
            if (!fitsTimeBudget(now - begin, now - t0, iterations - 1)) {
                r.error = "duration_budget_exceeded";
                return r;
            }
        }
    }
    const u32 t1 = fl::micros();
    (void)sink;
    r.success = true;
    r.total_us = t1 - t0;
    const double cells_per_update = static_cast<double>(W) * H;
    r.us_per_update = static_cast<double>(r.total_us)
                       / static_cast<double>(iterations);
    r.us_per_cell_per_update = r.us_per_update / cells_per_update;
    r.fps_at_one_update_per_frame = (r.us_per_update > 0.0)
        ? (1.0e6 / r.us_per_update) : 0.0;
    return r;
}

// Repeat-stability: run `repeats` measurements of `runWavePerf` and
// report mean + std_dev_pct of us_per_update. Caller checks
// std_dev_pct < 5%; higher → IRQ noise or RPC framing jitter is
// contaminating the data, mark UNTRUSTED.
inline WavePerfRepeatResult runWavePerfRepeat(
    u32 W, u32 H, u32 iterations, u32 repeats,
    LaplacianStencil stencil) FL_NO_EXCEPT {
    WavePerfRepeatResult r;
    if (!isValidGrid(W, H) || !isValidIterations(iterations)
        || !isValidRepeats(repeats)) {
        r.error = "out_of_range";
        return r;
    }
    // Single sim reused across repeats — the warm-up cost is paid once
    // and each repeat measures steady-state cost.
    const u32 begin = fl::micros();
    auto sim = makeBenchSim(W, H, stencil);
    if (!sim) {
        r.error = "out_of_memory";
        return r;
    }
    const u32 trial = fl::micros();
    sim->update();
    const u32 now = fl::micros();
    if (!fitsTimeBudget(now - begin, now - trial, iterations * repeats)) {
        r.error = "duration_budget_exceeded";
        return r;
    }
    double sum = 0.0;
    double sum_sq = 0.0;
    for (u32 j = 0; j < repeats; ++j) {
        const u32 t0 = fl::micros();
        for (u32 i = 0; i < iterations; ++i) {
            sim->update();
        }
        const u32 t1 = fl::micros();
        const double us_per_update =
            static_cast<double>(t1 - t0) / static_cast<double>(iterations);
        sum += us_per_update;
        sum_sq += us_per_update * us_per_update;
    }
    const double mean = sum / static_cast<double>(repeats);
    const double variance = (sum_sq / static_cast<double>(repeats))
                          - (mean * mean);
    const double std_dev = variance > 0.0 ? fl::sqrt(variance) : 0.0;
    r.success = true;
    r.repeats = repeats;
    r.mean_us_per_update = mean;
    r.std_dev_us_per_update = std_dev;
    r.std_dev_pct = (mean > 0.0) ? (100.0 * std_dev / mean) : 0.0;
    return r;
}

}  // namespace wave_perf
}  // namespace fl
