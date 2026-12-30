// AutoResearchSimdScalar.h - Vector code against plain scalar code on the device
//
// Correctness: every byte pair through the u8x16 operations, their load and
// store at every alignment, and the 2D wave row kernel against its scalar
// reference. Two tasks also run the kernel on one core, because an RTOS may save
// the vector registers lazily (the ESP32-S3 does, and QEMU does not model it).
//
// Speed: memory-to-memory time of each operation beside a scalar loop. Wave
// speed is measured by the wave2dPerf RPC.

#pragma once

#include <FastLED.h>
#include "fl/math/simd.h"
#include "fl/math/wave/wave_row_kernel.h"
#include "fl/stl/align.h"
#include "fl/stl/atomic.h"
#include "fl/stl/chrono.h"
#include "fl/stl/json.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/span.h"
#include "fl/stl/unique_ptr.h"
#include "fl/task/task.h"
#include "platforms/is_platform.h"

namespace autoresearch {
namespace simd_check {

// The 16 bytes of one vector.
using Vec16 = fl::span<fl::u8, 16>;
using ConstVec16 = fl::span<const fl::u8, 16>;

// One vector operation and its scalar definition. In a longer buffer, byte i of
// the vector operation uses b[i & kScalarMask].
#define FL_SIMD_SCALAR_OP(TYPE, NAME, SCALAR)                                 \
    struct TYPE {                                                             \
        static constexpr int kScalarMask = 255;                               \
        static void vec(ConstVec16 a, ConstVec16 b, Vec16 out) {              \
            fl::simd::store_u8_16(                                            \
                out.data(),                                                   \
                fl::simd::NAME(fl::simd::load_u8_16(a.data()),                \
                               fl::simd::load_u8_16(b.data())));              \
        }                                                                     \
        static fl::u8 scalar(int a, int b) {                                  \
            return static_cast<fl::u8>(SCALAR);                               \
        }                                                                     \
    };

FL_SIMD_SCALAR_OP(VsAddSatU8x16, add_sat_u8_16, a + b > 255 ? 255 : a + b)
FL_SIMD_SCALAR_OP(VsSubSatU8x16, sub_sat_u8_16, a > b ? a - b : 0)
FL_SIMD_SCALAR_OP(VsMinU8x16, min_u8_16, a < b ? a : b)
FL_SIMD_SCALAR_OP(VsMaxU8x16, max_u8_16, a > b ? a : b)
FL_SIMD_SCALAR_OP(VsAndU8x16, and_u8_16, a & b)
FL_SIMD_SCALAR_OP(VsOrU8x16, or_u8_16, a | b)
FL_SIMD_SCALAR_OP(VsXorU8x16, xor_u8_16, a ^ b)
FL_SIMD_SCALAR_OP(VsAndnotU8x16, andnot_u8_16, ~a & b)
#undef FL_SIMD_SCALAR_OP

struct VsScaleU8x16 {
    static constexpr int kScalarMask = 0xF0;  // one factor per vector
    static void vec(ConstVec16 a, ConstVec16 b, Vec16 out) {
        fl::simd::store_u8_16(
            out.data(),
            fl::simd::scale_u8_16(fl::simd::load_u8_16(a.data()), b[0]));
    }
    static fl::u8 scalar(int a, int b) {
        return static_cast<fl::u8>((a * b) >> 8);
    }
};

// Every (a, b) pair. `kSameB` is for scale, which takes one b per vector.
template <typename Op, bool kSameB = false>
inline bool everyBytePair() {
    fl::u8 a[17], b[17], out[17];
    for (int hi = 0; hi < 256; hi++) {
        for (int base = 0; base < 256; base += 16) {
            // Offset 1: callers may pass unaligned pointers. Rotating the lanes
            // by `hi` puts each value in every lane.
            for (int i = 0; i < 16; i++) {
                const int moving = base + ((i + hi) & 15);
                a[i + 1] = static_cast<fl::u8>(kSameB ? moving : hi);
                b[i + 1] = static_cast<fl::u8>(kSameB ? hi : moving);
            }
            Op::vec(ConstVec16(a + 1, 16), ConstVec16(b + 1, 16),
                    Vec16(out + 1, 16));
            for (int i = 1; i <= 16; i++) {
                if (out[i] != Op::scalar(a[i], b[i])) return false;
            }
        }
    }
    return true;
}

inline bool test_every_pair_add_sat() { return everyBytePair<VsAddSatU8x16>(); }
inline bool test_every_pair_sub_sat() { return everyBytePair<VsSubSatU8x16>(); }
inline bool test_every_pair_min() { return everyBytePair<VsMinU8x16>(); }
inline bool test_every_pair_max() { return everyBytePair<VsMaxU8x16>(); }
inline bool test_every_pair_bitwise() {
    return everyBytePair<VsAndU8x16>() && everyBytePair<VsOrU8x16>() &&
           everyBytePair<VsXorU8x16>() && everyBytePair<VsAndnotU8x16>();
}
inline bool test_every_pair_scale() { return everyBytePair<VsScaleU8x16, true>(); }

// Load and store at all 16 alignments. The store must leave its neighbours alone.
inline bool test_load_store_every_alignment() {
    FL_ALIGNAS(16) fl::u8 src[48];
    FL_ALIGNAS(16) fl::u8 dst[48];
    for (int i = 0; i < 48; i++) src[i] = static_cast<fl::u8>(i * 5 + 1);
    for (int from = 0; from < 16; from++) {
        for (int to = 0; to < 16; to++) {
            for (int i = 0; i < 48; i++) dst[i] = 0xEE;
            fl::simd::store_u8_16(dst + to, fl::simd::load_u8_16(src + from));
            for (int i = 0; i < 48; i++) {
                const bool inside = i >= to && i < to + 16;
                if (dst[i] != (inside ? src[from + i - to] : 0xEE)) return false;
            }
        }
    }
    return true;
}

struct WaveRowCheck {
    static constexpr int kMaxWidth = 100;
    static constexpr int kCells = kMaxWidth + 2 + 8;
    FL_ALIGNAS(16) fl::i16 above[kCells];
    FL_ALIGNAS(16) fl::i16 curr[kCells];
    FL_ALIGNAS(16) fl::i16 below[kCells];
    FL_ALIGNAS(16) fl::i16 want[kCells];
    FL_ALIGNAS(16) fl::i16 got[kCells];
    fl::i16 old[kCells];  // `got` before the update
    fl::u32 seed = 0x3107;

