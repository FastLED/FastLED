#pragma once

// IWYU pragma: private

#include "platforms/math8_config.h"
#include "crgb.h"
#include "fastled_config.h"
#include "fl/math/lib8static.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"

namespace fl {

/// @file scale8.h
/// C language implementations of 8-bit scaling functions.
/// This file contains portable C versions of functions from scale8.h

/// @ingroup lib8tion
/// @{

/// @defgroup Scaling_C C Scaling Implementations
/// Portable C implementations of 8-bit scaling operations
/// @{

/// Scale one byte by a second one (C implementation)
FL_ALWAYS_INLINE u8 scale8(u8 i, fract8 scale) FL_NO_EXCEPT {
#if (FASTLED_SCALE8_FIXED == 1)
    return (((u16)i) * (1 + (u16)(scale))) >> 8;
#else
    return ((u16)i * (u16)(scale)) >> 8;
#endif
}

constexpr u8 scale8_constexpr(u8 i, fract8 scale) FL_NO_EXCEPT {
    return (((u16)i) * (1 + (u16)(scale))) >> 8;
}

/// The "video" version of scale8() (C implementation)
FL_ALWAYS_INLINE u8 scale8_video(u8 i, fract8 scale) FL_NO_EXCEPT {
    u8 j = (((unsigned)i * (int)scale) >> 8) + ((i && scale) ? 1 : 0);
    return j;
}

/// This version of scale8() does not clean up the R1 register (C implementation)
/// @warning You **MUST** call cleanup_R1() after using this function!
FL_ALWAYS_INLINE u8 scale8_LEAVING_R1_DIRTY(u8 i,
                                                         fract8 scale) FL_NO_EXCEPT {
#if (FASTLED_SCALE8_FIXED == 1)
    return (((u16)i) * ((u16)(scale) + 1)) >> 8;
#else
    return ((u16)i * (u16)(scale)) >> 8;
#endif
}

/// In place modifying version of scale8() that does not clean up the R1 (C implementation)
/// @warning You **MUST** call cleanup_R1() after using this function!
FL_ALWAYS_INLINE void nscale8_LEAVING_R1_DIRTY(u8 &i,
                                                       fract8 scale) FL_NO_EXCEPT {
#if (FASTLED_SCALE8_FIXED == 1)
    i = (((u16)i) * ((u16)(scale) + 1)) >> 8;
#else
    i = ((u16)i * (u16)(scale)) >> 8;
#endif
}

/// This version of scale8_video() does not clean up the R1 register (C implementation)
/// @warning You **MUST** call cleanup_R1() after using this function!
FL_ALWAYS_INLINE u8 scale8_video_LEAVING_R1_DIRTY(u8 i,
                                                               fract8 scale) FL_NO_EXCEPT {
    u8 j = (((unsigned)i * (int)scale) >> 8) + ((i && scale) ? 1 : 0);
    return j;
}

/// In place modifying version of scale8_video() that does not clean up the R1 (C implementation)
/// @warning You **MUST** call cleanup_R1() after using this function!
FL_ALWAYS_INLINE void nscale8_video_LEAVING_R1_DIRTY(u8 &i,
                                                             fract8 scale) FL_NO_EXCEPT {
    i = (((unsigned)i * (int)scale) >> 8) + ((i && scale) ? 1 : 0);
}

/// Clean up the r1 register after a series of *LEAVING_R1_DIRTY calls (C implementation)
FL_ALWAYS_INLINE void cleanup_R1() FL_NO_EXCEPT {
    // No-op for non-AVR platforms
}

/// Scale a 16-bit unsigned value by an 8-bit value (C implementation)
FL_ALWAYS_INLINE u16 scale16by8(u16 i, fract8 scale) FL_NO_EXCEPT {
    if (scale == 0) {
        return 0;
    }
#if FASTLED_SCALE8_FIXED == 1
    u16 result;
    result = (((u32)(i) * (1 + ((u32)scale))) >> 8);
    return result;
#else
    u16 result;
    result = (i * scale) / 256;
    return result;
#endif
}

/// Scale a 16-bit unsigned value by an 16-bit value (C implementation)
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

/// Scale a 32-bit unsigned value by an 8-bit value (C implementation)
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

/// @} Scaling_C

}  // namespace fl
