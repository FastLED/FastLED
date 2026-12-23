#pragma once

// IWYU pragma: private

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"
#include "fl/stl/stddef.h"

namespace fl {
namespace detail {

// Non-DMA ESP-IDF receivers occupy whole blocks. Saturate oversized
// requests rather than wrapping them into a successful small allocation.
constexpr size_t rmtRxWords(size_t symbols, size_t blockWords) FL_NO_EXCEPT {
    return symbols > size_t(-1) - (blockWords - 1)
               ? size_t(-1)
               : ((symbols + blockWords - 1) / blockWords) * blockWords;
}

/// Compute TX memory blocks for the next on-chip RMT5 channel.
///
/// Allocates up to requestedBlocks (clamped to [1, maxPlatformBlocks]),
/// stepping down gracefully (e.g. 3 -> 2 -> 1) only when needed so
/// `desiredChannels` on-chip strips fit within `availableWords`.
/// A single-strip sketch on ESP32-C3/C6/H2/C5 (96 words = 2 x 48) gets
/// full 2x buffering (96 words = 60 us half-buffer) idle and under Wi-Fi,
/// while 2+ strips automatically shrink to 1x (48 words each, #1873).
inline size_t rmtTxMemoryBlocks(size_t requestedBlocks,
                                size_t maxPlatformBlocks,
                                size_t wordsPerBlock,
                                size_t availableWords,
                                size_t desiredChannels) FL_NO_EXCEPT {
    const size_t maxBlocks = maxPlatformBlocks > 0 ? maxPlatformBlocks : 1;
    size_t blocks = requestedBlocks == 0
                        ? 1
                        : (requestedBlocks > maxBlocks ? maxBlocks
                                                       : requestedBlocks);
    if (wordsPerBlock == 0 || blocks <= 1) {
        return 1;
    }
    const size_t targetChannels =
        desiredChannels == 0
            ? 1
            : (desiredChannels > maxBlocks ? maxBlocks : desiredChannels);
    const size_t maxBlocksForTarget =
        (availableWords / wordsPerBlock) / targetChannels;
    if (maxBlocksForTarget < blocks) {
        blocks = maxBlocksForTarget;
    }
    return blocks == 0 ? 1 : blocks;
}

/// Remove one matching RMT allocation from a fixed or dynamic ledger.
/// Returns the removed record so the owner can release its accounting too.
template <typename AllocationContainer, typename Allocation>
bool rollbackLastRmtAllocation(AllocationContainer& allocations,
                               u8 channel_id, bool is_tx,
                               Allocation& extracted) FL_NO_EXCEPT {
    if (allocations.empty()) {
        return false;
    }
    const Allocation& last = allocations.back();
    if (last.channel_id != channel_id || last.is_tx != is_tx) {
        return false;
    }
    extracted = last;
    allocations.pop_back();
    return true;
}

/// Release one matching RMT DMA slot without diagnostics.
template <typename DMAAllocation>
bool releaseRmtDmaAllocation(DMAAllocation& allocation, u8 channel_id,
                             bool is_tx) FL_NO_EXCEPT {
    if (!allocation.allocated || allocation.channel_id != channel_id ||
        allocation.is_tx != is_tx) {
        return false;
    }
    allocation.allocated = false;
    allocation.channel_id = 0;
    allocation.is_tx = false;
    return true;
}

} // namespace detail
} // namespace fl