    fl::u32 random() {
        seed = seed * 1664525u + 1013904223u;
        return seed >> 16;
    }
    fl::i16 cell() {
        const fl::u32 r = random();
        if ((r & 3) == 0) return (r & 4) ? 32767 : -32768;
        return static_cast<fl::i16>(r);
    }
    // One random row, both ways. False on any difference, inside or outside it.
    bool row(int width, bool nine_point) {
        fl::wave_detail::WaveRow2D wave = prepare(width, nine_point);
        fl::wave_detail::updateWaveRow(wave);
        return matches();
    }
    // Fill a random row, compute it with the scalar code, and return it with
    // `got` as its output.
    fl::wave_detail::WaveRow2D prepare(int width, bool nine_point) {
        static const fl::i16 kCourant[] = {0, 1, 5242, 16383};
        static const fl::i16 kDecay[] = {0, 16383, 32255, 32767};
        for (int i = 0; i < kCells; i++) {
            above[i] = cell();
            curr[i] = cell();
            below[i] = cell();
            want[i] = got[i] = old[i] = cell();
        }
        const fl::u32 r = random();
        const fl::size n = static_cast<fl::size>(width) + 2;
        const int out_at = (r >> 6) & 7;
        fl::wave_detail::WaveRow2D wave = {
            fl::span<const fl::i16>(above + (r & 7), n),
            fl::span<const fl::i16>(curr + ((r >> 3) & 7), n),
            fl::span<const fl::i16>(below + ((r >> 9) & 7), n),
            fl::span<fl::i16>(want + out_at, n),
            kCourant[(r >> 12) & 3],
            kDecay[random() & 3],
            static_cast<fl::i16>((r & 0x8000) ? -32768 : 0),
            nine_point};
        fl::wave_detail::updateWaveRowScalar(wave);
        wave.next = fl::span<fl::i16>(got + out_at, n);
        return wave;
    }
    void restore() {
        for (int i = 0; i < kCells; i++) got[i] = old[i];
    }
    bool matches() const {
        for (int i = 0; i < kCells; i++) {
            if (want[i] != got[i]) return false;
        }
        return true;
    }
};

inline bool test_wave_row_vs_scalar() {
    auto check = fl::make_unique<WaveRowCheck>();
    if (!check) return false;
    for (int round = 0; round < 8; round++) {
        for (int width = 1; width <= WaveRowCheck::kMaxWidth; width++) {
            if (!check->row(width, false) || !check->row(width, true)) return false;
        }
    }
    return true;
}

// Whether this target runs coroutines at all (see platforms/coroutine.impl.cpp.hpp:
// the others get TaskCoroutineNull), and whether it preempts equal priorities.
#if defined(FL_IS_ESP32)  // ok platform specific - no capability macro says whether tasks run and preempt
constexpr bool kTasksRun = true;
constexpr bool kTasksPreempt = true;
#elif defined(FL_IS_WASM) || defined(FASTLED_STUB_IMPL) || defined(FL_IS_TEENSY_4X)
constexpr bool kTasksRun = true;
constexpr bool kTasksPreempt = false;
#else
constexpr bool kTasksRun = false;
constexpr bool kTasksPreempt = false;
#endif

struct SimdTaskState {
    static constexpr fl::u32 kMaxMs = 500;
    static constexpr fl::u32 kEnoughSwitches = 100;
    static constexpr int kCallsPerRow = 32;

