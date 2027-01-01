/// @file parlio_isr_context.h
/// @brief ISR context and ISR-safe utilities for PARLIO driver
///
/// ⚠️ ⚠️ ⚠️  CRITICAL ISR SAFETY RULES - READ BEFORE MODIFYING ⚠️ ⚠️ ⚠️
///
/// This header contains code that runs in INTERRUPT CONTEXT with EXTREMELY strict constraints:
///
/// 1. ❌ ABSOLUTELY NO LOGGING (FL_LOG_PARLIO, FL_WARN, FL_ERROR, printf, etc.)
///    - Logging can cause watchdog timeouts, crashes, or system instability
///    - Even "ISR-safe" logging can introduce unacceptable latency
///    - If you need to debug, use GPIO toggling or counters instead
///
/// 2. ❌ NO BLOCKING OPERATIONS (mutex, delay, heap allocation, etc.)
///    - ISRs must complete in microseconds, not milliseconds
///    - Any blocking operation will crash the system
///
/// 3. ✅ ONLY USE ISR-SAFE FREERTOS FUNCTIONS (xSemaphoreGiveFromISR, etc.)
///    - Always pass higherPriorityTaskWoken and return its value
///    - Never use non-ISR variants (xSemaphoreGive, etc.)
///
/// 4. ✅ MINIMIZE EXECUTION TIME
///    - Keep ISR as short as possible (ideally <10µs)
///    - Defer complex work to main thread via flags/semaphores
///
/// 5. Check interrupt code placement in the linked image.
///    - Use the SDK's IRAM_ATTR on callbacks that require IRAM.
///    - FL_IRAM defaults to empty on ESP32. Check callees and data separately.
///
/// If the system crashes after you modify this code:
/// - First suspect: Did you add logging?
/// - Second suspect: Did you add blocking operations?
/// - Third suspect: Did you increase execution time?
/// - Fourth suspect: Does the interrupt path access flash while cache is off?
///
/// ============================================================================

#pragma once

// IWYU pragma: private

#include "fl/stl/compiler_control.h"

#include "fl/stl/atomic.h"
#include "fl/stl/isr/memcpy.h"
#include "fl/stl/align.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace detail {

//=============================================================================
// ISR Context Structure
//=============================================================================

/// @brief Cache-aligned ISR context for PARLIO transmission state
///
/// Memory Synchronization Model:
/// - ISR writes completion flags with release ordering.
/// - Main thread reads completion flags with acquire ordering.
/// - Non-atomic counters are read after completion has been observed.
struct FL_ALIGNAS(64) ParlioIsrContext {
    // === ISR-shared fields (ISR writes, main reads) ===
    fl::atomic_bool mStreamComplete;
    fl::atomic_bool mTransmitting;
    volatile size_t mCurrentByte;
    // Pieces of the frame so far. Piece n uses ring buffer n % 3, and
    // completed <= submitted <= encoded <= completed + 3. Each counter has one
    // writer at a time, so none of them needs a lock.
    // accepted follows submitted as soon as transmit() returns. In between,
    // nobody can tell whether the piece is in the hardware queue already.
    volatile u32 mChunksEncoded;     // task: beginTransmission(), then refill
    fl::atomic_u32 mChunksSubmitted; // same (FL_PARLIO_EAGER_QUEUE=0: ISR)
    fl::atomic_u32 mChunksAccepted;  // same
    fl::atomic_u32 mDrySinceUs;      // ISR: queue maybe empty since then, 0 = no
    volatile u32 mChunksCompleted;   // ISR
    fl::atomic_bool mRingError;
    fl::atomic_bool mHardwareIdle;
    volatile u32 mUnderrunCount;     // Queue ran dry while source bytes remained
    volatile size_t mNextByteOffset; // Next source byte to encode (task only)
    fl::atomic_bool mRefillEnabled;  // refill callback may touch the ring
    fl::atomic_bool mRefillBusy;     // refill callback is running

    // === Fields read after completion has been observed ===
    size_t mTotalBytes;
    size_t mNumLanes;
    u32 mIsrCount;
    u32 mBytesTransmitted;
    fl::atomic_bool mTransmissionActive;
    u64 mEndTimeUs;

    // === Debug Counters (volatile for ISR access) ===
    volatile u32 mDebugTxDoneCount;       // Count of txDoneCallback invocations
    volatile u32 mDebugTotalTxDoneCount;  // Same, never reset
    volatile u32 mDebugRefillCount;       // Count of refillCallback invocations
    volatile u64 mDebugLastTxDoneTime;    // esp_timer_get_time() at last txDone

    ParlioIsrContext() FL_NO_EXCEPT
        : mStreamComplete(false), mTransmitting(false), mCurrentByte(0),
          mChunksEncoded(0), mChunksSubmitted(0), mChunksAccepted(0),
          mDrySinceUs(0), mChunksCompleted(0),
          mRingError(false), mHardwareIdle(false), mUnderrunCount(0),
          mNextByteOffset(0), mRefillEnabled(false), mRefillBusy(false),
          mTotalBytes(0), mNumLanes(0), mIsrCount(0), mBytesTransmitted(0),
          mTransmissionActive(false), mEndTimeUs(0),
          mDebugTxDoneCount(0), mDebugTotalTxDoneCount(0), mDebugRefillCount(0),
          mDebugLastTxDoneTime(0) {
    }
};

} // namespace detail
} // namespace fl
