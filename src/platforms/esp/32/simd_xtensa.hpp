#pragma once

// IWYU pragma: private

/// @file simd_xtensa.hpp
/// Xtensa-specific SIMD implementations for ESP32 variants (ESP32, S2, S3)
///
/// Only the ESP32-S3 has PIE (Processor Instruction Extensions), 128-bit vector
/// instructions. There FL_XTENSA_HAS_PIE is 1 and most u8x16 operations, their
/// load and store, and the u32x4 bitwise operations use them. Everything else,
/// and every operation on the ESP32 and ESP32-S2, is scalar.
///
/// GCC cannot hold a PIE vector in a variable, so every PIE operation loads its
/// operands from memory and stores its result. The PIE operations take their
/// operands by reference, because GCC copies a by-value struct word by word.
///
/// PIE is a coprocessor that FreeRTOS saves per task, like the FPU. Do not call
/// these operations from an interrupt handler on the ESP32-S3.

#include "fl/stl/stdint.h"  // IWYU pragma: keep
#include "fl/stl/align.h"  // IWYU pragma: keep

#if defined(__XTENSA__)

#include "fl/math/math.h"  // for sqrtf
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
#include "platforms/esp/is_esp.h"

// Gate on the chip, not on <xtensa/tie/xt_PIE.h>: the ESP32-S3 GCC toolchains do
// not ship that header, but their assembler accepts `ee.*` without it. Clang's
// assembler has not been checked.
#if defined(FL_IS_ESP_32S3) && !defined(__clang__)
  #define FL_XTENSA_HAS_PIE 1
#else
  #define FL_XTENSA_HAS_PIE 0
#endif

//==============================================================================
// Platform Implementation Namespace
//==============================================================================

