#pragma once

// IWYU pragma: private

#include "platforms/math8_config.h"
#include "crgb.h"
#include "fastled_config.h"
#include "fl/math/lib8static.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"

namespace fl {

/// @file scale8_attiny.h
/// ATtiny-specific implementations of 8-bit scaling functions.
/// This file contains C and shift-and-add assembly implementations for ATtiny
/// which lacks the hardware MUL instruction.

/// @ingroup lib8tion
/// @{

/// @defgroup Scaling_ATtiny ATtiny Scaling Implementations
/// C and shift-and-add implementations for ATtiny (no MUL instruction)
/// @{

/// Scale one byte by a second one (ATtiny shift-and-add assembly)
/// Using inline instead of FL_ALWAYS_INLINE to reduce register pressure on ATtiny
inline u8 scale8(u8 i, fract8 scale) FL_NO_EXCEPT {
#if (FASTLED_SCALE8_FIXED == 1)
    u8 work = i;
#else
    u8 work = 0;
#endif
    u8 cnt = 0x80;
    asm volatile(
#if (FASTLED_SCALE8_FIXED == 1)
        "  inc %[scale]                 \n\t"
        "  breq DONE_%=                 \n\t"
        "  clr %[work]                  \n\t"
#endif
        // A skipped ADD must rotate in zero. BRCC ensures this on later passes.
        "  clc                          \n\t"
        "LOOP_%=:                       \n\t"
        "  sbrc %[scale], 0             \n\t"
        "  add %[work], %[i]            \n\t"
        "  ror %[work]                  \n\t"
        "  lsr %[scale]                 \n\t"
        "  lsr %[cnt]                   \n\t"
        "brcc LOOP_%=                   \n\t"
        "DONE_%=:                       \n\t"
        // The loop modifies all three before its last read of i, even for scale8(i, i).
        : [work] "+&r"(work), [cnt] "+&r"(cnt), [scale] "+&r"(scale)
        : [i] "r"(i)
        : "cc");
    return work;
}

/// The "video" version of scale8() (C implementation for ATtiny)
inline u8 scale8_video(u8 i, fract8 scale) FL_NO_EXCEPT {
    u8 j = (((unsigned)i * (int)scale) >> 8) + ((i && scale) ? 1 : 0);
    return j;
}

/// This version of scale8() does not clean up the R1 register (C implementation for ATtiny)
/// @warning You **MUST** call cleanup_R1() after using this function!
inline u8 scale8_LEAVING_R1_DIRTY(u8 i, fract8 scale) FL_NO_EXCEPT {
#if (FASTLED_SCALE8_FIXED == 1)
    return (((u16)i) * ((u16)(scale) + 1)) >> 8;
#else
    return ((u16)i * (u16)(scale)) >> 8;
#endif
}

/// In place modifying version of scale8() that does not clean up the R1 (C implementation for ATtiny)
/// @warning You **MUST** call cleanup_R1() after using this function!
inline void nscale8_LEAVING_R1_DIRTY(u8 &i, fract8 scale) FL_NO_EXCEPT {
#if (FASTLED_SCALE8_FIXED == 1)
    i = (((u16)i) * ((u16)(scale) + 1)) >> 8;
#else
    i = ((u16)i * (u16)(scale)) >> 8;
#endif
}

/// This version of scale8_video() does not clean up the R1 register (C implementation for ATtiny)
/// @warning You **MUST** call cleanup_R1() after using this function!
inline u8 scale8_video_LEAVING_R1_DIRTY(u8 i, fract8 scale) FL_NO_EXCEPT {
    u8 j = (((unsigned)i * (int)scale) >> 8) + ((i && scale) ? 1 : 0);
    return j;
}

/// In place modifying version of scale8_video() that does not clean up the R1 (C implementation for ATtiny)
/// @warning You **MUST** call cleanup_R1() after using this function!
inline void nscale8_video_LEAVING_R1_DIRTY(u8 &i, fract8 scale) FL_NO_EXCEPT {
    i = (((unsigned)i * (int)scale) >> 8) + ((i && scale) ? 1 : 0);
}

/// Clean up the r1 register after a series of *LEAVING_R1_DIRTY calls (no-op for ATtiny C implementations)
inline void cleanup_R1() FL_NO_EXCEPT {
    // No-op for C implementations - no r1 register to clean up
}

/// Scale a 16-bit unsigned value by an 8-bit value (C implementation for ATtiny)
inline u16 scale16by8(u16 i, fract8 scale) FL_NO_EXCEPT {
    if (scale == 0) {
        return 0;
    }
#if FASTLED_SCALE8_FIXED == 1
    u16 result;
    result = (((u32)(i) * (1 + ((u32)scale))) >> 8);
    return result;
#else
    u16 result;
    result = (u32(i) * scale) / 256;
    return result;
#endif
}

/// Scale a 16-bit unsigned value by an 16-bit value (C implementation for ATtiny)
LIB8STATIC u16 scale16(u16 i, fract16 scale) FL_NO_EXCEPT {
#if FASTLED_SCALE8_FIXED == 1
    u16 result;
    result = ((u32)(i) * (1 + (u32)(scale))) / 65536;
    return result;
#else
    u16 result;
    result = ((u32)(i) * (u32)(scale)) / 65536;
    return result;
#endif
}

/// Scale a 32-bit unsigned value by an 8-bit value (C implementation for ATtiny)
/// Exact in 32-bit arithmetic (no 64-bit promotion)
FL_ALWAYS_INLINE u32 scale32by8(u32 i, fract8 scale) FL_NO_EXCEPT {
    if (scale == 0) {
        return 0;
    }
    // (i * m) >> 8 without a 64-bit product: split i = 256 * hi + lo, so
    // the result is hi * m + ((lo * m) >> 8) exactly. With m <= 256 the
    // first term is at most 2^32 - 256 and the second at most 255, so the
    // sum cannot wrap; the 64-bit form linked libgcc's __muldi3 on AVR.
#if FASTLED_SCALE8_FIXED == 1
    const u32 m = 1 + static_cast<u32>(scale);
#else
    const u32 m = scale;
#endif
    return (i >> 8) * m +
           ((static_cast<unsigned>(i & 0xFFu) * static_cast<unsigned>(m)) >> 8);
}

/// @} Scaling_ATtiny

}  // namespace fl
