/// @file parlio_split_plan.h
/// @brief Decides which strips of a frame are sent together (#5805)
///
/// One DMA transfer carries at most 65,534 bytes, and the buffer for it is
/// bus width x longest strip. Strips that do not fit together are sent in
/// groups, one after another. The planner takes the strips sorted by length
/// and finds the cuts with the shortest total time; on a tie, the smallest
/// buffer.

#pragma once

// IWYU pragma: private

#include "fl/stl/cstddef.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "platforms/esp/32/drivers/parlio/parlio_buffer_calc.h"

namespace fl {
namespace detail {

constexpr size_t kParlioMaxLanes = 16;

/// PARLIO data lines for a number of strips: 1, 2, 4, 8 or 16.
inline size_t parlioDataWidth(size_t strips) FL_NO_EXCEPT {
    size_t width = 1;
    while (width < strips) {
        width *= 2;
    }
    return width;
}

struct ParlioSplitPlan {
    size_t groups = 0;
    u8 ends[kParlioMaxLanes] = {}; ///< group g ends before strip ends[g]
    size_t bufferBytes = 0;        ///< largest one-transfer buffer
    size_t laneBytes = 0;          ///< sum of the longest strip of each group
};

/// @param sortedLaneBytes LED bytes of each strip, ascending, 1 to 16 strips
/// @param calc wave encoding and clock; its data width is not used
/// @param bufferLimit largest buffer to plan with
/// @param groupOverheadBytes time to start a group, as LED bytes on one strip
///
/// A strip that does not fit even on its own gets its own group. It is sent
/// in pieces from the ring and does not count for bufferBytes.
inline ParlioSplitPlan planParlioSplit(span<const size_t> sortedLaneBytes,
                                       const ParlioBufferCalculator& calc, u32 resetUs,
                                       size_t bufferLimit, size_t groupOverheadBytes) FL_NO_EXCEPT {
    struct Best { size_t time; size_t buffer; size_t laneBytes; u8 from; };
    Best best[kParlioMaxLanes + 1] = {};
    const size_t count = sortedLaneBytes.size();
    for (size_t end = 1; end <= count; ++end) {
        const size_t longest = sortedLaneBytes[end - 1];
        const size_t sized = parlioSizedLaneBytes(longest);
        for (size_t from = 0; from < end; ++from) { // largest group first
            const size_t width = parlioDataWidth(end - from);
            const size_t dma = ParlioBufferCalculator(width, calc.mUseWave3, calc.mClockFreqHz)
                                   .dmaBufferSize(sized, resetUs);
            const bool fits = dma <= ParlioBufferCalculator::kMaxTransferBytes &&
                              dma + ParlioBufferCalculator::kRingSafetyMargin <= bufferLimit &&
                              // FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL asks for pieces,
                              // but a 16-line bus cannot send them (#5810).
                              (sized == longest || width < 16);
            if (!fits && end - from > 1) {
                continue;
            }
            Best next;
            next.time = best[from].time + longest + groupOverheadBytes;
            next.laneBytes = best[from].laneBytes + longest;
            next.buffer = best[from].buffer;
            if (fits && dma + ParlioBufferCalculator::kRingSafetyMargin > next.buffer) {
                next.buffer = dma + ParlioBufferCalculator::kRingSafetyMargin;
            }
            next.from = static_cast<u8>(from);
            if (best[end].time == 0 || next.time < best[end].time ||
                (next.time == best[end].time && next.buffer < best[end].buffer)) {
                best[end] = next;
            }
        }
    }

    ParlioSplitPlan plan;
    plan.bufferBytes = best[count].buffer;
    plan.laneBytes = best[count].laneBytes;
    for (size_t end = count; end > 0; end = best[end].from) {
        ++plan.groups;
    }
    size_t group = plan.groups;
    for (size_t end = count; end > 0; end = best[end].from) {
        plan.ends[--group] = static_cast<u8>(end);
    }
    return plan;
}

} // namespace detail
} // namespace fl