namespace fl {
namespace simd {
namespace platforms {

//==============================================================================
// SIMD Register Types
//==============================================================================

// Plain structs: GCC has no PIE vector type to wrap.
struct FL_ALIGNAS(16) simd_u8x16 {
    u8 data[16];
};

struct FL_ALIGNAS(16) simd_u16x8 {
    u16 data[8];
};

struct FL_ALIGNAS(16) simd_u32x4 {
    u32 data[4];
};

struct FL_ALIGNAS(16) simd_f32x4 {
    float data[4];
};

//==============================================================================
// Atomic Load/Store Operations
//==============================================================================

#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 load_u8_16(const u8* ptr) FL_NO_EXCEPT {
    // Reads only the one or two aligned blocks that hold ptr[0] to ptr[15].
    simd_u8x16 result;
    asm("ee.ld.128.usar.ip q0, %[lo], 0\n"
        "ee.vld.128.ip q1, %[hi], 0\n"
        "ee.src.q q0, q0, q1\n"
        "ee.vst.128.ip q0, %[pr], 0\n"
        : "=m"(result)
        : [lo] "r"(ptr), [hi] "r"(ptr + 15), [pr] "r"(result.data),
          "m"(*reinterpret_cast<const u8 (*)[16]>(ptr)));  // ok reinterpret cast
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM void store_u8_16(u8* ptr, const simd_u8x16& vec) FL_NO_EXCEPT {
    // PIE cannot store to an unaligned address.
    if ((reinterpret_cast<uptr>(ptr) & 15) == 0) {  // ok reinterpret cast
        asm("ee.vld.128.ip q0, %[pv], 0\n"
            "ee.vst.128.ip q0, %[p], 0\n"
            : "=m"(*reinterpret_cast<u8 (*)[16]>(ptr))  // ok reinterpret cast
            : [p] "r"(ptr), [pv] "r"(vec.data), "m"(vec));
        return;
    }
    for (int i = 0; i < 16; ++i) {
        ptr[i] = vec.data[i];
    }
}

#else

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 load_u8_16(const u8* ptr) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = ptr[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM void store_u8_16(u8* ptr, simd_u8x16 vec) FL_NO_EXCEPT {
    for (int i = 0; i < 16; ++i) {
        ptr[i] = vec.data[i];
    }
}

#endif

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 load_u32_4(const u32* ptr) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = ptr[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM void store_u32_4(u32* ptr, simd_u32x4 vec) FL_NO_EXCEPT {
    for (int i = 0; i < 4; ++i) {
        ptr[i] = vec.data[i];
    }
}

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 load_f32_4(const float* ptr) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = ptr[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM void store_f32_4(float* ptr, simd_f32x4 vec) FL_NO_EXCEPT {
    for (int i = 0; i < 4; ++i) {
        ptr[i] = vec.data[i];
    }
}

#if FL_XTENSA_HAS_PIE

// Loads a into q0 and b into q1, runs OPS, then stores q0. OPS may also use q2.
// GCC has no clobber names for the q registers and never keeps values in them.
#define FL_XTENSA_PIE_BINARY(result, a, b, OPS)                              \
    asm("ee.vld.128.ip q0, %[pa], 0\n"                                       \
        "ee.vld.128.ip q1, %[pb], 0\n" OPS                                   \
        "ee.vst.128.ip q0, %[pr], 0\n"                                       \
        : "=m"(result)                                                       \
        : [pa] "r"((a).data), [pb] "r"((b).data), [pr] "r"((result).data),   \
          "m"(a), "m"(b))

// As above, with 0x80 in every byte of q3, which OPS must keep. XOR with it maps
// u8 onto s8 in order.
#define FL_XTENSA_PIE_BINARY_BIASED(result, a, b, OPS)                       \
    const u8 bias = 0x80;                                                    \
    asm("ee.vld.128.ip q0, %[pa], 0\n"                                       \
        "ee.vld.128.ip q1, %[pb], 0\n"                                       \
        "ee.vldbc.8.ip q3, %[pbias], 0\n" OPS                                \
        "ee.vst.128.ip q0, %[pr], 0\n"                                       \
        : "=m"(result)                                                       \
        : [pa] "r"((a).data), [pb] "r"((b).data), [pr] "r"((result).data),   \
          [pbias] "r"(&bias), "m"(a), "m"(b), "m"(bias))

// u8 saturating q0 + q1 and q0 - q1, for FL_XTENSA_PIE_BINARY_BIASED. PIE only
// saturates signed bytes, so a is biased and b, which may not fit in a signed
// byte, is applied in two parts.
//
// These rely on the low clamp being -128. The TRM says so, and all 65,536 byte
// pairs are correct on an ESP32-S3 v0.2. Espressif's QEMU clamps to -127
// (espressif/qemu#161), so there a lane that reaches the limit is one too high.
#define FL_XTENSA_PIE_ADD_SAT_U8                                             \
    "ee.andq q2, q1, q3\n"  /* b & 0x80, which is -128 or 0 */               \
    "ee.xorq q1, q1, q2\n"  /* b & 0x7f */                                   \
    "ee.xorq q0, q0, q3\n"  /* a - 128 */                                    \
    "ee.vadds.s8 q0, q0, q1\n"                                               \
    "ee.vsubs.s8 q0, q0, q2\n"                                               \
    "ee.xorq q0, q0, q3\n"

#define FL_XTENSA_PIE_SUB_SAT_U8                                             \
    "ee.andq q2, q1, q3\n"  /* b & 0x80, which is -128 or 0 */               \
    "ee.xorq q1, q1, q2\n"  /* b & 0x7f */                                   \
    "ee.xorq q0, q0, q3\n"  /* a - 128 */                                    \
    "ee.vsubs.s8 q0, q0, q1\n"                                               \
    "ee.vadds.s8 q0, q0, q2\n"                                               \
    "ee.xorq q0, q0, q3\n"

#endif  // FL_XTENSA_HAS_PIE

//==============================================================================
// Atomic Arithmetic Operations
//==============================================================================

#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 add_sat_u8_16(const simd_u8x16& a, const simd_u8x16& b) FL_NO_EXCEPT {
    simd_u8x16 result;
    FL_XTENSA_PIE_BINARY_BIASED(result, a, b, FL_XTENSA_PIE_ADD_SAT_U8);
    return result;
}

#else  // !FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 add_sat_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        u16 sum = static_cast<u16>(a.data[i]) + static_cast<u16>(b.data[i]);
        result.data[i] = (sum > 255) ? 255 : static_cast<u8>(sum);
    }
    return result;
}

#endif  // FL_XTENSA_HAS_PIE

#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 scale_u8_16(const simd_u8x16& vec, u8 scale) FL_NO_EXCEPT {
    simd_u8x16 result;
    const u32 shift = 8;
    asm("wsr.sar %[shift]\n"
        "ee.vld.128.ip q0, %[pv], 0\n"
        "ee.vldbc.8.ip q1, %[ps], 0\n"
        "ee.vmul.u8 q0, q0, q1\n"  // low 8 bits of (vec * scale) >> SAR
        "ee.vst.128.ip q0, %[pr], 0\n"
        : "=m"(result)
        : [pv] "r"(vec.data), [ps] "r"(&scale), [pr] "r"(result.data),
          [shift] "r"(shift), "m"(vec), "m"(scale));
    return result;
}

#else  // !FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 scale_u8_16(simd_u8x16 vec, u8 scale) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = static_cast<u8>((static_cast<u16>(vec.data[i]) * scale) >> 8);
    }
    return result;
}

