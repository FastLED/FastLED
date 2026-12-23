/// @file rmt5_support_stubs.h
/// @brief Stub implementations of RMT5 support classes for host-based testing
///
/// This file provides mock/stub implementations of ESP32-specific classes used
/// by the RMT5 channel driver. These stubs enable unit testing of
/// ChannelEngineRMT on host platforms without requiring real ESP32 hardware.
///
/// Classes provided:
/// - NetworkDetector: Stub network detection (always returns false)
/// - NetworkStateTracker: Controllable network state tracking
/// - RmtMemoryManager: Stub RMT memory management (always succeeds)
/// - RMTBufferPool: Stub buffer pool (uses std::vector)
///
/// These are only used when FASTLED_STUB_IMPL is defined (host testing builds).

#pragma once

// IWYU pragma: private

#include "fl/stl/vector.h"
#include "fl/stl/span.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/singleton.h"
#include "platforms/esp/32/drivers/rmt/rmt_5/rmt_allocation_ledger.h"

// Platform constants for stub builds
#define FASTLED_RMT5_CLOCK_HZ 40000000  // 40 MHz (stub value)
#define SOC_RMT_MEM_WORDS_PER_CHANNEL 64  // Stub value (doesn't matter for host tests)
#define FL_RMT5_INTERRUPT_LEVEL 3  // Stub value
#define CONFIG_IDF_TARGET "stub"  // Platform identifier
#ifndef FASTLED_RMT_NETWORK_REDUCE_CHANNELS
#define FASTLED_RMT_NETWORK_REDUCE_CHANNELS 1
#endif
#define IRAM_ATTR  // Stub: No IRAM attribute on host

// Stub ESP-IDF error types
#define ESP_OK 0  // Success code
using esp_err_t = int;  // Error type
inline const char* esp_err_to_name(esp_err_t err) FL_NO_EXCEPT {
    return err == 0 ? "ESP_OK" : "ESP_ERR";
}

// Stub ESP32 RMT types
struct rmt_tx_done_event_data_t {
    fl::u32 num_symbols;
};
using rmt_channel_handle_t = void*;

namespace fl {
namespace detail {

//=============================================================================
// Stub NetworkDetector
//=============================================================================

/// @brief Stub network detection for host testing
///
/// Always returns false (no network active) since host tests don't have WiFi/BT.
class NetworkDetector {
public:
    static bool isAnyNetworkActive() FL_NO_EXCEPT { return false; }
};

//=============================================================================
// Stub NetworkStateTracker
//=============================================================================

/// @brief Stub network state tracker for host testing
///
class NetworkStateTracker {
public:
    static NetworkStateTracker& instance() FL_NO_EXCEPT {
        // Process-wide registry: one instance across DLLs (#4641).
        return fl::SingletonShared<NetworkStateTracker>::instance();
    }
    bool hasChanged() FL_NO_EXCEPT {
        const bool changed = mActive != mLastActive;
        mLastActive = mActive;
        return changed;
    }

    bool isActive() FL_NO_EXCEPT { return mActive; }
    void setActive(bool active) FL_NO_EXCEPT { mActive = active; }

private:
    bool mActive = false;
    bool mLastActive = false;
};

//=============================================================================
// Stub RmtMemoryManager
//=============================================================================

/// @brief Stub RMT memory manager for host testing
///
/// Always succeeds in allocations since host platforms have unlimited memory.
/// Tracks allocation calls for testing purposes but doesn't enforce limits.
class RmtMemoryManager {
public:
    struct AllocationResult {
        bool ok() const FL_NO_EXCEPT { return true; }
        fl::size value() const FL_NO_EXCEPT { return 64; }
    };

    static RmtMemoryManager& instance() FL_NO_EXCEPT {
        // Process-wide registry: one instance across DLLs (#4641).
        return fl::SingletonShared<RmtMemoryManager>::instance();
    }

