// AutoResearchSimdScalar.h - Vector code against plain scalar code on the device
//
// Correctness: every byte pair through the u8x16 operations, their load and
// store at every alignment, and the 2D wave row kernel against its scalar
// reference. On the ESP32-S3 also two tasks that preempt each other on one core,
// because FreeRTOS saves the PIE registers lazily and QEMU does not model that.
//
// Speed: memory-to-memory time of each operation beside a scalar loop. Wave
// speed is measured by the wave2dPerf RPC.

#pragma once

#include <FastLED.h>
#include "fl/math/simd.h"
#include "fl/math/wave/wave_row_kernel.h"
#include "fl/stl/align.h"
#include "fl/stl/chrono.h"
#include "fl/stl/json.h"
#include "fl/stl/unique_ptr.h"
#include "platforms/esp/is_esp.h"  // ok platform headers - ESP32-S3 gate

#if defined(FL_IS_ESP_32S3)
#include "freertos/FreeRTOS.h"  // ok platform headers - PIE state across tasks
#include "freertos/task.h"      // ok platform headers - PIE state across tasks
#endif

namespace autoresearch {
namespace simd_check {

// One vector operation and its scalar definition.
#define FL_SIMD_SCALAR_OP(NAME, SCALAR)                                       \
    struct Vs_##NAME {                                                        \
        static void vec(const fl::u8* a, const fl::u8* b, fl::u8* out) {      \
            fl::simd::store_u8_16(                                            \
                out, fl::simd::NAME(fl::simd::load_u8_16(a),                  \
                                    fl::simd::load_u8_16(b)));                \
        }                                                                     \
        static fl::u8 scalar(int a, int b) {                                  \
            return static_cast<fl::u8>(SCALAR);                               \
        }                                                                     \
    };

FL_SIMD_SCALAR_OP(add_sat_u8_16, a + b > 255 ? 255 : a + b)
FL_SIMD_SCALAR_OP(sub_sat_u8_16, a > b ? a - b : 0)
FL_SIMD_SCALAR_OP(min_u8_16, a < b ? a : b)
FL_SIMD_SCALAR_OP(max_u8_16, a > b ? a : b)
FL_SIMD_SCALAR_OP(and_u8_16, a & b)
FL_SIMD_SCALAR_OP(or_u8_16, a | b)
FL_SIMD_SCALAR_OP(xor_u8_16, a ^ b)
FL_SIMD_SCALAR_OP(andnot_u8_16, ~a & b)
#undef FL_SIMD_SCALAR_OP

struct Vs_scale_u8_16 {
    static void vec(const fl::u8* a, const fl::u8* b, fl::u8* out) {
        fl::simd::store_u8_16(
            out, fl::simd::scale_u8_16(fl::simd::load_u8_16(a), b[0]));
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
            Op::vec(a + 1, b + 1, out + 1);
            for (int i = 1; i <= 16; i++) {
                if (out[i] != Op::scalar(a[i], b[i])) return false;
            }
        }
    }
    return true;
}