#endif  // FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 set1_u32_4(u32 value) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = value;
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 blend_u8_16(simd_u8x16 a, simd_u8x16 b, u8 amount) FL_NO_EXCEPT {
    simd_u8x16 result;
    // result = a + ((b - a) * amount) / 256
    for (int i = 0; i < 16; ++i) {
        i16 diff = static_cast<i16>(b.data[i]) - static_cast<i16>(a.data[i]);
        i16 scaled = (diff * amount) >> 8;
        result.data[i] = static_cast<u8>(a.data[i] + scaled);
    }
    return result;
}

//==============================================================================
// Atomic Bitwise Operations
//==============================================================================

#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 and_u8_16(const simd_u8x16& a, const simd_u8x16& b) FL_NO_EXCEPT {
    simd_u8x16 result;
    FL_XTENSA_PIE_BINARY(result, a, b,
                         "ee.andq q0, q0, q1\n");
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 or_u8_16(const simd_u8x16& a, const simd_u8x16& b) FL_NO_EXCEPT {
    simd_u8x16 result;
    FL_XTENSA_PIE_BINARY(result, a, b,
                         "ee.orq q0, q0, q1\n");
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 xor_u8_16(const simd_u8x16& a, const simd_u8x16& b) FL_NO_EXCEPT {
    simd_u8x16 result;
    FL_XTENSA_PIE_BINARY(result, a, b,
                         "ee.xorq q0, q0, q1\n");
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 andnot_u8_16(const simd_u8x16& a, const simd_u8x16& b) FL_NO_EXCEPT {
    // andnot = ~a & b
    simd_u8x16 result;
    FL_XTENSA_PIE_BINARY(result, a, b,
                         "ee.notq q0, q0\n"
                         "ee.andq q0, q0, q1\n");
    return result;
}

#else  // !FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 and_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = a.data[i] & b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 or_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = a.data[i] | b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 xor_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = a.data[i] ^ b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 andnot_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = (~a.data[i]) & b.data[i];
    }
    return result;
}

#endif  // FL_XTENSA_HAS_PIE


#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 sub_sat_u8_16(const simd_u8x16& a, const simd_u8x16& b) FL_NO_EXCEPT {
    simd_u8x16 result;
    FL_XTENSA_PIE_BINARY_BIASED(result, a, b, FL_XTENSA_PIE_SUB_SAT_U8);
    return result;
}

#else  // !FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 sub_sat_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = (a.data[i] > b.data[i]) ? (a.data[i] - b.data[i]) : 0;
    }
    return result;
}

#endif  // FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 avg_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = static_cast<u8>((static_cast<u16>(a.data[i]) + static_cast<u16>(b.data[i])) >> 1);
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 avg_round_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = static_cast<u8>((static_cast<u16>(a.data[i]) + static_cast<u16>(b.data[i]) + 1) >> 1);
    }
    return result;
}