    static fl::size calculateMemoryBlocks(bool active,
                                          fl::size desiredChannels = 1) FL_NO_EXCEPT {
        const auto& mgr = instance();
        return mgr.calculateMemoryBlocksForPool(active, desiredChannels,
                                                mgr.availableTxWords());
    }
    fl::size calculateMemoryBlocksForPool(bool active,
                                          fl::size desiredChannels,
                                          fl::size poolWords) const FL_NO_EXCEPT {
        if (!mPoolEnabled) {
            return active ? 3 : 2;
        }
        const fl::size requested = active ? 3 : 2;
        return rmtTxMemoryBlocks(requested, mPoolMaxChannels,
                                 mPoolWordsPerBlock, poolWords,
                                 desiredChannels);
    }
    bool hasDistinctNetworkBlockStrategy() const FL_NO_EXCEPT {
        if (!mPoolEnabled) {
            return calculateMemoryBlocks(false) != calculateMemoryBlocks(true);
        }
        return true;
    }

    void configurePool(fl::size totalWords, fl::size wordsPerBlock,
                       fl::size maxChannels) FL_NO_EXCEPT {
        mPoolEnabled = true;
        mPoolTotalWords = totalWords;
        mPoolWordsPerBlock = wordsPerBlock;
        mPoolMaxChannels = maxChannels;
        mPoolAllocations.clear();
    }

    void resetPool() FL_NO_EXCEPT {
        mPoolEnabled = false;
        mPoolTotalWords = 0;
        mPoolWordsPerBlock = SOC_RMT_MEM_WORDS_PER_CHANNEL;
        mPoolMaxChannels = 0;
        mPoolAllocations.clear();
    }

    fl::size getAllocatedWords(u8 channel_id, bool is_tx) const FL_NO_EXCEPT {
        if (!is_tx || !mPoolEnabled) {
            return 0;
        }
        for (const auto& entry : mPoolAllocations) {
            if (entry.channel_id == channel_id) {
                return entry.words;
            }
        }
        return 0;
    }

    fl::size rollbackAllocationCount() const FL_NO_EXCEPT {
        return mRollbackAllocationCount;
    }

    AllocationResult allocateTx(u8, bool, bool, fl::size = 1) FL_NO_EXCEPT {
        return AllocationResult{};
    }
    u8 lastTxAllocationId() const FL_NO_EXCEPT;

    void setTxAllocationWords(fl::size words) FL_NO_EXCEPT;
    fl::size recoveryAllocationCount() const FL_NO_EXCEPT;
    u8 lastRecoveryAllocationId() const FL_NO_EXCEPT;
    fl::size lastRecoveryAllocationWords() const FL_NO_EXCEPT;

    bool tryAllocateTx(u8 channel_id, bool use_dma, bool networkActive,
                       fl::size& out_words,
                       fl::size desiredChannels = 1) FL_NO_EXCEPT {
        mLastTxAllocationId = channel_id;
        if (!mPoolEnabled) {
            out_words = mTxAllocationWords;
            return true;
        }
        if (use_dma) {
            out_words = 0;
            return true;
        }
        for (const auto& entry : mPoolAllocations) {
            if (entry.channel_id == channel_id) {
                return false;
            }
        }
        const fl::size blocks =
            calculateMemoryBlocks(networkActive, desiredChannels);
        const fl::size words = blocks * mPoolWordsPerBlock;
        if (words > availableTxWords()) {
            return false;
        }
        mPoolAllocations.push_back({channel_id, words});
        out_words = words;
        return true;
    }
    bool tryAllocateRx(u8, fl::size, bool, fl::size& out_words) FL_NO_EXCEPT {
        out_words = 64;
        return true;
    }
    void free(u8 channel_id, bool is_tx) FL_NO_EXCEPT {  // ok bare allocation
        releasePoolEntry(channel_id, is_tx);
    }
    void rollbackAllocation(u8 channel_id, bool is_tx) FL_NO_EXCEPT {
        ++mRollbackAllocationCount;
        releasePoolEntry(channel_id, is_tx);
    }
    void recordRecoveryAllocation(u8 channel_id, fl::size words, bool) FL_NO_EXCEPT;
    /// @brief Test hook: pretend the chip has RMT DMA hardware
    ///
    /// The stub has no real DMA peripheral, so `isDMAAvailable()` is false by
    /// default. Tests that need to exercise the driver's DMA-vs-on-chip policy
    /// (#5161) set this to true. Reset it to false when the test finishes.
    void setDMAHardwareAvailable(bool available) FL_NO_EXCEPT {
        mDMAHardwareAvailable = available;
    }