    WaveRowCheck check[2];
    fl::atomic<fl::u32> calls[2];  // finished vector calls of each task
    fl::atomic<fl::u32> interrupted{0};
    fl::atomic<bool> ok{true};
    fl::atomic<bool> finished[2];

    // Repeat the vector call and count the calls during which the other task
    // finished one of its own, so that both used the vector registers.
    void run(int self) {
        WaveRowCheck& mine = check[self];
        const fl::u32 start = fl::millis();
        for (fl::u32 n = 0; fl::millis() - start < kMaxMs &&
                            interrupted.load() < kEnoughSwitches;
             n++) {
            fl::wave_detail::WaveRow2D wave = mine.prepare(100, (n & 1) != 0);
            for (int i = 0; i < kCallsPerRow; i++) {
                mine.restore();
                // Nothing but the vector call between the two loads.
                const fl::u32 before = calls[1 - self].load();
                fl::wave_detail::updateWaveRow(wave);
                const fl::u32 after = calls[1 - self].load();
                calls[self].fetch_add(1);
                if (after != before) interrupted.fetch_add(1);
                if (!mine.matches()) ok.store(false);
            }
        }
        finished[self].store(true);
    }
};

enum class SimdTaskResult { Passed, Failed, Skipped };

// Two equal-priority tasks on one core. *calls_interrupted counts the vector
// calls that a switch to the other task's vector code split in two. Without any
// the check proves nothing: that fails where tasks preempt each other and is
// skipped elsewhere. Takes at most about kMaxMs, or 2 s if a task hangs.
inline SimdTaskResult checkSimdStateAcrossTasks(fl::u32* calls_interrupted) {
    *calls_interrupted = 0;
    if (!kTasksRun) return SimdTaskResult::Skipped;
    auto state = fl::make_shared<SimdTaskState>();
    if (!state) return SimdTaskResult::Failed;
    state->check[1].seed = 99;
    fl::task::Handle tasks[2];
    for (int i = 0; i < 2; i++) {
        fl::task::CoroutineConfig config;
        config.func = [state, i]() { state->run(i); };
        config.name = "simd_check";
        config.core_id = 0;
        tasks[i] = fl::task::coroutine(config);
    }
    const fl::u32 start = fl::millis();
    while ((tasks[0].isRunning() || tasks[1].isRunning()) &&
           fl::millis() - start < 2000) {
        fl::delay(10);
    }
    // A task that could not be created never finishes.
    if (!state->finished[0].load() || !state->finished[1].load() ||
        !state->ok.load()) {
        return SimdTaskResult::Failed;
    }
    *calls_interrupted = state->interrupted.load();
    if (*calls_interrupted > 0) return SimdTaskResult::Passed;
    return kTasksPreempt ? SimdTaskResult::Failed : SimdTaskResult::Skipped;
}

// Time 256 bytes through one operation, vector and scalar, `iters` times.
template <typename Op>
inline void benchVectorVsScalar(fl::json& out, const char* name, int iters) {
    FL_ALIGNAS(16) fl::u8 a[256];
    FL_ALIGNAS(16) fl::u8 b[256];
    FL_ALIGNAS(16) fl::u8 r[256];
    for (int i = 0; i < 256; i++) {
        a[i] = static_cast<fl::u8>(i * 7);
        b[i] = static_cast<fl::u8>(i * 13 + 5);
    }
    volatile fl::u8 sink = 0;
    const fl::u32 t0 = fl::micros();
    for (int n = 0; n < iters; n++) {
        a[n & 255] = static_cast<fl::u8>(n);
        for (int i = 0; i < 256; i += 16) {
            Op::vec(ConstVec16(a + i, 16), ConstVec16(b + i, 16),
                    Vec16(r + i, 16));
        }
        sink = r[(n * 5) & 255];
    }
    const fl::u32 t1 = fl::micros();
    for (int n = 0; n < iters; n++) {
        a[n & 255] = static_cast<fl::u8>(n);
        for (int i = 0; i < 256; i++) {
            r[i] = Op::scalar(a[i], b[i & Op::kScalarMask]);
        }
        sink = r[(n * 5) & 255];
    }
    const fl::u32 t2 = fl::micros();
    (void)sink;
    fl::json entry = fl::json::object();
    entry.set("simd_us", static_cast<int64_t>(t1 - t0));
    entry.set("scalar_loop_us", static_cast<int64_t>(t2 - t1));
    out.set(name, entry);
}

// The u32x4 bitwise operations, on the same 256 bytes.
struct VsXorU32x4 {
    static constexpr int kScalarMask = 255;
    static void vec(ConstVec16 a, ConstVec16 b, Vec16 out) {
        const fl::u32* wa = reinterpret_cast<const fl::u32*>(a.data());  // ok reinterpret cast - aligned bench buffer
        const fl::u32* wb = reinterpret_cast<const fl::u32*>(b.data());  // ok reinterpret cast - aligned bench buffer
        fl::u32* wo = reinterpret_cast<fl::u32*>(out.data());  // ok reinterpret cast - aligned bench buffer
        fl::simd::store_u32_4(wo, fl::simd::xor_u32_4(fl::simd::load_u32_4(wa),
                                                      fl::simd::load_u32_4(wb)));
    }
    static fl::u8 scalar(int a, int b) { return static_cast<fl::u8>(a ^ b); }
};

inline fl::json runVectorVsScalarBenchmark(int iters) {
    fl::json out = fl::json::object();
    benchVectorVsScalar<VsAddSatU8x16>(out, "add_sat_u8_16", iters);
    benchVectorVsScalar<VsSubSatU8x16>(out, "sub_sat_u8_16", iters);
    benchVectorVsScalar<VsMinU8x16>(out, "min_u8_16", iters);
    benchVectorVsScalar<VsMaxU8x16>(out, "max_u8_16", iters);
    benchVectorVsScalar<VsAndU8x16>(out, "and_u8_16", iters);
    benchVectorVsScalar<VsAndnotU8x16>(out, "andnot_u8_16", iters);
    benchVectorVsScalar<VsScaleU8x16>(out, "scale_u8_16", iters);
    benchVectorVsScalar<VsXorU32x4>(out, "xor_u32_4", iters);
    return out;
}

}  // namespace simd_check
}  // namespace autoresearch