#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 min_u8_16(const simd_u8x16& a, const simd_u8x16& b) FL_NO_EXCEPT {
    // PIE only compares signed bytes.
    simd_u8x16 result;
    FL_XTENSA_PIE_BINARY_BIASED(result, a, b,
                                "ee.xorq q0, q0, q3\n"
                                "ee.xorq q1, q1, q3\n"
                                "ee.vmin.s8 q0, q0, q1\n"
                                "ee.xorq q0, q0, q3\n");
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 max_u8_16(const simd_u8x16& a, const simd_u8x16& b) FL_NO_EXCEPT {
    // PIE only compares signed bytes.
    simd_u8x16 result;
    FL_XTENSA_PIE_BINARY_BIASED(result, a, b,
                                "ee.xorq q0, q0, q3\n"
                                "ee.xorq q1, q1, q3\n"
                                "ee.vmax.s8 q0, q0, q1\n"
                                "ee.xorq q0, q0, q3\n");
    return result;
}

#else  // !FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 min_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = (a.data[i] < b.data[i]) ? a.data[i] : b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 max_u8_16(simd_u8x16 a, simd_u8x16 b) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 16; ++i) {
        result.data[i] = (a.data[i] > b.data[i]) ? a.data[i] : b.data[i];
    }
    return result;
}

#endif  // FL_XTENSA_HAS_PIE

//==============================================================================
// Float32 SIMD Operations (scalar: PIE has no float arithmetic)
//==============================================================================

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 set1_f32_4(float value) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = value;
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 add_f32_4(simd_f32x4 a, simd_f32x4 b) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = a.data[i] + b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 sub_f32_4(simd_f32x4 a, simd_f32x4 b) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = a.data[i] - b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 mul_f32_4(simd_f32x4 a, simd_f32x4 b) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = a.data[i] * b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 div_f32_4(simd_f32x4 a, simd_f32x4 b) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = a.data[i] / b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 sqrt_f32_4(simd_f32x4 vec) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = fl::sqrtf(vec.data[i]);
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 min_f32_4(simd_f32x4 a, simd_f32x4 b) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = (a.data[i] < b.data[i]) ? a.data[i] : b.data[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_f32x4 max_f32_4(simd_f32x4 a, simd_f32x4 b) FL_NO_EXCEPT {
    simd_f32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = (a.data[i] > b.data[i]) ? a.data[i] : b.data[i];
    }
    return result;
}

//==============================================================================
// Int32 SIMD Operations (Scalar Fallback)
//==============================================================================

#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 xor_u32_4(const simd_u32x4& a, const simd_u32x4& b) FL_NO_EXCEPT {
    simd_u32x4 result;
    FL_XTENSA_PIE_BINARY(result, a, b,
                         "ee.xorq q0, q0, q1\n");
    return result;
}

#else  // !FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 xor_u32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = a.data[i] ^ b.data[i];
    }
    return result;
}

#endif  // FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 add_i32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        i32 a_i = static_cast<i32>(a.data[i]);
        i32 b_i = static_cast<i32>(b.data[i]);
        result.data[i] = static_cast<u32>(a_i + b_i);
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 sub_i32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        i32 a_i = static_cast<i32>(a.data[i]);
        i32 b_i = static_cast<i32>(b.data[i]);
        result.data[i] = static_cast<u32>(a_i - b_i);
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 mulhi_i32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        i32 a_i = static_cast<i32>(a.data[i]);
        i32 b_i = static_cast<i32>(b.data[i]);
        i64 prod = static_cast<i64>(a_i) * static_cast<i64>(b_i);
        result.data[i] = static_cast<u32>(static_cast<i32>(prod >> 16));
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 srl_u32_4(simd_u32x4 vec, int shift) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = vec.data[i] >> shift;
    }
    return result;
}

#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 and_u32_4(const simd_u32x4& a, const simd_u32x4& b) FL_NO_EXCEPT {
    simd_u32x4 result;
    FL_XTENSA_PIE_BINARY(result, a, b,
                         "ee.andq q0, q0, q1\n");
    return result;
}

#else  // !FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 and_u32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = a.data[i] & b.data[i];
    }
    return result;
}

