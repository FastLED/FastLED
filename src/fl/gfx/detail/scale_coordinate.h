#pragma once

#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace detail {

// floor(position * srcSpan * 256 / dstSpan), with position <= dstSpan.
// Widen before multiplying on AVR, then split off whole pixels only if
// the Q8 numerator would overflow u32. A singleton axis has no intervals.
inline u32 scaleCoordinateQ8(u16 position, u16 srcSpan, u16 dstSpan) FL_NO_EXCEPT {
    if (!dstSpan) {
        return 0;
    }
    const u32 product = static_cast<u32>(position) * srcSpan;
    if (product <= 0x00ffffffu) {
        return (product << 8) / dstSpan;
    }
    return ((product / dstSpan) << 8) + ((product % dstSpan) << 8) / dstSpan;
}

} // namespace detail
} // namespace fl
