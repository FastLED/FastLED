#pragma once

// IWYU pragma: private

/// @file wave_simd_neon.hpp
/// AArch64 Advanced SIMD backend for the 2D wave row kernel. See
/// platforms/wave_simd.h for the contract.
///
/// AArch64 only: the pairwise add, the high-half multiply and the vector
/// divide used here do not exist on ARMv7-A NEON.

#if defined(__aarch64__) && defined(__ARM_NEON)

// IWYU pragma: begin_keep
#include <arm_neon.h>
// IWYU pragma: end_keep

#include "fl/stl/compiler_control.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"

#define FL_WAVE_SIMD_HAS_128 1

namespace fl {
namespace wave_detail {

/// AArch64 NEON: 8 x i16 per register. Vec is the i16 view; 32-bit lanes are
/// reinterpreted, which is free.
struct WaveSimd128 {
    using Vec = int16x8_t;
    enum : fl::size { kLanes16 = 8 };

    FASTLED_FORCE_INLINE static Vec load(const i16* ptr) FL_NO_EXCEPT {
        return vld1q_s16(ptr);
    }
    FASTLED_FORCE_INLINE static void store(i16* ptr, Vec v) FL_NO_EXCEPT {
        vst1q_s16(ptr, v);
    }
    FASTLED_FORCE_INLINE static Vec set1I16(i16 v) FL_NO_EXCEPT {
        return vdupq_n_s16(v);
    }
    FASTLED_FORCE_INLINE static Vec set1I32(i32 v) FL_NO_EXCEPT {
        return vreinterpretq_s16_s32(vdupq_n_s32(v));
    }
    FASTLED_FORCE_INLINE static Vec zipLo(Vec a, Vec b) FL_NO_EXCEPT {
        return vzip1q_s16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec zipHi(Vec a, Vec b) FL_NO_EXCEPT {
        return vzip2q_s16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec madd(Vec a, Vec b) FL_NO_EXCEPT {
        return vreinterpretq_s16_s32(
            vpaddq_s32(vmull_s16(vget_low_s16(a), vget_low_s16(b)),
                       vmull_high_s16(a, b)));
    }
    FASTLED_FORCE_INLINE static Vec addI32(Vec a, Vec b) FL_NO_EXCEPT {
        return vreinterpretq_s16_s32(
            vaddq_s32(vreinterpretq_s32_s16(a), vreinterpretq_s32_s16(b)));
    }
    FASTLED_FORCE_INLINE static Vec sra15I32(Vec a) FL_NO_EXCEPT {
        return vreinterpretq_s16_s32(
            vshrq_n_s32(vreinterpretq_s32_s16(a), 15));
    }
    FASTLED_FORCE_INLINE static Vec bitAnd(Vec a, Vec b) FL_NO_EXCEPT {
        return vandq_s16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec packSatI32(Vec lo, Vec hi) FL_NO_EXCEPT {
        return vqmovn_high_s32(vqmovn_s32(vreinterpretq_s32_s16(lo)),
                               vreinterpretq_s32_s16(hi));
    }
    FASTLED_FORCE_INLINE static Vec maxI16(Vec a, Vec b) FL_NO_EXCEPT {
        return vmaxq_s16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec div6I32(Vec a) FL_NO_EXCEPT {
        return vreinterpretq_s16_s32(vcvtq_s32_f32(vdivq_f32(
            vcvtq_f32_s32(vreinterpretq_s32_s16(a)), vdupq_n_f32(6.0f))));
    }
};

}  // namespace wave_detail
}  // namespace fl

#endif  // __aarch64__ && __ARM_NEON