#endif  // FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 load_u32_4_aligned(const u32* ptr) FL_NO_EXCEPT {
    const u32* p = FL_ASSUME_ALIGNED(ptr, 16);
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = p[i];
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM void store_u32_4_aligned(u32* ptr, simd_u32x4 vec) FL_NO_EXCEPT {
    u32* p = FL_ASSUME_ALIGNED(ptr, 16);
    for (int i = 0; i < 4; ++i) {
        p[i] = vec.data[i];
    }
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 set_u32_4(u32 a, u32 b, u32 c, u32 d) FL_NO_EXCEPT {
    simd_u32x4 result;
    result.data[0] = a;
    result.data[1] = b;
    result.data[2] = c;
    result.data[3] = d;
    return result;
}

#if FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 or_u32_4(const simd_u32x4& a, const simd_u32x4& b) FL_NO_EXCEPT {
    simd_u32x4 result;
    FL_XTENSA_PIE_BINARY(result, a, b,
                         "ee.orq q0, q0, q1\n");
    return result;
}

#else  // !FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 or_u32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = a.data[i] | b.data[i];
    }
    return result;
}

#endif  // FL_XTENSA_HAS_PIE

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 sll_u32_4(simd_u32x4 vec, int shift) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        result.data[i] = vec.data[i] << shift;
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 sra_i32_4(simd_u32x4 vec, int shift) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        i32 signed_val = static_cast<i32>(vec.data[i]);
        result.data[i] = static_cast<u32>(signed_val >> shift);
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 mulhi_u32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        u64 prod = static_cast<u64>(a.data[i]) * static_cast<u64>(b.data[i]);
        result.data[i] = static_cast<u32>(prod >> 16);
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 mulhi_su32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    return mulhi_i32_4(a, b);
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 mulhi32_i32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        i32 ai = static_cast<i32>(a.data[i]);
        i32 bi = static_cast<i32>(b.data[i]);
        i64 prod = static_cast<i64>(ai) * static_cast<i64>(bi);
        result.data[i] = static_cast<u32>(static_cast<i32>(prod >> 32));
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 min_i32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        i32 ai = static_cast<i32>(a.data[i]);
        i32 bi = static_cast<i32>(b.data[i]);
        result.data[i] = static_cast<u32>(ai < bi ? ai : bi);
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 max_i32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    for (int i = 0; i < 4; ++i) {
        i32 ai = static_cast<i32>(a.data[i]);
        i32 bi = static_cast<i32>(b.data[i]);
        result.data[i] = static_cast<u32>(ai > bi ? ai : bi);
    }
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM u32 extract_u32_4(simd_u32x4 vec, int lane) FL_NO_EXCEPT {
    return vec.data[lane];
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 unpacklo_u32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    result.data[0] = a.data[0]; result.data[1] = b.data[0];
    result.data[2] = a.data[1]; result.data[3] = b.data[1];
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 unpackhi_u32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    result.data[0] = a.data[2]; result.data[1] = b.data[2];
    result.data[2] = a.data[3]; result.data[3] = b.data[3];
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 unpacklo_u64_as_u32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    result.data[0] = a.data[0]; result.data[1] = a.data[1];
    result.data[2] = b.data[0]; result.data[3] = b.data[1];
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u32x4 unpackhi_u64_as_u32_4(simd_u32x4 a, simd_u32x4 b) FL_NO_EXCEPT {
    simd_u32x4 result;
    result.data[0] = a.data[2]; result.data[1] = a.data[3];
    result.data[2] = b.data[2]; result.data[3] = b.data[3];
    return result;
}

//==============================================================================
// u16x8 Operations (Scalar)
//==============================================================================

FASTLED_FORCE_INLINE FL_IRAM simd_u16x8 widen_lo_u8_to_u16(simd_u8x16 vec) FL_NO_EXCEPT {
    simd_u16x8 result;
    for (int i = 0; i < 8; ++i) result.data[i] = vec.data[i];
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x8 widen_hi_u8_to_u16(simd_u8x16 vec) FL_NO_EXCEPT {
    simd_u16x8 result;
    for (int i = 0; i < 8; ++i) result.data[i] = vec.data[i + 8];
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x16 narrow_u16_to_u8(simd_u16x8 lo, simd_u16x8 hi) FL_NO_EXCEPT {
    simd_u8x16 result;
    for (int i = 0; i < 8; ++i)
        result.data[i] = lo.data[i] > 255 ? 255 : static_cast<u8>(lo.data[i]);
    for (int i = 0; i < 8; ++i)
        result.data[i + 8] = hi.data[i] > 255 ? 255 : static_cast<u8>(hi.data[i]);
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x8 add_u16_8(simd_u16x8 a, simd_u16x8 b) FL_NO_EXCEPT {
    simd_u16x8 result;
    for (int i = 0; i < 8; ++i) result.data[i] = a.data[i] + b.data[i];
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x8 mullo_u16_8(simd_u16x8 a, simd_u16x8 b) FL_NO_EXCEPT {
    simd_u16x8 result;
    for (int i = 0; i < 8; ++i)
        result.data[i] = static_cast<u16>(static_cast<u32>(a.data[i]) * b.data[i]);
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x8 srli_u16_8(simd_u16x8 vec, int shift) FL_NO_EXCEPT {
    simd_u16x8 result;
    for (int i = 0; i < 8; ++i) result.data[i] = vec.data[i] >> shift;
    return result;
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x8 set1_u16_8(u16 value) FL_NO_EXCEPT {
    simd_u16x8 result;
    for (int i = 0; i < 8; ++i) result.data[i] = value;
    return result;
}


//==============================================================================
// 256-bit Types and Operations (pair of 128-bit)
//==============================================================================

struct simd_u8x32 {
    simd_u8x16 lo, hi;
};

struct simd_u16x16 {
    simd_u16x8 lo, hi;
};

FASTLED_FORCE_INLINE FL_IRAM simd_u8x32 load_u8_32(const u8* ptr) FL_NO_EXCEPT {
    return { load_u8_16(ptr), load_u8_16(ptr + 16) };
}

FASTLED_FORCE_INLINE FL_IRAM void store_u8_32(u8* ptr, simd_u8x32 vec) FL_NO_EXCEPT {
    store_u8_16(ptr, vec.lo);
    store_u8_16(ptr + 16, vec.hi);
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x32 avg_round_u8_32(simd_u8x32 a, simd_u8x32 b) FL_NO_EXCEPT {
    return { avg_round_u8_16(a.lo, b.lo), avg_round_u8_16(a.hi, b.hi) };
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x16 widen_lo_u8x32_to_u16(simd_u8x32 vec) FL_NO_EXCEPT {
    return { widen_lo_u8_to_u16(vec.lo), widen_hi_u8_to_u16(vec.lo) };
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x16 widen_hi_u8x32_to_u16(simd_u8x32 vec) FL_NO_EXCEPT {
    return { widen_lo_u8_to_u16(vec.hi), widen_hi_u8_to_u16(vec.hi) };
}

FASTLED_FORCE_INLINE FL_IRAM simd_u8x32 narrow_u16x16_to_u8(simd_u16x16 lo, simd_u16x16 hi) FL_NO_EXCEPT {
    return { narrow_u16_to_u8(lo.lo, lo.hi), narrow_u16_to_u8(hi.lo, hi.hi) };
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x16 add_u16_16(simd_u16x16 a, simd_u16x16 b) FL_NO_EXCEPT {
    return { add_u16_8(a.lo, b.lo), add_u16_8(a.hi, b.hi) };
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x16 mullo_u16_16(simd_u16x16 a, simd_u16x16 b) FL_NO_EXCEPT {
    return { mullo_u16_8(a.lo, b.lo), mullo_u16_8(a.hi, b.hi) };
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x16 srli_u16_16(simd_u16x16 vec, int shift) FL_NO_EXCEPT {
    return { srli_u16_8(vec.lo, shift), srli_u16_8(vec.hi, shift) };
}

FASTLED_FORCE_INLINE FL_IRAM simd_u16x16 set1_u16_16(u16 value) FL_NO_EXCEPT {
    auto v = set1_u16_8(value);
    return { v, v };
}

}  // namespace platforms
}  // namespace simd
}  // namespace fl

#endif  // defined(__XTENSA__)