    bool isDMAAvailable() FL_NO_EXCEPT { return mDMAHardwareAvailable; }
    bool allocateDMA(u8, bool) FL_NO_EXCEPT { return mDMAHardwareAvailable; }
    void freeDMA(u8, bool) FL_NO_EXCEPT {}
    void rollbackDMA(u8, bool) FL_NO_EXCEPT {}
    fl::size availableTxWords() const FL_NO_EXCEPT {
        if (!mPoolEnabled) {
            return 256;
        }
        fl::size used = 0;
        for (const auto& entry : mPoolAllocations) {
            used += entry.words;
        }
        return mPoolTotalWords > used ? (mPoolTotalWords - used) : 0;
    }
    fl::size totalFreeableTxWords() const FL_NO_EXCEPT {
        return mPoolEnabled ? mPoolTotalWords : 256;
    }
    fl::size wordsPerBlock() const FL_NO_EXCEPT {
        return mPoolEnabled ? mPoolWordsPerBlock : SOC_RMT_MEM_WORDS_PER_CHANNEL;
    }
    fl::size maxPlatformBlocks() const FL_NO_EXCEPT {
        return mPoolEnabled && mPoolMaxChannels > 0 ? mPoolMaxChannels : 4;
    }
    bool hasManagedPool() const FL_NO_EXCEPT { return mPoolEnabled; }
    int getDMAChannelsInUse() FL_NO_EXCEPT { return 0; }
    void setActiveRxChannels(bool active) FL_NO_EXCEPT {
        mActiveRxChannels = active;
    }
    bool hasActiveRxChannels() const FL_NO_EXCEPT { return mActiveRxChannels; }

private:
    struct PoolEntry {
        u8 channel_id;
        fl::size words;
    };
    void releasePoolEntry(u8 channel_id, bool is_tx) FL_NO_EXCEPT {
        if (!is_tx || !mPoolEnabled) {
            return;
        }
        for (fl::size i = 0; i < mPoolAllocations.size(); ++i) {
            if (mPoolAllocations[i].channel_id == channel_id) {
                mPoolAllocations.erase(mPoolAllocations.begin() + i);
                return;
            }
        }
    }
    fl::size mRollbackAllocationCount = 0;
    fl::size mRecoveryAllocationCount = 0;
    fl::size mLastRecoveryAllocationWords = 0;
    fl::size mTxAllocationWords = SOC_RMT_MEM_WORDS_PER_CHANNEL;
    u8 mLastTxAllocationId = 0;
    u8 mLastRecoveryAllocationId = 0;
    bool mDMAHardwareAvailable = false;
    bool mActiveRxChannels = false;
    bool mPoolEnabled = false;
    fl::size mPoolTotalWords = 0;
    fl::size mPoolWordsPerBlock = SOC_RMT_MEM_WORDS_PER_CHANNEL;
    fl::size mPoolMaxChannels = 0;
    fl::vector<PoolEntry> mPoolAllocations;
};

//=============================================================================
// Stub RMTBufferPool
//=============================================================================

/// @brief Stub RMT buffer pool for host testing
///
/// Uses std::vector for buffer storage instead of DMA-capable memory.
/// No alignment requirements or DMA constraints on host platforms.
class RMTBufferPool {
    fl::vector<u8> mInternalBuffer;
    fl::vector<u8> mDMABuffer;
public:
    fl::span<u8> acquireInternal(fl::size size) FL_NO_EXCEPT {
        mInternalBuffer.resize(size);
        return fl::span<u8>(mInternalBuffer.data(), size);
    }

    fl::span<u8> acquireDMA(fl::size size) FL_NO_EXCEPT {
        mDMABuffer.resize(size);
        return fl::span<u8>(mDMABuffer.data(), size);
    }

    void releaseInternal(fl::span<u8>) FL_NO_EXCEPT {}
    void releaseDMA() FL_NO_EXCEPT {}
};

} // namespace detail
} // namespace fl