inline bool test_every_pair_add_sat() { return everyBytePair<Vs_add_sat_u8_16>(); }
inline bool test_every_pair_sub_sat() { return everyBytePair<Vs_sub_sat_u8_16>(); }
inline bool test_every_pair_min() { return everyBytePair<Vs_min_u8_16>(); }
inline bool test_every_pair_max() { return everyBytePair<Vs_max_u8_16>(); }
inline bool test_every_pair_bitwise() {
    return everyBytePair<Vs_and_u8_16>() && everyBytePair<Vs_or_u8_16>() &&
           everyBytePair<Vs_xor_u8_16>() && everyBytePair<Vs_andnot_u8_16>();
}
inline bool test_every_pair_scale() { return everyBytePair<Vs_scale_u8_16, true>(); }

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
        static const fl::i16 kCourant[] = {0, 1, 5242, 16383};
        static const fl::i16 kDecay[] = {0, 16383, 32255, 32767};
        for (int i = 0; i < kCells; i++) {
            above[i] = cell();
            curr[i] = cell();
            below[i] = cell();
            want[i] = got[i] = cell();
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
        fl::wave_detail::updateWaveRow(wave);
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

#if defined(FL_IS_ESP_32S3)
struct SimdTaskState {
    volatile fl::u32 rows = 0;
    volatile bool ok = true;
    volatile bool stop = false;
    volatile bool done = false;
    WaveRowCheck check;
};

inline void simdBackgroundTask(void* arg) {
    SimdTaskState* s = static_cast<SimdTaskState*>(arg);
    while (!s->stop) {
        if (!s->check.row(100, (s->rows & 1) != 0)) s->ok = false;
        s->rows = s->rows + 1;
    }
    s->done = true;
    vTaskDelete(nullptr);
}

// Two equal-priority tasks on one core, time-sliced in the middle of rows.
inline bool test_simd_state_across_tasks() {
    auto background = fl::make_unique<SimdTaskState>();
    auto check = fl::make_unique<WaveRowCheck>();
    if (!background || !check) return false;
    if (xTaskCreatePinnedToCore(simdBackgroundTask, "simd_bg", 4096,
                                background.get(), uxTaskPriorityGet(nullptr),
                                nullptr, xPortGetCoreID()) != pdPASS) {
        return false;
    }
    check->seed = 99;
    bool ok = true;
    int switches = 0;
    const fl::u32 start = fl::millis();
    while (fl::millis() - start < 500) {
        const fl::u32 before = background->rows;
        if (!check->row(100, (switches & 1) != 0)) ok = false;
        if (background->rows != before) switches++;
    }
    background->stop = true;
    while (!background->done) vTaskDelay(1);
    vTaskDelay(2);  // let the task leave its stack
    return ok && background->ok && switches > 20;
}
#endif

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
        for (int i = 0; i < 256; i += 16) Op::vec(a + i, b + i, r + i);
        sink = r[(n * 5) & 255];
    }
    const fl::u32 t1 = fl::micros();
    for (int n = 0; n < iters; n++) {
        a[n & 255] = static_cast<fl::u8>(n);
        for (int i = 0; i < 256; i++) r[i] = Op::scalar(a[i], b[i]);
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
struct Vs_xor_u32_4 {
    static void vec(const fl::u8* a, const fl::u8* b, fl::u8* out) {
        const fl::u32* wa = reinterpret_cast<const fl::u32*>(a);  // ok reinterpret cast - aligned bench buffer
        const fl::u32* wb = reinterpret_cast<const fl::u32*>(b);  // ok reinterpret cast - aligned bench buffer
        fl::u32* wo = reinterpret_cast<fl::u32*>(out);  // ok reinterpret cast - aligned bench buffer
        fl::simd::store_u32_4(wo, fl::simd::xor_u32_4(fl::simd::load_u32_4(wa),
                                                      fl::simd::load_u32_4(wb)));
    }
    static fl::u8 scalar(int a, int b) { return static_cast<fl::u8>(a ^ b); }
};

inline fl::json runVectorVsScalarBenchmark(int iters) {
    fl::json out = fl::json::object();
    benchVectorVsScalar<Vs_add_sat_u8_16>(out, "add_sat_u8_16", iters);
    benchVectorVsScalar<Vs_sub_sat_u8_16>(out, "sub_sat_u8_16", iters);
    benchVectorVsScalar<Vs_min_u8_16>(out, "min_u8_16", iters);
    benchVectorVsScalar<Vs_max_u8_16>(out, "max_u8_16", iters);
    benchVectorVsScalar<Vs_and_u8_16>(out, "and_u8_16", iters);
    benchVectorVsScalar<Vs_andnot_u8_16>(out, "andnot_u8_16", iters);
    benchVectorVsScalar<Vs_scale_u8_16>(out, "scale_u8_16", iters);
    benchVectorVsScalar<Vs_xor_u32_4>(out, "xor_u32_4", iters);
    return out;
}

}  // namespace simd_check
}  // namespace autoresearch
