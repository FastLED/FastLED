#pragma once

// IWYU pragma: private

/// @file wave_simd_x86.hpp
/// SSE2 and AVX2 vector backends for the 2D wave row kernel. See
/// platforms/wave_simd.h for the contract.

#if defined(__x86_64__) || defined(_M_X64) || defined(__i386__) || defined(_M_IX86)

#include "platforms/shared/simd_x86.hpp"  // intrinsics + FASTLED_X86_HAS_*

#include "fl/stl/bit_cast.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"

#if FASTLED_X86_HAS_SSE2

#define FL_WAVE_SIMD_HAS_128 1

namespace fl {
namespace wave_detail {

/// SSE2: 8 x i16 per register.
struct WaveSimd128 {
    using Vec = __m128i;
    enum : fl::size { kLanes16 = 8 };

    FASTLED_FORCE_INLINE static Vec load(const i16* ptr) FL_NO_EXCEPT {
        return _mm_loadu_si128(fl::bit_cast_ptr<Vec>(ptr));
    }
    FASTLED_FORCE_INLINE static void store(i16* ptr, Vec v) FL_NO_EXCEPT {
        _mm_storeu_si128(fl::bit_cast_ptr<Vec>(ptr), v);
    }
    FASTLED_FORCE_INLINE static Vec set1I16(i16 v) FL_NO_EXCEPT {
        return _mm_set1_epi16(v);
    }
    FASTLED_FORCE_INLINE static Vec set1I32(i32 v) FL_NO_EXCEPT {
        return _mm_set1_epi32(v);
    }
    FASTLED_FORCE_INLINE static Vec zipLo(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm_unpacklo_epi16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec zipHi(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm_unpackhi_epi16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec madd(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm_madd_epi16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec addI32(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm_add_epi32(a, b);
    }
    FASTLED_FORCE_INLINE static Vec sra15I32(Vec a) FL_NO_EXCEPT {
        return _mm_srai_epi32(a, 15);
    }
    FASTLED_FORCE_INLINE static Vec bitAnd(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm_and_si128(a, b);
    }
    FASTLED_FORCE_INLINE static Vec packSatI32(Vec lo, Vec hi) FL_NO_EXCEPT {
        return _mm_packs_epi32(lo, hi);
    }
    FASTLED_FORCE_INLINE static Vec maxI16(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm_max_epi16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec div6I32(Vec a) FL_NO_EXCEPT {
        return _mm_cvttps_epi32(
            _mm_div_ps(_mm_cvtepi32_ps(a), _mm_set1_ps(6.0f)));
    }
};

#if FASTLED_X86_HAS_AVX2

#define FL_WAVE_SIMD_HAS_256 1

/// AVX2: 16 x i16 per register. zipLo/zipHi and packSatI32 all work within
/// 128-bit halves, so a zip followed by a pack restores the original order.
struct WaveSimd256 {
    using Vec = __m256i;
    enum : fl::size { kLanes16 = 16 };

    FASTLED_FORCE_INLINE static Vec load(const i16* ptr) FL_NO_EXCEPT {
        return _mm256_loadu_si256(fl::bit_cast_ptr<Vec>(ptr));
    }
    FASTLED_FORCE_INLINE static void store(i16* ptr, Vec v) FL_NO_EXCEPT {
        _mm256_storeu_si256(fl::bit_cast_ptr<Vec>(ptr), v);
    }
    FASTLED_FORCE_INLINE static Vec set1I16(i16 v) FL_NO_EXCEPT {
        return _mm256_set1_epi16(v);
    }
    FASTLED_FORCE_INLINE static Vec set1I32(i32 v) FL_NO_EXCEPT {
        return _mm256_set1_epi32(v);
    }
    FASTLED_FORCE_INLINE static Vec zipLo(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm256_unpacklo_epi16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec zipHi(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm256_unpackhi_epi16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec madd(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm256_madd_epi16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec addI32(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm256_add_epi32(a, b);
    }
    FASTLED_FORCE_INLINE static Vec sra15I32(Vec a) FL_NO_EXCEPT {
        return _mm256_srai_epi32(a, 15);
    }
    FASTLED_FORCE_INLINE static Vec bitAnd(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm256_and_si256(a, b);
    }
    FASTLED_FORCE_INLINE static Vec packSatI32(Vec lo, Vec hi) FL_NO_EXCEPT {
        return _mm256_packs_epi32(lo, hi);
    }
    FASTLED_FORCE_INLINE static Vec maxI16(Vec a, Vec b) FL_NO_EXCEPT {
        return _mm256_max_epi16(a, b);
    }
    FASTLED_FORCE_INLINE static Vec div6I32(Vec a) FL_NO_EXCEPT {
        return _mm256_cvttps_epi32(
            _mm256_div_ps(_mm256_cvtepi32_ps(a), _mm256_set1_ps(6.0f)));
    }
};

#endif  // FASTLED_X86_HAS_AVX2

}  // namespace wave_detail
}  // namespace fl

#endif  // FASTLED_X86_HAS_SSE2

#endif  // x86
