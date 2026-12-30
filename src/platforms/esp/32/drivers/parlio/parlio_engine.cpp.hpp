// IWYU pragma: private

/// @file parlio_engine.cpp
/// @brief PARLIO hardware abstraction layer (HAL) implementation for ESP32
///
/// This file contains the low-level PARLIO hardware management code extracted
/// from channel_driver_parlio.cpp. It handles all hardware-specific operations
/// including ISR callbacks, DMA buffer generation, and ring buffer streaming.

#include "platforms/is_platform.h"
#ifdef FL_IS_ESP32
#include "platforms/esp/32/feature_flags/enabled.h"
#include "esp_attr.h"  // IWYU pragma: keep
#endif

// Compile on ESP32 with PARLIO support OR on stub platform for testing
#if (defined(FL_IS_ESP32) && FASTLED_ESP32_HAS_PARLIO) || defined(FASTLED_STUB_IMPL)

#include "fl/stl/compiler_control.h"
#include "fl/stl/int.h"  // For fl::u32
#include "platforms/memory_barrier.h"  // For FL_MEMORY_BARRIER

#include "platforms/esp/32/drivers/parlio/parlio_engine.h"
#include "fl/channels/detail/wave3.h"
#include "fl/channels/detail/wave8.h"
#include "platforms/esp/32/drivers/parlio/parlio_isr_context.h"
#include "platforms/esp/32/drivers/parlio/parlio_buffer_calc.h"
#include "platforms/esp/32/drivers/parlio/parlio_debug.h"
#include "platforms/esp/32/drivers/parlio/parlio_ring_buffer.h"
#include "fl/system/delay.h"

#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/stl/algorithm.h"
#include "fl/stl/assert.h"
#include "fl/stl/chrono.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/new.h"

#ifdef FASTLED_STUB_IMPL
#include "platforms/esp/32/drivers/parlio/parlio_peripheral_mock.h"
#else
#include "platforms/esp/32/drivers/parlio/parlio_peripheral_esp.h"
#include "esp_heap_caps.h"
#endif

// All ESP-IDF dependencies have been abstracted through IParlioPeripheral interface
// - Timer operations: fl::isr::attachTimerHandler(), etc. (via fl/isr.h)
// - Timestamp operations: getMicroseconds()
// - Task management: TaskCoroutine (via fl/stl/task.h)
// - DMA memory: allocateDmaBuffer(), freeDmaBuffer()
// - PARLIO operations: initialize(), enable(), transmit(), waitAllDone(), etc.

FL_OPTIMIZATION_LEVEL_O3_BEGIN

namespace {


fl::detail::IParlioPeripheral* getParlioPeripheral() FL_NO_EXCEPT {
    // Get peripheral singleton instance
    #ifdef FASTLED_STUB_IMPL
        return &fl::detail::ParlioPeripheralMock::instance();
        FL_LOG_PARLIO("PARLIO_INIT: Using mock peripheral");
    #else
        return &fl::detail::ParlioPeripheralESP::instance();
        FL_LOG_PARLIO("PARLIO_INIT: Using ESP peripheral (real hardware)");
    #endif
}

bool parlioDmaPsramAvailable() FL_NO_EXCEPT {
#ifdef FASTLED_STUB_IMPL
    return false;
#else
#if defined(CONFIG_IDF_TARGET_ESP32P4)
    // ESP32-P4 PSRAM does not carry MALLOC_CAP_DMA in ESP-IDF 5.5+, and
    // heap_caps_get_largest_free_block() does not match MALLOC_CAP_CACHE_ALIGNED
    // (which is applied by the allocator in allocateDmaBuffer()).
    constexpr fl::u32 caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT;
#else
    constexpr fl::u32 caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
#endif
    return heap_caps_get_largest_free_block(caps) > 0;
#endif
}

bool parlioCanAllocateInternalDmaRing(size_t bytes_per_buffer, size_t buffer_count) FL_NO_EXCEPT {
#ifdef FASTLED_STUB_IMPL
    (void)bytes_per_buffer;
    (void)buffer_count;
    return true;
#else
    const size_t aligned_size = ((bytes_per_buffer + 63) / 64) * 64;
    const size_t required_total = aligned_size * buffer_count;
    constexpr fl::u32 caps = MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
    return heap_caps_get_largest_free_block(caps) >= aligned_size &&
           heap_caps_get_free_size(caps) >= required_total;
#endif
}

} // anonymous namespace

namespace fl {
namespace detail {

//=============================================================================
// Constants
//=============================================================================

// WS2812B PARLIO clock frequency
// - 8.0 MHz produces 125ns per tick (matches wave8 8-pulse expansion)
// - Each LED bit = 8 clock ticks = 1.0μs total
// - Divides from PLL_F160M on ESP32-P4 (160/20) or PLL_F240M on ESP32-C6 (240/30)
#ifndef FL_ESP_PARLIO_CLOCK_FREQ_HZ
#define FL_ESP_PARLIO_CLOCK_FREQ_HZ 8000000 // 8.0 MHz
#endif // defined(FL_ESP_PARLIO_CLOCK_FREQ_HZ)

// PARLIO ISR priority level
// - Level 3 is the highest priority for C interrupt handlers on ESP32
// - Level 4+ requires assembly handlers and is not supported by ESP-IDF PARLIO driver
// - WiFi runs at level 4, so PARLIO ISRs may be preempted during WiFi activity
// - Configurable via build flag: -DFL_ESP_PARLIO_ISR_PRIORITY=<level>
#ifndef FL_ESP_PARLIO_ISR_PRIORITY
#define FL_ESP_PARLIO_ISR_PRIORITY 3  // Priority level 3 (recommended max for C handlers)
#endif

// ESP32-C6 PARLIO hardware transaction queue depth limit
// CRITICAL: This value CANNOT be changed - it is a hardware limitation
// The ESP32-C6 PARLIO peripheral has a 3-state FSM (READY/PROGRESS/COMPLETE)
// Setting trans_queue_depth > 3 causes queue desynchronization and system crashes
// Empirical testing results (2025-12-29):
//   - trans_queue_depth = 3: Stable operation (hardware maximum)
//   - trans_queue_depth = 4: Queue desync, 64% more underruns
//   - trans_queue_depth = 8: Watchdog timeout crash
#ifndef FL_ESP_PARLIO_HARDWARE_QUEUE_DEPTH
#define FL_ESP_PARLIO_HARDWARE_QUEUE_DEPTH 3
#endif // defined(FL_ESP_PARLIO_HARDWARE_QUEUE_DEPTH)

// #2548: when set, every encoded piece of a frame goes to the IDF TX queue at
// once. The IDF interrupt then starts the next piece itself, about 20us after
// the last one ends. A frame of more than three pieces is refilled by
// refillCallback(), which keeps up to two pieces queued behind the one on the
// wire.
//
// MEASURED IMPACT (16-lane x 256-LED WS2812B on P4 v1.3, three pieces):
//   off: total=16 995us  show=9 439us  wait=7 556us  (encode->TX serial)
//   on : total=12 220us  show=10 605us wait=1 615us  (encode/TX overlap, ~30% faster)
//
// Default ON. If a chipset/IDF combination shows glitches from this, set
// `-DFL_PARLIO_EAGER_QUEUE=0`: txDoneCallback() then submits one piece at a
// time.
#ifndef FL_PARLIO_EAGER_QUEUE
#define FL_PARLIO_EAGER_QUEUE 1
#endif

//=============================================================================
// Buffer Population Helper - Shared Logic for DMA Buffer Byte Count Calculation
//=============================================================================

/// @brief Parameters for DMA buffer population byte count calculation
///
/// This struct encapsulates the inputs needed to calculate how many bytes
/// to process in a single DMA buffer population.
struct BufferPopulationParams {
    size_t totalBytes;              ///< Total bytes to transmit (bytes per lane)
    size_t nextByteOffset;          ///< Current byte offset in transmission
    size_t ringCount;               ///< Number of buffers currently in ring
    size_t ringBufferCapacity;      ///< Capacity of each ring buffer
    size_t dataWidth;               ///< Data width (number of lanes: 1, 2, 4, 8, 16)
    size_t laneStride;              ///< Bytes per lane in scratch buffer
    u32 resetUs;               ///< Reset time in microseconds
    bool useWave3;                  ///< True if using wave3 encoding
    bool spi;                       ///< True for clocked output
    u32 clockFreqHz;               ///< Clock frequency in Hz
};

/// @brief Calculate the byte count for a DMA buffer population
///
/// This is a pure calculation function that determines how many input bytes
/// to process for the next DMA buffer. It handles:
/// - LED boundary alignment (3 bytes/LED × number of lanes)
/// - Ring buffer capacity limits
/// - Last buffer special case (takes all remaining bytes)
/// - Lane stride capping (prevents buffer overflow)
/// - Minimum buffer size enforcement (prevents < 15 byte buffers)
///
/// ISR-SAFE: No allocations, no logging, pure computation.
///
/// @param params Input parameters for calculation
/// @return Number of input bytes to process for this buffer
FL_OPTIMIZE_FUNCTION static inline size_t FL_IRAM
calculateBufferByteCount(const BufferPopulationParams& params) FL_NO_EXCEPT {
    // Calculate remaining bytes
    size_t bytes_remaining = params.totalBytes - params.nextByteOffset;
    if (bytes_remaining == 0) {
        return 0;
    }

    // CRITICAL FIX (Iteration 3): Enforce minimum buffer size to prevent DMA timing glitches
    // Empirical testing on ESP32-C6 shows that buffers < 15 INPUT bytes cause 100% corruption
    // for single-lane configurations (data_width=1).
    // Root cause: DMA controller needs sufficient time to transition between ring buffers.
    // Threshold: 5 LEDs × 3 bytes/LED = 15 INPUT bytes minimum per buffer
    //
    // CRITICAL FIX (Iteration 5): Apply threshold AFTER data width expansion
    // Multi-lane configurations expand data size by outputBytesPerInputByte() factor:
    // - 1 lane (data_width=1):  8× expansion  → 15 input bytes = 120 encoded bytes
    // - 2 lanes (data_width=2): 16× expansion → 15 input bytes = 240 encoded bytes
    // - 4 lanes (data_width=4): 32× expansion → 15 input bytes = 480 encoded bytes
    // - 8 lanes (data_width=8): 64× expansion → 15 input bytes = 960 encoded bytes
    // The minimum buffer size must be checked on ENCODED output bytes, not input bytes.
    //
    // ITERATION 11 EXPERIMENT: Increase threshold from 15→20 input bytes
    // Hypothesis: 240 encoded bytes (at minimum) still causes glitches
    // Testing with 20 input bytes = 320 encoded bytes (33% safety margin)
    constexpr size_t MIN_INPUT_BYTES_PER_BUFFER = 20;  // Increased from 15 to test glitch hypothesis

    // Calculate buffer sizing parameters (used throughout function)
    ParlioBufferCalculator calc{params.dataWidth, params.useWave3, params.clockFreqHz};
    calc.mSpi = params.spi;
    size_t expansionFactor = calc.outputBytesPerInputByte();

    // Calculate effective ring count to ensure minimum buffer size
    // For small LED counts, reduce ring count to avoid creating tiny buffers
    size_t effective_ring_count = ParlioRingBuffer3::RING_BUFFER_COUNT;
    size_t min_encoded_bytes = MIN_INPUT_BYTES_PER_BUFFER * expansionFactor;

    // If total bytes would create buffers < min_encoded_bytes, reduce ring count
    // CRITICAL: Apply expansion factor to get ACTUAL encoded buffer size
    while (effective_ring_count > 1) {
        size_t test_input_bytes_per_buffer = (params.totalBytes + effective_ring_count - 1) / effective_ring_count;
        size_t test_encoded_bytes_per_buffer = test_input_bytes_per_buffer * expansionFactor;
        if (test_encoded_bytes_per_buffer >= min_encoded_bytes) {
            break;  // Found acceptable ring count
        }
        effective_ring_count--;  // Try with fewer buffers
    }

    // ITERATION 11: 2-buffer bypass hypothesis FAILED
    // Forcing 2→3 buffers creates UNDERSIZED buffers (10 input bytes = 160 encoded < 240 minimum)
    // This caused 36.7μs glitch instead of 52.2μs glitch - DIFFERENT but still corrupt
    // Root cause is NOT buffer count - reverting to investigate buffer size threshold
    // (Removed 2-buffer bypass code)

    // Calculate target bytes per buffer (divide total into chunks)
    size_t bytes_per_buffer = (params.totalBytes + effective_ring_count - 1)
                              / effective_ring_count;

    // LED boundary alignment constant. totalBytes is bytes per lane, so one
    // LED boundary is 3 RGB bytes; output expansion accounts for dataWidth.
    size_t bytes_per_led_all_lanes = 3;

    // Calculate maximum input bytes that fit in one buffer
    // (reuse calc object from above to avoid duplication)
    size_t reset_padding = calc.resetPaddingBytes(params.resetUs);
    size_t fixed_overhead = calc.boundaryPaddingBytes() + reset_padding;
    if (fixed_overhead >= params.ringBufferCapacity) {
        return 0;
    }
    size_t available_capacity = params.ringBufferCapacity - fixed_overhead;
    size_t max_input_bytes_per_buffer = available_capacity / expansionFactor;

    // CRITICAL: If ALL data fits in one buffer, use single buffer to avoid DMA gap.
    // The PARLIO peripheral has a ~20µs gap between DMA buffer transitions
    // (hardware limitation) that corrupts WS2812 signal timing.
    // calculateRingBufferCapacity() already sizes buffers to hold full frames
    // when possible, so honor that by using effective_ring_count=1 here.
    if (max_input_bytes_per_buffer >= params.totalBytes) {
        effective_ring_count = 1;
        bytes_per_buffer = params.totalBytes;
    }

    // Cap bytes_per_buffer at ring buffer capacity
    if (bytes_per_buffer > max_input_bytes_per_buffer) {
        bytes_per_buffer = max_input_bytes_per_buffer;
    }

    // LED boundary alignment: Round DOWN to nearest multiple of (3 bytes × lane count)
    bytes_per_buffer = (bytes_per_buffer / bytes_per_led_all_lanes) * bytes_per_led_all_lanes;

    // Edge case: Ensure at least one LED across all lanes per buffer if data exists
    if (bytes_per_buffer < bytes_per_led_all_lanes && params.totalBytes >= bytes_per_led_all_lanes) {
        bytes_per_buffer = bytes_per_led_all_lanes;
    }

    // Determine if this is the last buffer (use effective ring count, not hardcoded constant)
    bool is_last_buffer = (params.ringCount >= effective_ring_count - 1) ||
                          (bytes_remaining <= bytes_per_buffer);

    // Calculate byte count for this buffer
    size_t byte_count;
    if (is_last_buffer) {
        // Last buffer takes all remaining bytes, but cap at buffer capacity
        byte_count = bytes_remaining;
        if (byte_count > max_input_bytes_per_buffer) {
            byte_count = max_input_bytes_per_buffer;
        }
    } else {
        byte_count = bytes_per_buffer;
    }

    // Handle edge case: zero byte_count when data remains
    // (can happen when bytes_per_buffer rounds down to 0 for partial LEDs)
    if (byte_count == 0 && bytes_remaining > 0) {
        byte_count = bytes_remaining;
        if (byte_count > max_input_bytes_per_buffer) {
            byte_count = max_input_bytes_per_buffer;
        }
    }

    // CRITICAL: Cap byte_count at lane stride to prevent buffer overflow
    // The populateDmaBuffer() function accesses mScratchBuffer using:
    //   mScratchBuffer[lane * mLaneStride + startByte + byteOffset]
    // where byteOffset ranges from 0 to byteCount-1.
    // If byteCount > mLaneStride, then for lane > 0, the access will exceed buffer bounds.
    if (byte_count > params.laneStride) {
        byte_count = params.laneStride;
    }

    return byte_count;
}

//=============================================================================
// ParlioEngine - Singleton Implementation
//=============================================================================

ParlioEngine::ParlioEngine() FL_NO_EXCEPT
    : mInitialized(false),
      mDataWidth(0),
      mActualChannels(0),
      mDummyLanes(0),
      mPeripheral(nullptr),
      mTimingT1Ns(0),
      mTimingT2Ns(0),
      mTimingT3Ns(0),
      mAllowWave3(true),
      mResetUs(0),
      mUseWave3(false),
      mClockFreqHz(8000000),
      mEncodingMode(EncodingMode::CLOCKLESS),
      mSpiClockHz(0),
      mIsrContext(),
      mMainTaskHandle(nullptr),
      mPollNeededCallback(),
      mRingBuffer(),
      mRingBufferCapacity(0),
      mRingBufferCount(ParlioRingBuffer3::RING_BUFFER_COUNT),
      mBufferReserve(0),
      mMissingBufferBytes(0),
      mScratchBuffer(nullptr),
      mLaneStride(0),
      mErrorOccurred(false),
      mTxUnitEnabled(false),
      mSizedLaneBytes(0) {
    FL_LOG_PARLIO("PARLIO_INIT: Constructor entered");
}

ParlioEngine::~ParlioEngine() {
    stopRefill();

    // Wait for any active transmissions to complete
    u32 start = mPeripheral ? mPeripheral->millis() : 0;
    while (isTransmitting()) {
        if (mPeripheral && (mPeripheral->millis() - start >= 2000)) {
            FL_LOG_PARLIO("PARLIO: Engine destructor timeout waiting for transmission");
            break;
        }
        if (mPeripheral) mPeripheral->delayMicroseconds(100);
    }

    // Clean up PARLIO peripheral
    if (mPeripheral != nullptr) {
        // Wait for any pending transmissions (with timeout)
        if (!mPeripheral->waitAllDone(1000)) {
            FL_LOG_PARLIO("PARLIO: Wait for transmission timeout during cleanup");
        }

        // Disable peripheral (only if currently enabled)
        if (mTxUnitEnabled) {
            if (!mPeripheral->disable()) {
                FL_LOG_PARLIO("PARLIO: Failed to disable peripheral");
            }
            mTxUnitEnabled = false;
        }

        // Delete peripheral (unique_ptr handles cleanup automatically)
        mPeripheral = nullptr;
    }

    // DMA buffers and waveform expansion buffer are automatically freed
    // by fl::unique_ptr destructors (RAII)

#ifdef FL_DEBUG
    // Clean up debug task
    if (mDebugTask.is_valid()) {
        // Signal task to exit by setting flags to false (task checks: while (mTransmitting || mStreamComplete))
        if (mIsrContext) {
            mIsrContext->mTransmitting.store(false, fl::memory_order_release);
            mIsrContext->mStreamComplete.store(false, fl::memory_order_release);
        }
        // Give task time to self-delete (task calls fl::task::exit_current() at end)
        // Task sleeps for 500ms, so we need to wait at least 500ms for it to wake up and check flags
        // Use 600ms to be safe
        if (mPeripheral) {
            mPeripheral->delay(600);
        }

        // Task should have self-deleted by now (via fl::task::exit_current())
        // Cancel the task to release resources (task object cleaned up automatically)
        mDebugTask.cancel();
    }
#endif

    // Clean up ring buffer (unique_ptr handles deletion automatically)
    mRingBuffer.reset();

    // Clean up IsrContext (unique_ptr handles deletion automatically)
    mIsrContext.reset();

    // Clear state
    mPins.clear();
}

ParlioEngine& ParlioEngine::getInstance() FL_NO_EXCEPT {
    return fl::Singleton<ParlioEngine>::instance();
}

void ParlioEngine::setPollNeededCallback(IChannelDriver::PollNeededCallback callback) FL_NO_EXCEPT {
    mPollNeededCallback.set(callback);
}

void ParlioEngine::cleanup() FL_NO_EXCEPT {
#ifdef FL_DEBUG
    // Clean up debug task only - singleton remains alive
    // This is called before DLL unload to properly join threads
    if (mDebugTask.is_valid()) {
        // Signal task to exit by setting flags to false
        if (mIsrContext) {
            mIsrContext->mTransmitting.store(false, fl::memory_order_release);
            mIsrContext->mStreamComplete.store(false, fl::memory_order_release);
        }
        // Give task time to self-delete (task sleeps for 500ms)
        if (mPeripheral) {
            mPeripheral->delay(600);
        }
        // Cancel the task to release resources
        mDebugTask.cancel();
    }
#endif
}

#ifdef FL_DEBUG
//=============================================================================
// Debug Task - Periodic ISR State Logging
//=============================================================================

/// @brief Low-priority debug task that periodically logs ISR state
/// @param arg Pointer to ParlioEngine instance
///
/// This task runs every 500ms during transmission and prints ISR debug counters
/// to help diagnose crashes and timing issues. Per LOOP.md iteration 5 instructions.
void ParlioEngine::debugTaskFunction(void* arg) FL_NO_EXCEPT {
    auto *self = static_cast<ParlioEngine *>(arg);
    if (!self || !self->mIsrContext || !self->mPeripheral) {
        // Cannot proceed without valid context - self-delete
        fl::task::exit_current();
        return;  // UNREACHABLE on ESP32
    }

    ParlioIsrContext *ctx = self->mIsrContext.get();

    // Loop while transmission is active
    while (ctx->mTransmitting.load(fl::memory_order_acquire) ||
           ctx->mStreamComplete.load(fl::memory_order_acquire)) {
        // Wait 500ms between prints
        if (self->mPeripheral) {
            self->mPeripheral->delay(500);
        }

        const bool transmitting =
            ctx->mTransmitting.load(fl::memory_order_acquire);
        const bool stream_complete =
            ctx->mStreamComplete.load(fl::memory_order_acquire);
        const bool hardware_idle =
            ctx->mHardwareIdle.load(fl::memory_order_acquire);

        // Print ISR debug state (using FL_LOG_PARLIO which is safe from task context)
        FL_LOG_PARLIO("ISR_STATE: txDone=" << ctx->mDebugTxDoneCount << " refills=" << ctx->mDebugRefillCount << " ring_count=" << (ctx->mChunksEncoded - ctx->mChunksCompleted) << " bytes_tx=" << ctx->mBytesTransmitted << "/" << ctx->mTotalBytes << " transmitting=" << ((transmitting ? "YES" : "NO")) << " complete=" << ((stream_complete ? "YES" : "NO")) << " hw_idle=" << ((hardware_idle ? "YES" : "NO")));

        // Check for ring buffer underrun (CRITICAL ERROR per LOOP.md)
        if (hardware_idle && transmitting) {
            FL_ERROR("PARLIO: BUFFER UNDERRUN DETECTED - Hardware idle with empty ring during transmission | bytes_tx=" << ctx->mBytesTransmitted << "/" << ctx->mTotalBytes);
            // DO NOT restart PARLIO - per LOOP.md this is a critical error
            // Exit task and let main thread detect the error
            break;
        }

        // Exit if transmission complete
        if (stream_complete && !transmitting) {
            break;
        }
    }

    // Task is shutting down - self-delete
    fl::task::exit_current();
    // UNREACHABLE CODE on ESP32
}
#endif  // FL_DEBUG

//=============================================================================
// ISR Callback - Hardware Transmission Completion
//=============================================================================

// ============================================================================
// ⚠️ ⚠️ ⚠️  CRITICAL ISR SAFETY RULES - READ BEFORE MODIFYING ⚠️ ⚠️ ⚠️
// ============================================================================
//
// This function runs in INTERRUPT CONTEXT with EXTREMELY strict constraints:
//
// 1. ❌ ABSOLUTELY NO LOGGING (FL_LOG_PARLIO, FL_WARN, FL_ERROR, printf, etc.)
//    - Logging can cause watchdog timeouts, crashes, or system instability
//    - Even "ISR-safe" logging can introduce unacceptable latency
//    - If you need to debug, use GPIO toggling or counters instead
//
// 2. ❌ NO BLOCKING OPERATIONS (mutex, delay, heap allocation, etc.)
//    - ISRs must complete in microseconds, not milliseconds
//    - Any blocking operation will crash the system
//
// 3. ✅ ONLY USE ISR-SAFE FREERTOS FUNCTIONS (xSemaphoreGiveFromISR, etc.)
//    - Always pass higherPriorityTaskWoken and return its value
//    - Never use non-ISR variants (xSemaphoreGive, etc.)
//
// 4. ✅ MINIMIZE EXECUTION TIME
//    - Keep ISR as short as possible (ideally <10µs)
//    - Defer complex work to main thread via flags/semaphores
//
// If the system crashes after you modify this function:
// - First suspect: Did you add logging?
// - Second suspect: Did you add blocking operations?
// - Third suspect: Did you increase execution time?
//
// ============================================================================
#ifdef FL_IS_ESP32
IRAM_ATTR
#endif
FL_OPTIMIZE_FUNCTION bool
ParlioEngine::txDoneCallback(void* tx_unit,
                              const void *edata, void *user_ctx) FL_NO_EXCEPT {
    // ⚠️  ISR CONTEXT - NO LOGGING ALLOWED - SEE FUNCTION HEADER ⚠️
    (void)tx_unit;  // Opaque handle (not used in this callback)
    (void)edata;

    auto *self = static_cast<ParlioEngine *>(user_ctx);
    if (!self || !self->mIsrContext) {
        return false;
    }

    // ISR Context - no logging allowed per linter rules
    // Even in stub mode, ISR functions cannot use FL_WARN/FL_DBG/FL_LOG_PARLIO

    // Access ISR state via cache-aligned ParlioIsrContext struct
    ParlioIsrContext *ctx = self->mIsrContext.get();

    // Debug: Increment txDoneCallback counter and timestamp
    ctx->mDebugTxDoneCount = ctx->mDebugTxDoneCount + 1;
    ctx->mDebugTotalTxDoneCount = ctx->mDebugTotalTxDoneCount + 1;
    ctx->mDebugLastTxDoneTime = self->mPeripheral->getMicroseconds();

    // Increment ISR call counter
    ctx->mIsrCount++;

    // Pieces go out in ring order from slot 0. input_sizes[] counts source
    // bytes only: the DMA size includes the reset padding.
    size_t input_bytes = self->mRingBuffer->input_sizes[ctx->mChunksCompleted % ParlioRingBuffer3::RING_BUFFER_COUNT];
    if (ctx->mBytesTransmitted + input_bytes > ctx->mTotalBytes) {
        input_bytes = (ctx->mBytesTransmitted < ctx->mTotalBytes)
                          ? (ctx->mTotalBytes - ctx->mBytesTransmitted)
                          : 0;
    }
    ctx->mBytesTransmitted += input_bytes;
    ctx->mCurrentByte += input_bytes;
    ctx->mChunksCompleted = ctx->mChunksCompleted + 1;

    if (ctx->mBytesTransmitted >= ctx->mTotalBytes) {
        ctx->mTransmissionActive.store(false, fl::memory_order_release);
        ctx->mEndTimeUs = ctx->mDebugLastTxDoneTime;
        ctx->mStreamComplete.store(true, fl::memory_order_release);
        self->mPollNeededCallback.invoke();
        return false; // No tasks woken
    }

#if !FL_PARLIO_EAGER_QUEUE
    if (ctx->mChunksSubmitted.load() != ctx->mChunksEncoded && !self->submitNextChunk()) {
        self->mPollNeededCallback.invoke();
        return false;
    }
#endif

    // The line stays LOW until this returns, and on some chips every line of
    // code here is a cache miss. So only one test for the usual case.
    if (static_cast<i32>(ctx->mChunksAccepted.load(fl::memory_order_acquire) - ctx->mChunksCompleted) <= 0 &&
        self->queueRanEmpty()) {
        return false;
    }

    if (ctx->mNextByteOffset < ctx->mTotalBytes) {
        // Not encoded here: the IDF starts the next queued piece only after
        // this callback returns, and the line stays LOW until then.
        self->mPeripheral->requestRefill();
    }
    return false;
}
// ============================================================================
// END OF ISR - Remember: NO LOGGING, NO BLOCKING, MINIMIZE EXECUTION TIME
// ============================================================================

//=============================================================================
// Refill - runs in the peripheral's high-priority task
//=============================================================================

/// In the interrupt, when no accepted piece is left. True: the frame has ended.
FL_NO_INLINE bool FL_IRAM ParlioEngine::queueRanEmpty() FL_NO_EXCEPT {
    ParlioIsrContext* ctx = mIsrContext.get();
    if (ctx->mRingError.load(fl::memory_order_acquire)) {
        return true; // already; this piece was still queued
    }
#if FL_PARLIO_EAGER_QUEUE
    if (mMayPause) {
        return false; // the clock stops with the data, so these LEDs just wait
    }
#endif
    if (ctx->mChunksSubmitted.load(fl::memory_order_seq_cst) == ctx->mChunksCompleted) {
        // The line idles from here on. A piece that is encoded but not
        // submitted does not help.
        endFrameLate();
        return true;
    }
    // The next piece is inside transmit(). submitNextChunk() decides.
    const u32 now = static_cast<u32>(ctx->mDebugLastTxDoneTime);
    ctx->mDrySinceUs.store(now != 0 ? now : 1, fl::memory_order_seq_cst);
    return false;
}

/// The line idled too long before the next piece. The LEDs may have latched and
/// would show the rest of the frame from LED 0, so end the frame instead.
void FL_IRAM ParlioEngine::endFrameLate() FL_NO_EXCEPT {
    ParlioIsrContext* ctx = mIsrContext.get();
    ctx->mRefillEnabled.store(false);
    ctx->mHardwareIdle.store(true, fl::memory_order_release);
    ctx->mUnderrunCount = ctx->mUnderrunCount + 1;
    ctx->mRingError.store(true, fl::memory_order_seq_cst);
    mErrorOccurred.store(true, fl::memory_order_release);
    mPollNeededCallback.invoke();
}

FL_OPTIMIZE_FUNCTION bool FL_IRAM ParlioEngine::submitNextChunk() FL_NO_EXCEPT {
    // The latch time of the first WS2812B. Only applies when the queue ran
    // empty while transmit() was running, so that it is not known how long the
    // line idled, if at all; this is the most it can have been.
    constexpr i32 kMaxPauseUs = 50;

    ParlioIsrContext* ctx = mIsrContext.get();
    const u32 piece = ctx->mChunksSubmitted.load();
    const size_t slot = piece % ParlioRingBuffer3::RING_BUFFER_COUNT;
    ctx->mDrySinceUs.store(0, fl::memory_order_seq_cst);
    // Count it first: the piece may end before transmit() returns.
    ctx->mChunksSubmitted.store(piece + 1, fl::memory_order_seq_cst);
    if (ctx->mRingError.load(fl::memory_order_seq_cst)) {
        return false; // the interrupt found the queue empty just before
    }
    if (!mPeripheral->transmit(mRingBuffer->ptrs[slot], mRingBuffer->sizes[slot] * 8, 0x0000)) {
        ctx->mRefillEnabled.store(false);
        ctx->mRingError.store(true, fl::memory_order_release);
        mErrorOccurred.store(true, fl::memory_order_release);
        return false;
    }
    ctx->mChunksAccepted.store(piece + 1, fl::memory_order_seq_cst);
    const u32 dry_since = ctx->mDrySinceUs.load(fl::memory_order_seq_cst);
    if (dry_since != 0 &&
        static_cast<i32>(static_cast<u32>(mPeripheral->getMicroseconds()) - dry_since) > kMaxPauseUs) {
        endFrameLate();
        return false;
    }
    return true;
}

void ParlioEngine::refillCallback(void* user_data) FL_NO_EXCEPT {
    auto* self = static_cast<ParlioEngine*>(user_data);
    ParlioIsrContext* ctx = self->mIsrContext.get();
    if (!ctx) {
        return;
    }
    // Sequentially consistent, as in stopRefill(): one of the two sees the
    // other, also when they run on two cores.
    ctx->mRefillBusy.store(true, fl::memory_order_seq_cst);
    if (ctx->mRefillEnabled.load(fl::memory_order_seq_cst)) {
        ctx->mDebugRefillCount = ctx->mDebugRefillCount + 1;
        while (self->hasRingSpace() && ctx->mNextByteOffset < ctx->mTotalBytes) {
            self->populateNextDMABuffer();
            // The interrupt ends the frame if the queue ran dry meanwhile.
            if (self->mErrorOccurred.load(fl::memory_order_acquire) || !ctx->mRefillEnabled.load()) {
                break;
            }
#if FL_PARLIO_EAGER_QUEUE
            if (!self->submitNextChunk()) {
                break;
            }
#endif
        }
    }
    ctx->mRefillBusy.store(false);
}

void ParlioEngine::stopRefill() FL_NO_EXCEPT {
    if (!mIsrContext) {
        return;
    }
    mIsrContext->mRefillEnabled.store(false, fl::memory_order_seq_cst);
    while (mIsrContext->mRefillBusy.load(fl::memory_order_seq_cst)) {
        mPeripheral->delayMicroseconds(10);
    }
}

//=============================================================================
// DMA Buffer Population - Wave8 Waveform Generation
//=============================================================================

/// @brief Populate a DMA buffer with waveform data for a byte range
///
/// Two-stage processing model (repeated for each byte position):
///   Stage 1: Generate wave8bytes for ALL lanes → staging buffer (waveform_expansion_buffer)
///   Stage 2: Transpose staging buffer → DMA output buffer (bit-packed PARLIO format)
///
/// @param outputBuffer DMA buffer to populate (pre-allocated and pre-zeroed)
/// @param outputBufferCapacity Maximum size of output buffer
/// @param startByte Starting byte offset in source data
/// @param byteCount Number of bytes to process
/// @param outputBytesWritten [out] Number of bytes written to output buffer
/// @return true on success, false on error (buffer overflow, etc.)
FL_OPTIMIZE_FUNCTION bool FL_IRAM
ParlioEngine::populateDmaBuffer(u8* outputBuffer,
                                 size_t outputBufferCapacity,
                                 size_t startByte,
                                 size_t byteCount,
                                 size_t& outputBytesWritten) FL_NO_EXCEPT {
    // SPI mode: delegate to SPI-specific encoding
    if (mEncodingMode == EncodingMode::SPI) {
        return populateDmaBufferSpi(outputBuffer, outputBufferCapacity,
                                     startByte, byteCount, outputBytesWritten);
    }

    // === Clockless (Wave8 or Wave3) encoding follows ===
    size_t outputIdx = 0;
    size_t byteOffset = 0;

    // Use calculator for padding and transpose block size
    ParlioBufferCalculator calc{mDataWidth, mUseWave3, mClockFreqHz};
    size_t blockSize = calc.transposeBlockSize();

    // ═══════════════════════════════════════════════════════════════
    // PHASE 1: Insert front padding
    // ═══════════════════════════════════════════════════════════════
    // Only add front padding on the FIRST byte of transmission
    bool is_first_byte = (startByte == 0);

    if (is_first_byte) {
        const size_t front_padding_total = calc.frontPaddingBytes();

        // Boundary check
        if (outputIdx + front_padding_total > outputBufferCapacity) {
            // Buffer overflow - cannot log in hot path (causes 98× slowdown)
            // Error will be detected by caller via return false
            outputBytesWritten = outputIdx;
            return false;
        }

        if (front_padding_total > 0) {
            fl::isr::memset_zero(outputBuffer + outputIdx, front_padding_total);
        }
        outputIdx += front_padding_total;
    }

    // Process one byte position at a time using wave transpose functions
    // These functions combine expansion + transposition in one step with minimal memory overhead

    while (byteOffset < byteCount) {
        // Check if enough space for this block
        if (outputIdx + blockSize > outputBufferCapacity) {
            // Buffer overflow - return error immediately
            outputBytesWritten = outputIdx;
            return false;
        }

        // Prepare lane bytes for transposition
        // Use stack-allocated temporary arrays sized for the actual data width
        // Dispatch to appropriate transpose function based on data width and wave mode

        if (mUseWave3) {
            // === Wave3 encoding path ===
            if (mDataWidth == 1) {
                u8 byte_value = (mActualChannels > 0)
                    ? mScratchBuffer[0 * mLaneStride + startByte + byteOffset]
                    : 0;

                Wave3Byte wave3_output;
                fl::detail::wave3_convert_byte_to_wave3byte(byte_value, mWaveLookup.wave3, &wave3_output);

                fl::memcpy(outputBuffer + outputIdx, &wave3_output, sizeof(Wave3Byte));
                outputIdx += sizeof(Wave3Byte);
            } else if (mDataWidth == 2) {
                u8 lanes[2];
                lanes[0] = (mActualChannels > 1)
                    ? mScratchBuffer[1 * mLaneStride + startByte + byteOffset]
                    : 0;
                lanes[1] = (mActualChannels > 0)
                    ? mScratchBuffer[0 * mLaneStride + startByte + byteOffset]
                    : 0;

                // #2548 L2: write transpose result directly into DMA buffer
                // (capacity pre-validated by the `outputIdx + blockSize > outputBufferCapacity`
                //  check at the top of this loop). Skips the 128-B stack round-trip.
                fl::wave3Transpose_2(reinterpret_cast<const u8(&)[2]>(lanes), mWaveLookup.wave3, // ok reinterpret cast - array reference type conversion
                                    *reinterpret_cast<u8(*)[2 * sizeof(Wave3Byte)]>(outputBuffer + outputIdx)); // ok reinterpret cast - direct write to DMA buffer (#2548 L2)
                outputIdx += blockSize;
            } else if (mDataWidth == 4) {
                u8 lanes[4];
                for (size_t lane = 0; lane < 4; lane++) {
                    lanes[lane] = (lane < mActualChannels)
                        ? mScratchBuffer[lane * mLaneStride + startByte + byteOffset]
                        : 0;
                }

                fl::wave3Transpose_4(reinterpret_cast<const u8(&)[4]>(lanes), mWaveLookup.wave3, // ok reinterpret cast - array reference type conversion
                                    *reinterpret_cast<u8(*)[4 * sizeof(Wave3Byte)]>(outputBuffer + outputIdx)); // ok reinterpret cast - direct write to DMA buffer (#2548 L2)
                outputIdx += blockSize;
            } else if (mDataWidth == 8) {
                u8 lanes[8];
                for (size_t lane = 0; lane < 8; lane++) {
                    lanes[lane] = (lane < mActualChannels)
                        ? mScratchBuffer[lane * mLaneStride + startByte + byteOffset]
                        : 0;
                }

                fl::wave3Transpose_8(reinterpret_cast<const u8(&)[8]>(lanes), mWaveLookup.wave3, // ok reinterpret cast - array reference type conversion
                                    *reinterpret_cast<u8(*)[8 * sizeof(Wave3Byte)]>(outputBuffer + outputIdx)); // ok reinterpret cast - direct write to DMA buffer (#2548 L2)
                outputIdx += blockSize;
            } else if (mDataWidth == 16) {
                u8 lanes[16];
                for (size_t lane = 0; lane < 16; lane++) {
                    lanes[lane] = (lane < mActualChannels)
                        ? mScratchBuffer[lane * mLaneStride + startByte + byteOffset]
                        : 0;
                }

                fl::wave3Transpose_16(reinterpret_cast<const u8(&)[16]>(lanes), mWaveLookup.wave3, // ok reinterpret cast - array reference type conversion
                                     *reinterpret_cast<u8(*)[16 * sizeof(Wave3Byte)]>(outputBuffer + outputIdx)); // ok reinterpret cast - direct write to DMA buffer (#2548 L2)
                outputIdx += blockSize;
            } else {
                outputBytesWritten = outputIdx;
                return false;
            }
        } else {
            // === Wave8 encoding path ===
            if (mDataWidth == 1) {
                // Single-lane mode: Convert byte directly to Wave8Byte WITHOUT interleaving
                // For single-lane, we don't want 2-lane transpose which would interleave
                // lane[0] with dummy lane[1] padding
                u8 byte_value = (mActualChannels > 0)
                    ? mScratchBuffer[0 * mLaneStride + startByte + byteOffset]
                    : 0;

                Wave8Byte wave8_output;
                fl::detail::wave8_expand_byte(byte_value, mWaveLookup.wave8, &wave8_output);

                // MSB bit packing: Wave8Bit stores pulses MSB-first, PARLIO MSB packing required
                // (Hardware validation confirms MSB packing is correct for Wave8 format)

                fl::memcpy(outputBuffer + outputIdx, &wave8_output, sizeof(Wave8Byte));
                outputIdx += sizeof(Wave8Byte);
            } else if (mDataWidth == 2) {
                // Two-lane mode: Use 2-lane transpose to interleave lanes
                // CRITICAL: FL_WAVE8_SPREAD_TO_16 puts lanes[0] in ODD bits → data_line[1],
                // and lanes[1] in EVEN bits → data_line[0].
                // PARLIO maps data_line[0]=pins[0]=channel0_pin, data_line[1]=pins[1]=channel1_pin.
                // To send channel 0's data on channel 0's pin (data_line[0] = EVEN bits),
                // channel 0 data must go in lanes[1] and channel 1 data in lanes[0].
                u8 lanes[2];
                lanes[0] = (mActualChannels > 1)
                    ? mScratchBuffer[1 * mLaneStride + startByte + byteOffset]
                    : 0;
                lanes[1] = (mActualChannels > 0)
                    ? mScratchBuffer[0 * mLaneStride + startByte + byteOffset]
                    : 0;

                // #2548 L2: write transpose result directly into DMA buffer
                // (capacity pre-validated by the `outputIdx + blockSize > outputBufferCapacity`
                //  check at the top of this loop). Skips the 128-B stack round-trip.
                // #2548 BF1: chipset-aware direct encode (skips byte_lut).
                fl::wave8Transpose_2_bf1(reinterpret_cast<const u8(&)[2]>(lanes), mWaveLookup.wave8, // ok reinterpret cast - array reference type conversion
                                    *reinterpret_cast<u8(*)[2 * sizeof(Wave8Byte)]>(outputBuffer + outputIdx)); // ok reinterpret cast - direct write to DMA buffer (#2548 BF1)
                outputIdx += blockSize;
            } else if (mDataWidth == 4) {
                u8 lanes[4];
                for (size_t lane = 0; lane < 4; lane++) {
                    lanes[lane] = (lane < mActualChannels)
                        ? mScratchBuffer[lane * mLaneStride + startByte + byteOffset]
                        : 0;
                }

                // #2548 BF1: chipset-aware direct encode (skips byte_lut).
                fl::wave8Transpose_4_bf1(reinterpret_cast<const u8(&)[4]>(lanes), mWaveLookup.wave8, // ok reinterpret cast - array reference type conversion
                                    *reinterpret_cast<u8(*)[4 * sizeof(Wave8Byte)]>(outputBuffer + outputIdx)); // ok reinterpret cast - direct write to DMA buffer (#2548 BF1)
                outputIdx += blockSize;
            } else if (mDataWidth == 8) {
                u8 lanes[8];
                for (size_t lane = 0; lane < 8; lane++) {
                    lanes[lane] = (lane < mActualChannels)
                        ? mScratchBuffer[lane * mLaneStride + startByte + byteOffset]
                        : 0;
                }

                // #2548 BF1: chipset-aware direct encode (skips byte_lut).
                fl::wave8Transpose_8_bf1(reinterpret_cast<const u8(&)[8]>(lanes), mWaveLookup.wave8, // ok reinterpret cast - array reference type conversion
                                    *reinterpret_cast<u8(*)[8 * sizeof(Wave8Byte)]>(outputBuffer + outputIdx)); // ok reinterpret cast - direct write to DMA buffer (#2548 BF1)
                outputIdx += blockSize;
            } else if (mDataWidth == 16) {
                u8 lanes_a[16];
                for (size_t lane = 0; lane < 16; lane++) {
                    lanes_a[lane] = (lane < mActualChannels)
                        ? mScratchBuffer[lane * mLaneStride + startByte + byteOffset]
                        : 0;
                }

                // #2548 BF1 dispatch (chipset-aware direct encode, deep-dive):
                //   ≥4 remaining → wave8Transpose_16x4_bf1_pipe4 (5.49× vs baseline)
                //   ≥1 remaining → wave8Transpose_16_bf1 (2.16× vs baseline)
                // Both bypass the byte_lut expand stage entirely — they call
                // spread_transpose16_symbol ONCE per byte-position on the input
                // bytes directly (vs current 8 calls + 16 byte-LUT loads). The
                // bf1_pipe4 fusion also gives cross-position ILP for free.
                // Bit-identical to wave8Transpose_16 for any Wave8 chipset.
                if (byteOffset + 3 < byteCount
                    && outputIdx + 4 * blockSize <= outputBufferCapacity) {
                    u8 lanes_b[16];
                    u8 lanes_c[16];
                    u8 lanes_d[16];
                    for (size_t lane = 0; lane < 16; lane++) {
                        const u8 *base = mScratchBuffer + lane * mLaneStride + startByte;
                        const bool active = (lane < mActualChannels);
                        lanes_b[lane] = active ? base[byteOffset + 1] : 0;
                        lanes_c[lane] = active ? base[byteOffset + 2] : 0;
                        lanes_d[lane] = active ? base[byteOffset + 3] : 0;
                    }
                    fl::wave8Transpose_16x4_bf1_pipe4(
                        reinterpret_cast<const u8(&)[16]>(lanes_a), // ok reinterpret cast - array reference type conversion
                        reinterpret_cast<const u8(&)[16]>(lanes_b), // ok reinterpret cast - array reference type conversion
                        reinterpret_cast<const u8(&)[16]>(lanes_c), // ok reinterpret cast - array reference type conversion
                        reinterpret_cast<const u8(&)[16]>(lanes_d), // ok reinterpret cast - array reference type conversion
                        mWaveLookup.wave8,
                        *reinterpret_cast<u8(*)[16 * sizeof(Wave8Byte)]>(outputBuffer + outputIdx),                      // ok reinterpret cast - direct write to DMA buffer (#2548)
                        *reinterpret_cast<u8(*)[16 * sizeof(Wave8Byte)]>(outputBuffer + outputIdx + blockSize),          // ok reinterpret cast - direct write to DMA buffer (#2548)
                        *reinterpret_cast<u8(*)[16 * sizeof(Wave8Byte)]>(outputBuffer + outputIdx + 2 * blockSize),      // ok reinterpret cast - direct write to DMA buffer (#2548)
                        *reinterpret_cast<u8(*)[16 * sizeof(Wave8Byte)]>(outputBuffer + outputIdx + 3 * blockSize));     // ok reinterpret cast - direct write to DMA buffer (#2548)
                    outputIdx += 4 * blockSize;
                    byteOffset += 3;  // outer loop also does ++byteOffset → net +4
                } else {
                    fl::wave8Transpose_16_bf1(
                        reinterpret_cast<const u8(&)[16]>(lanes_a), mWaveLookup.wave8, // ok reinterpret cast - array reference type conversion
                        *reinterpret_cast<u8(*)[16 * sizeof(Wave8Byte)]>(outputBuffer + outputIdx)); // ok reinterpret cast - direct write to DMA buffer (#2548 BF1)
                    outputIdx += blockSize;
                }
            } else {
                // Invalid data width - should never happen (validated in initialize())
                outputBytesWritten = outputIdx;
                return false;
            }
        }

        byteOffset++;
    }

    // ═══════════════════════════════════════════════════════════════
    // STAGE 3: Append back padding
    // ═══════════════════════════════════════════════════════════════
    // Only append back padding on the LAST byte of transmission
    // (when processing the final byte in the total byte range)
    bool is_last_byte = (startByte + byteCount >= mIsrContext->mTotalBytes);

    if (is_last_byte) {
        size_t back_pad_bytes = mUseWave3 ? 3 : 8;  // 1 Wave3Byte or 1 Wave8Byte per lane
        size_t back_padding_total = back_pad_bytes * mDataWidth;

        // Boundary check
        if (outputIdx + back_padding_total > outputBufferCapacity) {
            // Buffer overflow - cannot log in hot path (causes 98× slowdown)
            // Error will be detected by caller via return false
            outputBytesWritten = outputIdx;
            return false;
        }

        fl::isr::memset_zero(outputBuffer + outputIdx, back_padding_total);
        outputIdx += back_padding_total;
    }

    // ═══════════════════════════════════════════════════════════════
    // STAGE 4: Append reset time padding (all-zero bytes)
    // ═══════════════════════════════════════════════════════════════
    // Only append reset padding on the LAST byte of transmission
    // (when processing the final byte in the total byte range)

    if (is_last_byte && mResetUs > 0) {
        // Calculate reset padding bytes needed (uses wave mode and clock freq)
        size_t reset_padding_bytes = calc.resetPaddingBytes(mResetUs);

        // Boundary check: Ensure padding fits in output buffer
        if (outputIdx + reset_padding_bytes > outputBufferCapacity) {
            // Buffer overflow - cannot log in hot path (causes 98× slowdown)
            // Error will be detected by caller via return false
            outputBytesWritten = outputIdx;
            return false;
        }

        // Append all-zero bytes (LOW signal for reset duration)
        fl::isr::memset_zero(outputBuffer + outputIdx, reset_padding_bytes);
        outputIdx += reset_padding_bytes;
    }

    outputBytesWritten = outputIdx;
    return true;
}

//=============================================================================
// Ring Buffer Management - Incremental Population Architecture
//=============================================================================

bool ParlioEngine::hasRingSpace() const FL_NO_EXCEPT {
    if (!mIsrContext) {
        return false;
    }

    // A buffer is taken until its transfer has ended, not until it starts.
    return mIsrContext->mChunksEncoded - mIsrContext->mChunksCompleted <
           ParlioRingBuffer3::RING_BUFFER_COUNT;
}


void ParlioEngine::sizeRingBuffers(const ParlioBufferCalculator& calc,
                                  size_t laneBytes,
                                  size_t totalCapBytes) FL_NO_EXCEPT {
    const size_t raw_capacity = calc.calculateRingBufferCapacity(
        laneBytes, mResetUs, ParlioRingBuffer3::RING_BUFFER_COUNT, totalCapBytes);
    mRingBufferCount = calc.ringBufferCount(
        laneBytes, mResetUs, ParlioRingBuffer3::RING_BUFFER_COUNT, totalCapBytes);
    const bool reserve = mRingBufferCount == 1 && mBufferReserve > raw_capacity;
    setRingBufferCapacity(reserve ? mBufferReserve : raw_capacity);
}

void ParlioEngine::setRingBufferCapacity(size_t bytes) FL_NO_EXCEPT {
    // Round up to 64-byte multiple: cache sync needs address AND size aligned.
    // The capacity is also the TX unit's max_transfer_size, so it stops at the
    // transfer limit. allocateDmaBuffer() rounds the allocation up again.
    const size_t aligned = ((bytes + 63) / 64) * 64;
    mRingBufferCapacity = aligned < ParlioBufferCalculator::kMaxTransferBytes
                              ? aligned
                              : ParlioBufferCalculator::kMaxTransferBytes;
}

bool ParlioEngine::allocateRingFor(const ParlioBufferCalculator& calc,
                                   size_t laneBytes, bool allowPieces) FL_NO_EXCEPT {
    if (parlioDmaPsramAvailable()) {
        sizeRingBuffers(calc, laneBytes, FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM);
        if (allocateRingBuffers()) {
            return true;
        }
    }
    sizeRingBuffers(calc, laneBytes, FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES);
    if (allocateRingBuffers()) {
        return true;
    }
    if (mRingBufferCount == 1) {
        if (!allowPieces) {
            mMissingBufferBytes = mRingBufferCapacity;
            return false;
        }
        // No free block holds the whole frame. Three smaller ones still get it
        // out, at the cost of a gap at each hand-over.
        FL_WARN_ONCE("PARLIO: no free DMA block of " << mRingBufferCapacity << " bytes");
        setRingBufferCapacity(calc.streamingBufferCapacity(laneBytes, mResetUs));
        mRingBufferCount = ParlioRingBuffer3::RING_BUFFER_COUNT;
        if (allocateRingBuffers()) {
            return true;
        }
    }

    // Try smaller pieces, but not below 2 ms each: the next one has to be
    // encoded before the queued ones are sent.
    // Clocked output: 2 ms at 1 MHz, less at a faster clock. APA102 may pause
    // anyway, and WS2801 reports a late piece.
    const size_t shortest = calc.mSpi ? 1024 : (mClockFreqHz / 500 * mDataWidth / 8 + 63) / 64 * 64;
    while (mRingBufferCapacity > shortest) {
        const size_t half = mRingBufferCapacity / 2;
        setRingBufferCapacity(half > shortest ? half : shortest);
        if (allocateRingBuffers()) {
            return true;
        }
    }
    warnNoMemory();
    return false;
}

void ParlioEngine::warnNoMemory() const FL_NO_EXCEPT {
    FL_WARN_ONCE("PARLIO: out of DMA memory, needs " << mRingBufferCount << " blocks of "
                 << mRingBufferCapacity << " bytes; LEDs are not updated until it is free");
}

bool ParlioEngine::fitsOneRingBuffer(size_t laneBytes) const FL_NO_EXCEPT {
    // Same fit test calculateBufferByteCount() applies at transmit time.
    return bufferCalculator().dmaBufferSize(laneBytes, mResetUs) <= mRingBufferCapacity;
}

ParlioBufferCalculator ParlioEngine::bufferCalculator() const FL_NO_EXCEPT {
    ParlioBufferCalculator calc{mDataWidth, mUseWave3, mClockFreqHz};
    calc.mSpi = mEncodingMode == EncodingMode::SPI;
    return calc;
}

bool ParlioEngine::ensureRingSlotsFor(size_t laneBytes) FL_NO_EXCEPT {
    if (!mRingBuffer || mRingBufferCount >= ParlioRingBuffer3::RING_BUFFER_COUNT ||
        fitsOneRingBuffer(laneBytes)) {
        return true;
    }
    for (size_t i = mRingBufferCount; i < ParlioRingBuffer3::RING_BUFFER_COUNT; i++) {
        u8* buffer = mPeripheral->allocateDmaBuffer(mRingBufferCapacity);
        if (!buffer) {
            return false;  // slots allocated so far stay owned by mRingBuffer
        }
        mRingBuffer->ptrs[i] = buffer;
        mRingBufferCount = i + 1;
    }
    return true;
}

bool ParlioEngine::allocateRingBuffers() FL_NO_EXCEPT {
    // One-time ring buffer allocation and initialization
    // Called once during initialize(), NOT per transmission
    // Buffers remain allocated, only POPULATED on-demand during transmission

    // Allocate 3 DMA buffers with cache alignment
    // CRITICAL FINDING: ESP32-C6 DMA memory architecture
    // - MALLOC_CAP_DMA allocates from NON-cacheable memory region (SRAM1)
    // - esp_cache_msync() returns ESP_ERR_INVALID_ARG for cacheable addresses
    // - MALLOC_CAP_INTERNAL allocates from cacheable memory region (SRAM0)
    // - PARLIO DMA can access both regions via system bus
    //
    // SOLUTION: Use MALLOC_CAP_DMA (non-cacheable) to eliminate cache sync errors
    // - Non-cacheable memory eliminates need for esp_cache_msync()
    // - Eliminates ESP-IDF cache errors that lead to system crashes
    // - Memory barriers (FL_MEMORY_BARRIER) provide ordering guarantees

    // Always release any existing ring buffers before checking heap headroom
    // and allocating replacements so retries never hold 2x DMA buffers.
    mRingBuffer.reset();

    u8* buffers[3] = {nullptr, nullptr, nullptr};

    if (!parlioDmaPsramAvailable() &&
        !parlioCanAllocateInternalDmaRing(mRingBufferCapacity, mRingBufferCount)) {
        FL_LOG_PARLIO("PARLIO: Insufficient DMA heap for " << mRingBufferCount << " ring buffers of " << mRingBufferCapacity << " bytes");
        return false;
    }

    // Allocate only the slots a frame can use (sizeRingBuffers()); a frame
    // that fits in one buffer never touches slots 1-2, which stay nullptr.
    for (size_t i = 0; i < mRingBufferCount; i++) {
        buffers[i] = mPeripheral->allocateDmaBuffer(mRingBufferCapacity);

        if (!buffers[i]) {
            FL_LOG_PARLIO("PARLIO: Failed to allocate ring buffer " << i << "/" << mRingBufferCount << " (requested " << mRingBufferCapacity << " bytes)");

            // Clean up any buffers we already allocated
            for (size_t j = 0; j < i; j++) {
                mPeripheral->freeDmaBuffer(buffers[j]);
            }
            return false;
        }

        // Note: No memset needed - heap_caps_aligned_calloc already zeros memory
    }

    // Create ring buffer with unique_ptr and cleanup callback
    // Capture mPeripheral pointer for cleanup lambda
    auto* peripheral = mPeripheral;
    mRingBuffer = fl::make_unique<ParlioRingBuffer3>(
        buffers[0], buffers[1], buffers[2],
        mRingBufferCapacity,
        [peripheral](u8* ptr) FL_NO_EXCEPT {
            peripheral->freeDmaBuffer(ptr);
        }
    );

    if (!mRingBuffer) {
        FL_LOG_PARLIO("PARLIO: Failed to allocate ring buffer structure");
        // Clean up DMA buffers
        for (size_t i = 0; i < mRingBufferCount; i++) {
            mPeripheral->freeDmaBuffer(buffers[i]);
        }
        return false;
    }

    return true;
}

//=============================================================================
// ⚠️  AI AGENT WARNING: CRITICAL PERFORMANCE HOT PATH - NO LOGGING ALLOWED ⚠️
//=============================================================================
//
// This function (populateNextDMABuffer) is called 20+ times per transmission
// in a tight loop competing with hardware timing. ANY logging here causes:
//
// - UART overhead: ~9ms per log call @ 115200 baud (80 chars/log)
// - CPU budget: Only 600μs available per buffer (hardware transmission time)
// - Performance impact: Logging causes 98× slowdown (1.2s vs 12ms)
// - Ring buffer underruns: Hardware drains faster than CPU can refill
//
// ❌ FORBIDDEN: FL_LOG_PARLIO, FL_WARN, FL_DBG, printf, Serial.print
// ✅ ALLOWED: Error conditions using FL_WARN (non-hot path, infrequent)
//
// If you need to debug this function:
// 1. Use a logic analyzer or oscilloscope (hardware timing)
// 2. Increment counters and log AFTER transmission completes
// 3. Enable logging ONLY for single-shot debugging, then remove
//
// See TASK.md UPDATE #2 and #3 for detailed investigation of logging impact.
//
//=============================================================================

FL_OPTIMIZE_FUNCTION bool FL_IRAM
ParlioEngine::populateNextDMABuffer() FL_NO_EXCEPT {
    // Incremental buffer population - called repeatedly to fill ring buffers
    // Returns true if more buffers need to be populated, false if all done

    if (!mIsrContext) {
        return false;
    }

    // Check if more data to process (use ISR context's mNextByteOffset)
    if (mIsrContext->mNextByteOffset >= mIsrContext->mTotalBytes) {
        return false; // No more source data
    }

    size_t ring_index = mIsrContext->mChunksEncoded % ParlioRingBuffer3::RING_BUFFER_COUNT;

    // Get ring buffer pointer (use cached pointer for optimization)
    u8 *outputBuffer = mRingBuffer->ptrs[ring_index];
    if (!outputBuffer) {
        //FL_WARN("PARLIO: Ring buffer " << ring_index << " not allocated");
        mErrorOccurred.store(true, fl::memory_order_release);
        return false;
    }

    // Calculate byte count using shared helper function
    // This centralizes the LED boundary alignment, capacity limits, and lane stride capping logic
    // See calculateBufferByteCount() for detailed documentation of the algorithm.
    BufferPopulationParams params;
    params.totalBytes = mIsrContext->mTotalBytes;
    params.nextByteOffset = mIsrContext->mNextByteOffset;
    params.ringCount = mIsrContext->mChunksEncoded - mIsrContext->mChunksCompleted;
    params.ringBufferCapacity = mRingBufferCapacity;
    params.dataWidth = mDataWidth;
    params.laneStride = mLaneStride;
    params.resetUs = mResetUs;
    params.useWave3 = mUseWave3;
    params.spi = mEncodingMode == EncodingMode::SPI;
    params.clockFreqHz = mClockFreqHz;

    size_t byte_count = calculateBufferByteCount(params);

    // SAFETY CHECK: Never exceed total bytes (prevents overflow from rounding errors)
    if (mIsrContext->mNextByteOffset + byte_count > mIsrContext->mTotalBytes) {
        byte_count = mIsrContext->mTotalBytes - mIsrContext->mNextByteOffset;
    }

    // Generate waveform data using helper function
    size_t outputBytesWritten = 0;
    if (!populateDmaBuffer(outputBuffer, mRingBufferCapacity,
                          mIsrContext->mNextByteOffset, byte_count, outputBytesWritten)) {
        //FL_WARN("PARLIO: Ring buffer overflow at ring_index=" << ring_index);
        mErrorOccurred.store(true, fl::memory_order_release);
        return false;
    }

    // Store actual DMA buffer size and input byte count
    mRingBuffer->sizes[ring_index] = outputBytesWritten;
    mRingBuffer->input_sizes[ring_index] = byte_count;  // Track input bytes (excludes reset padding)

    // The interrupt must not see the new count before the buffer.
    FL_MEMORY_BARRIER;
    mIsrContext->mNextByteOffset += byte_count;
    mIsrContext->mChunksEncoded = mIsrContext->mChunksEncoded + 1;

    // Return true if more bytes remain to be processed
    return mIsrContext->mNextByteOffset < mIsrContext->mTotalBytes;
}

//=============================================================================
// Public API Implementation
//=============================================================================

static ChipsetTiming parlioChipsetTiming(const ChipsetTimingConfig& timing) FL_NO_EXCEPT {
    ChipsetTiming out;
    out.T1 = timing.t1_ns;
    out.T2 = timing.t2_ns;
    out.T3 = timing.t3_ns;
    out.RESET = timing.reset_us; // documentation only: the DMA buffer carries the padding
    out.name = "PARLIO";
    return out;
}

ParlioBufferCalculator ParlioEngine::calculatorFor(size_t dataWidth,
                                                   const ChipsetTimingConfig& timing) FL_NO_EXCEPT {
    const ChipsetTiming chipset = parlioChipsetTiming(timing);
    if (timing.allow_wave3 && canUseWave3(chipset)) {
        return ParlioBufferCalculator(dataWidth, true, wave3ClockFrequencyHz(chipset));
    }
    // FastLED#3586: 8 samples per bit. A fixed 8 MHz sent WS2812 with a 1.0 us
    // bit period instead of 1.25 us (measured on an ESP32-C6).
    const u32 bit_period_ns = timing.total_period_ns();
    return ParlioBufferCalculator(dataWidth, false,
                                  bit_period_ns > 0
                                      ? static_cast<u32>(8000000000ULL / bit_period_ns)
                                      : FL_ESP_PARLIO_CLOCK_FREQ_HZ);
}

bool ParlioEngine::initialize(size_t dataWidth,
                              const fl::vector<int>& pins, // fl-lint: int-template-ok GPIO numbers, as in the header
                              const ChipsetTimingConfig& timing,
                              size_t maxLedsPerChannel) FL_NO_EXCEPT {
    return initializeForLaneBytes(dataWidth, pins, timing, maxLedsPerChannel * 3);
}

size_t ParlioEngine::missingBufferBytes() const FL_NO_EXCEPT {
    return mMissingBufferBytes;
}

void ParlioEngine::setBufferReserve(size_t bytes) FL_NO_EXCEPT {
    mBufferReserve = bytes;
}

bool ParlioEngine::initializeForLaneBytes(size_t dataWidth,
                                          const fl::vector<int>& pins,
                                          const ChipsetTimingConfig& timing,
                                          size_t laneBytes,
                                          bool allowPieces) FL_NO_EXCEPT {
    stopRefill(); // it uses the buffers and the encoding set up here
    mMissingBufferBytes = 0;
    FL_LOG_PARLIO("PARLIO_INIT: initialize() called - dataWidth=" << dataWidth << " pins=" << pins.size());

    // Get peripheral first (needed for both initial and re-initialization)
    if (mPeripheral == nullptr) {
        mPeripheral = getParlioPeripheral();
    }

    // Check if already initialized AND peripheral is still initialized AND configuration matches
    // This handles the case where:
    // 1. mock.reset() was called but engine still thinks it's initialized
    // 2. Parameters changed (different dataWidth, pins, etc.) requiring reconfiguration
    // CRITICAL: Must compare configuration to avoid buffer overflows when tests
    // change lane count without calling mock.reset()
    bool config_matches = (mDataWidth == dataWidth &&
                          mPins.size() == pins.size() &&
                          mTimingT1Ns == timing.t1_ns &&
                          mTimingT2Ns == timing.t2_ns &&
                          mTimingT3Ns == timing.t3_ns &&
                          mResetUs == timing.reset_us &&
                          mAllowWave3 == timing.allow_wave3);
    if (mInitialized && mPeripheral && mPeripheral->isInitialized() && config_matches) {
        // Config matches but check if this frame needs different ring buffers
        bool ring_reallocated = false;
        if ((laneBytes != mSizedLaneBytes || !allowPieces) && !fitsOneRingBuffer(laneBytes)) {
            ParlioBufferCalculator calc{mDataWidth, mUseWave3, mClockFreqHz};
            const size_t old_capacity = mRingBufferCapacity;
            const size_t old_count = mRingBufferCount;
            sizeRingBuffers(calc, laneBytes,
                            parlioDmaPsramAvailable() ? FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM
                                                      : FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES);

            // A frame that outgrows its single buffer needs the full ring even
            // when the streaming per-buffer capacity is smaller.
            if (mRingBufferCapacity > old_capacity || mRingBufferCount > old_count) {
                if (!allocateRingFor(calc, laneBytes, allowPieces)) {
                    FL_LOG_PARLIO("PARLIO_INIT: FAILED to reallocate ring buffers");
                    mInitialized = false;
                    return false;
                }
                ring_reallocated = true;
                FL_LOG_PARLIO("PARLIO_INIT: Ring buffers reallocated (capacity=" << mRingBufferCapacity << ")");
            } else {
                // Keep the existing (larger) allocation.
                mRingBufferCapacity = old_capacity;
                mRingBufferCount = old_count;
            }
        }
        mSizedLaneBytes = laneBytes;

        // Steady state (#5351): same pins, same clockless mode, same ring
        // geometry -> the existing TX unit is already configured for this
        // frame. Recreating it costs ~0.9 ms per show() on ESP32-C6, and
        // beginTransmission() still runs its disable/enable cycle to reset
        // the DMA state between frames.
        if (!ring_reallocated && mEncodingMode == EncodingMode::CLOCKLESS &&
            mPins == pins && mPeripheral->ownsPins()) {
            return true;
        }

        // The pin set (or ring geometry) changed under the same width and
        // timing, e.g. a lane was added or removed: rebuild the TX unit for
        // the new pins while keeping ring buffers allocated (avoiding
        // fragmentation).
        FL_LOG_PARLIO("PARLIO_INIT: Reinitializing TX unit for new pins / ring geometry");
        mPeripheral->deinitialize();
        mTxUnitEnabled = false;
        mPins = pins;
        mActualChannels = 0;
        for (size_t i = 0; i < pins.size(); i++) {
            if (pins[i] >= 0) {
                mActualChannels++;
            }
        }
        mDummyLanes = mDataWidth - mActualChannels;

#if PARLIO_FORCE_LSB_MODE
        constexpr auto packing = ParlioBitPackOrder::FL_PARLIO_LSB;
#else
        constexpr auto packing = ParlioBitPackOrder::FL_PARLIO_MSB;
#endif
        auto config = ParlioPeripheralConfig(
            pins,
            mClockFreqHz,
            FL_ESP_PARLIO_HARDWARE_QUEUE_DEPTH,
            mRingBufferCapacity,
            packing,
            parlioDmaPsramAvailable()
        );
        if (!mPeripheral->initialize(config)) {
            FL_LOG_PARLIO("PARLIO_INIT: FAILED to reinitialize TX unit");
            mRingBuffer.reset();
            mInitialized = false;
            return false;
        }
        if (!mPeripheral->registerTxDoneCallback(
                reinterpret_cast<void*>(txDoneCallback), this)) { // ok reinterpret cast - callback function pointer to void*
            FL_LOG_PARLIO("PARLIO_INIT: FAILED to re-register ISR callback");
            mPeripheral->deinitialize();
            mRingBuffer.reset();
            mInitialized = false;
            return false;
        }

        FL_LOG_PARLIO("PARLIO_INIT: TX unit reinitialized, config still matching");
        return true;
    }

    // If configuration changed, we need to re-initialize
    if (mInitialized && !config_matches) {
        FL_LOG_PARLIO("PARLIO_INIT: Configuration changed, re-initializing");
        mInitialized = false;
        mTxUnitEnabled = false;
        // Free old ring buffers BEFORE allocating new ones to avoid peak
        // memory of 6×capacity (old 3 + new 3). On ESP32-C6 without PSRAM,
        // the doubled allocation at 4-lane×100 LEDs (~57KB) exceeds free heap.
        // The groups of a split frame share one buffer, checked below.
        if (mBufferReserve == 0 || mRingBufferCount != 1) {
            mRingBuffer.reset();
        }
    }

    // If we reach here, either first initialization or peripheral was reset
    // Reset engine state to allow re-initialization
    if (mInitialized && mPeripheral && !mPeripheral->isInitialized()) {
        FL_LOG_PARLIO("PARLIO_INIT: Peripheral was reset, re-initializing");
        mInitialized = false;
        mTxUnitEnabled = false;  // Reset enable state to match peripheral
    }
    // Store data width and pins
    mDataWidth = dataWidth;
    mPins = pins;
    // Count only real (non-negative) pins - dummy lanes use pin=-1
    mActualChannels = 0;
    for (size_t i = 0; i < pins.size(); i++) {
        if (pins[i] >= 0) {
            mActualChannels++;
        }
    }
    mDummyLanes = mDataWidth - mActualChannels;

    FL_LOG_PARLIO("PARLIO_INIT: mDataWidth=" << mDataWidth << " mActualChannels=" << mActualChannels << " mDummyLanes=" << mDummyLanes);

    // Store timing parameters
    mTimingT1Ns = timing.t1_ns;
    mTimingT2Ns = timing.t2_ns;
    mTimingT3Ns = timing.t3_ns;
    mAllowWave3 = timing.allow_wave3;
    mResetUs = timing.reset_us;

    // Validate data width
    if (dataWidth != 1 && dataWidth != 2 && dataWidth != 4 &&
        dataWidth != 8 && dataWidth != 16) {
        FL_LOG_PARLIO("PARLIO: Invalid data_width=" << dataWidth);
        return false;
    }

    // Allocate ISR context (cache-aligned, 64 bytes)
    if (!mIsrContext) {
        mIsrContext = fl::make_unique<ParlioIsrContext>();
    }

    // Validate pin count matches data width
    if (pins.size() != dataWidth) {
        FL_LOG_PARLIO("PARLIO: Pin configuration error - expected " << dataWidth << " pins, got " << pins.size());
        return false;
    }

    // Build expansion LUT from timing configuration
    const ChipsetTiming chipsetTiming = parlioChipsetTiming(timing);
    const ParlioBufferCalculator calc = calculatorFor(mDataWidth, timing);
    mUseWave3 = calc.mUseWave3;
    mClockFreqHz = calc.mClockFreqHz;
    if (mUseWave3) {
        ::new (static_cast<void*>(&mWaveLookup.wave3)) fl::Wave3BitExpansionLut;
        mWaveLookup.wave3 = buildWave3ExpansionLUT(chipsetTiming);
        FL_LOG_PARLIO("PARLIO_INIT: Wave3 mode selected (clock=" << mClockFreqHz << " Hz)");
    } else {
        ::new (static_cast<void*>(&mWaveLookup.wave8)) fl::Wave8ByteExpansionLut;
        const fl::Wave8BitExpansionLut nibble_lut = buildWave8ExpansionLUT(chipsetTiming);
        buildWave8ByteExpansionLUT(nibble_lut, mWaveLookup.wave8);
        FL_LOG_PARLIO("PARLIO_INIT: Wave8 mode selected (clock=" << mClockFreqHz << " Hz)");
    }
    mEncodingMode = EncodingMode::CLOCKLESS;
    mMayPause = false;

    // Configure peripheral (constructor handles -1 filling for unused pins)
    const bool psram_cap_available = parlioDmaPsramAvailable();
    // DIAGNOSTIC: Allow compile-time override to LSB mode for waveform inspection
    #ifndef PARLIO_FORCE_LSB_MODE
        #define PARLIO_FORCE_LSB_MODE 0  // Default: use MSB (correct mode)
    #endif

#if PARLIO_FORCE_LSB_MODE
    constexpr auto packing = ParlioBitPackOrder::FL_PARLIO_LSB;
#else
    constexpr auto packing = ParlioBitPackOrder::FL_PARLIO_MSB;
#endif
    // Calculate ring buffer capacity first: it also bounds the TX unit's
    // max_transfer_size below. Use the PSRAM cap only when a DMA-capable
    // PSRAM heap exists; C6 has no PSRAM and should go straight to the SRAM cap.
    // NEEDS REVIEW!!! are we potentially accessing memory outside of the cache??
    // Please invesatigate
    // Buffers are allocated in 64-byte multiples to ensure cache line
    // alignment. This addresses byte offset 318 error (2 bytes before cache
    // boundary 320). Cache sync requires both address AND size to be aligned.
    sizeRingBuffers(calc, laneBytes,
                    psram_cap_available ? FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM
                                        : FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES);

    auto config = ParlioPeripheralConfig(
        pins,  // Uses actual pin vector (size = dataWidth)
        mClockFreqHz,
        FL_ESP_PARLIO_HARDWARE_QUEUE_DEPTH,
        mRingBufferCapacity,
        packing,
        psram_cap_available  // prefer_psram only when DMA-capable PSRAM exists
    );
    FL_LOG_PARLIO("PARLIO_INIT: Config - clock=" << mClockFreqHz << " queue_depth=" << FL_ESP_PARLIO_HARDWARE_QUEUE_DEPTH);

    // DIAGNOSTIC: Log bit packing mode
    #if PARLIO_FORCE_LSB_MODE
        FL_LOG_PARLIO("PARLIO_INIT: ⚠️ LSB MODE ENABLED (DIAGNOSTIC) - expect waveform failures!");
    #else
        FL_LOG_PARLIO("PARLIO_INIT: MSB mode enabled (correct for Wave8)");
    #endif

    // Initialize peripheral
    FL_LOG_PARLIO("PARLIO_INIT: Calling mPeripheral->initialize()");
    if (!mPeripheral->initialize(config)) {
        FL_LOG_PARLIO("PARLIO_INIT: FAILED to initialize peripheral");
        mPeripheral = nullptr;
        return false;
    }
    FL_LOG_PARLIO("PARLIO_INIT: Peripheral initialized successfully");

    // Register ISR callback
    FL_LOG_PARLIO("PARLIO_INIT: Registering ISR callback");
    if (!mPeripheral->registerTxDoneCallback(
            reinterpret_cast<void*>(txDoneCallback), this)) { // ok reinterpret cast - callback function pointer to void*
        FL_LOG_PARLIO("PARLIO_INIT: FAILED to register ISR callback");
        FL_LOG_PARLIO("PARLIO: Failed to register callbacks");
        mPeripheral->deinitialize(); // Clean up TX unit so re-init can succeed
        mPeripheral = nullptr;
        return false;
    }
    FL_LOG_PARLIO("PARLIO_INIT: ISR callback registered successfully");

    FL_LOG_PARLIO("PARLIO_INIT: Allocating ring buffers (capacity=" << mRingBufferCapacity << ")");
    // Ask the buffer itself: a failed attempt changes mRingBufferCapacity only.
    const bool keep_buffer = mRingBuffer && mBufferReserve != 0 && mRingBufferCount == 1 &&
                             mRingBuffer->capacity == mRingBufferCapacity;
    if (!keep_buffer && !allocateRingFor(calc, laneBytes, allowPieces)) {
        FL_LOG_PARLIO("PARLIO_INIT: FAILED to allocate ring buffers");
        mPeripheral->deinitialize(); // Clean up TX unit so re-init can succeed
        mPeripheral = nullptr;
        return false;
    }
    FL_LOG_PARLIO("PARLIO_INIT: Ring buffers allocated successfully (capacity=" << mRingBufferCapacity << ")");

    // Initialize ISR context state
    if (mIsrContext) {
        mIsrContext->mTransmitting.store(false, fl::memory_order_release);
        mIsrContext->mStreamComplete.store(false, fl::memory_order_release);
        mIsrContext->mCurrentByte = 0;
        mIsrContext->mTotalBytes = 0;
    }
    mErrorOccurred.store(false, fl::memory_order_release);

    mSizedLaneBytes = laneBytes;
    mInitialized = true;
    FL_LOG_PARLIO("PARLIO_INIT: Initialization COMPLETE - mInitialized=true, laneBytes=" << laneBytes);
    return true;
}

bool ParlioEngine::initializeSpi(const fl::vector<int>& pins,
                                  u32 spiClockHz,
                                  size_t maxBytesPerChannel,
                                  bool mayPause) FL_NO_EXCEPT {
    stopRefill();
    mMayPause = mayPause;
    mBufferReserve = 0; // sized for LED frames

    // SPI-over-PARLIO requires exactly 2 pins (clock + data)
    if (pins.size() != 2) {
        FL_WARN("PARLIO_SPI: Expected 2 pins (clock, data), got " << pins.size());
        return false;
    }

    // Detect config change: if already initialized with different mode or clock, deinit first
    bool needsReinit = false;
    if (mInitialized) {
        if (mEncodingMode != EncodingMode::SPI || mSpiClockHz != spiClockHz ||
            mDataWidth != 2 || mPins.size() != pins.size() ||
            (mPins.size() >= 2 && (mPins[0] != pins[0] || mPins[1] != pins[1])) ||
            // A longer frame needs a bigger buffer.
            (maxBytesPerChannel != mSizedLaneBytes && !fitsOneRingBuffer(maxBytesPerChannel)) ||
            (mPeripheral && !mPeripheral->ownsPins())) {
            needsReinit = true;
        } else if (mPeripheral && mPeripheral->isInitialized()) {
            // Same config, already initialized - reuse
            return true;
        }
    }

    if (needsReinit && mPeripheral && mPeripheral->isInitialized()) {
        if (mTxUnitEnabled) {
            mPeripheral->disable();
        }
        mPeripheral->deinitialize();
        mRingBuffer.reset();
        mInitialized = false;
        mTxUnitEnabled = false;
    }

    // Set SPI-specific state before calling base initialize path
    mEncodingMode = EncodingMode::SPI;
    mSpiClockHz = spiClockHz;

    // Store data width and pins directly (bypass full initialize which does Wave8 LUT)
    mDataWidth = 2;
    mPins = pins;
    mActualChannels = 2;
    mDummyLanes = 0;

    // Store timing parameters
    mTimingT1Ns = 0;
    mTimingT2Ns = 0;
    mTimingT3Ns = 0;
    mResetUs = 0;  // SPI protocols use explicit start/end frames, no reset

    // Get peripheral
    if (mPeripheral == nullptr) {
        mPeripheral = getParlioPeripheral();
    }

    // Allocate ISR context
    if (!mIsrContext) {
        mIsrContext = fl::make_unique<ParlioIsrContext>();
    }

    // PARLIO clock = 2× SPI clock (2 ticks per SPI bit: low + high)
    u32 parlioClockHz = spiClockHz * 2;

    // Size the buffer first: it bounds the TX unit's max_transfer_size.
    const ParlioBufferCalculator calc = bufferCalculator();
    sizeRingBuffers(calc, maxBytesPerChannel,
                    parlioDmaPsramAvailable() ? FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM
                                              : FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES);

    auto config = ParlioPeripheralConfig(
        pins,
        parlioClockHz,
        FL_ESP_PARLIO_HARDWARE_QUEUE_DEPTH,
        mRingBufferCapacity,
        ParlioBitPackOrder::FL_PARLIO_MSB,
        parlioDmaPsramAvailable()
    );

    if (!mPeripheral->initialize(config)) {
        FL_WARN("PARLIO_SPI: Peripheral initialization failed");
        mPeripheral = nullptr;
        return false;
    }

    // Register ISR callback
    if (!mPeripheral->registerTxDoneCallback(
            reinterpret_cast<void*>(txDoneCallback), this)) { // ok reinterpret cast
        FL_WARN("PARLIO_SPI: Failed to register ISR callback");
        mPeripheral->deinitialize();
        mPeripheral = nullptr;
        return false;
    }

    if (!allocateRingFor(calc, maxBytesPerChannel, true)) {
        FL_WARN("PARLIO_SPI: Failed to allocate ring buffers");
        mPeripheral->deinitialize();
        mPeripheral = nullptr;
        return false;
    }

    // Initialize ISR context state
    if (mIsrContext) {
        mIsrContext->mTransmitting.store(false, fl::memory_order_release);
        mIsrContext->mStreamComplete.store(false, fl::memory_order_release);
        mIsrContext->mCurrentByte = 0;
        mIsrContext->mTotalBytes = 0;
    }
    mErrorOccurred.store(false, fl::memory_order_release);

    mSizedLaneBytes = maxBytesPerChannel;
    mInitialized = true;
    FL_LOG_PARLIO("PARLIO_SPI: Initialization COMPLETE - clockHz=" << parlioClockHz);
    return true;
}

// ============================================================================
// Static utility: Encode a single SPI byte into 4 DMA bytes
// ============================================================================
void ParlioEngine::encodeSpiByteForTest(u8 dataByte, u8 output[4]) FL_NO_EXCEPT {
    // 2-bit PARLIO mode with MSB packing.
    // Each DMA byte holds 4 PARLIO ticks (2 bits per tick, MSB first).
    //
    // For MSB packing, the FIRST tick occupies the MSB position:
    //   byte = (tick0 << 6) | (tick1 << 4) | (tick2 << 2) | tick3
    //
    // Lane assignment: bit0 = lane0 (clock), bit1 = lane1 (data)
    //
    // For each SPI data bit (MSB first), with the data bit on both ticks:
    //   first tick:  clock LOW   -> (data_bit << 1) | 0
    //   second tick: clock HIGH  -> (data_bit << 1) | 1
    // The chip reads the data line on the rising clock edge, so the bit has
    // been there for one tick by then.
    //
    // One DMA byte is two bits: d1 0 d1 1 d0 0 d0 1.
    for (int i = 0; i < 4; i++) {
        const u8 first = (dataByte >> (7 - 2 * i)) & 1;
        const u8 second = (dataByte >> (6 - 2 * i)) & 1;
        output[i] = static_cast<u8>(0x11 | (first * 0xA0) | (second * 0x0A));
    }
}

// ============================================================================
// HOT PATH - NO LOGGING IN THIS FUNCTION
// ============================================================================
FL_OPTIMIZE_FUNCTION bool FL_IRAM
ParlioEngine::populateDmaBufferSpi(
    u8* outputBuffer, size_t outputCapacity,
    size_t startByte, size_t byteCount,
    size_t& outputBytesWritten) FL_NO_EXCEPT {

    size_t outputIdx = 0;

    // SPI encoding: single lane of data (lane 0 in scratch buffer)
    // The clock+data interleaving is generated by encodeSpiByteForTest()
    for (size_t byteOffset = 0; byteOffset < byteCount; byteOffset++) {
        if (outputIdx + 4 > outputCapacity) {
            outputBytesWritten = outputIdx;
            return false;
        }

        // Get source byte from scratch buffer (single lane, lane 0)
        u8 srcByte = mScratchBuffer[0 * mLaneStride + startByte + byteOffset];

        // Encode into 4 DMA bytes
        encodeSpiByteForTest(srcByte, outputBuffer + outputIdx);
        outputIdx += 4;
    }

    outputBytesWritten = outputIdx;
    return true;
}

bool ParlioEngine::beginTransmission(const u8* scratchBuffer,
                                     size_t totalBytes,
                                     size_t numLanes,
                                     size_t laneStride) FL_NO_EXCEPT {
    FL_LOG_PARLIO("PARLIO_TX: beginTransmission() called - totalBytes=" << totalBytes << " numLanes=" << numLanes);

    if (!mInitialized || !mPeripheral || !mIsrContext) {
        FL_LOG_PARLIO("PARLIO_TX: FAILED - not initialized (mInit=" << mInitialized << " mPeripheral=" << ((mPeripheral?1:0)) << " mIsr=" << ((mIsrContext?1:0)) << ")");
        return false;
    }

    // A refill requested by the last frame may still be waiting for its turn.
    stopRefill();

    // CRITICAL: Wait for hardware TX queue to fully drain from any previous transmission.
    // The ESP-IDF PARLIO driver's internal DMA queue may still have the last buffer
    // queued even after our ISR context shows mStreamComplete=true. Without this,
    // consecutive transmissions with the same config fail silently (0 bytes output).
    if (mTxUnitEnabled && !mPeripheral->waitAllDone(100)) {
        FL_LOG_PARLIO("PARLIO_TX: Previous transmission did not drain");
        return false;
    }

    // Check if already transmitting
    if (mIsrContext->mTransmitting.load(fl::memory_order_acquire)) {
        FL_LOG_PARLIO("PARLIO_TX: FAILED - transmission already in progress");
        FL_LOG_PARLIO("PARLIO: Transmission already in progress");
        return false;
    }

    if (totalBytes == 0) {
        FL_LOG_PARLIO("PARLIO_TX: Zero bytes - returning success");
        return true; // Nothing to transmit
    }

    // ASYNC MODE: No task handle capture needed
    // Completion detected via poll() reading mStreamComplete flag

    // Store scratch buffer reference (NOT owned by this class)
    mScratchBuffer = scratchBuffer;

    // CRITICAL FIX: Validate and compute correct lane stride
    // The lane stride represents bytes per lane in the scratch buffer.
    // If caller incorrectly passes totalBytes as laneStride, compute the correct value.
    // The scratch buffer layout is: [lane0_data][lane1_data]...[laneN_data]
    // where each lane has (totalBytes / numLanes) bytes.
    size_t computed_lane_stride = totalBytes / numLanes;

    // Use the smaller of provided and computed stride to prevent buffer overflow
    // If laneStride is correct (= computed), this is a no-op
    // If laneStride is incorrect (= totalBytes), this fixes it
    if (laneStride > computed_lane_stride) {
        FL_LOG_PARLIO("PARLIO: Correcting laneStride from " << laneStride << " to " << computed_lane_stride);
        mLaneStride = computed_lane_stride;
    } else {
        mLaneStride = laneStride;
    }

    // On C6 under Wi-Fi load the line stayed LOW for up to 42.9 us
    // between transfers (#5860). Allow 7.1 us margin. Check the actual
    // slot after allocation fallback, before submitting any data.
    constexpr u32 kMinStreamingResetUs = 50;
    if (mEncodingMode == EncodingMode::CLOCKLESS && mResetUs < kMinStreamingResetUs &&
        !fitsOneRingBuffer(mLaneStride)) {
        FL_ERROR("PARLIO: frame not sent, " << mResetUs
                 << " us reset is too short for gaps between DMA transfers; "
                    "the frame must fit one DMA buffer");
        return false;
    }

    // The ring may have been sized for a capped length
    // (FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL), so a frame can outgrow one slot.
    if (!ensureRingSlotsFor(mLaneStride)) {
        FL_LOG_PARLIO("PARLIO: Failed to allocate streaming ring slots");
        mErrorOccurred.store(true, fl::memory_order_release);
        return false;
    }

    // Initialize IsrContext state for ring buffer streaming
    // CRITICAL FIX (Iteration 3): mTotalBytes represents bytes-per-lane, not total bytes
    // The buffer access pattern uses: mScratchBuffer[lane * mLaneStride + startByte + byteOffset]
    // For this to work correctly, startByte+byteOffset must stay within laneStride.
    // Example: 4 lanes, 15 bytes/lane, 60 total bytes
    //   - mTotalBytes should be 15 (per lane), loop iterates byte positions 0-14
    //   - Each iteration processes lane[i][bytePos] for all lanes simultaneously
    //   - lane 0 accesses [0-14], lane 1 accesses [15-29], etc.
    // CRITICAL: Use the corrected mLaneStride, NOT the original laneStride parameter
    mIsrContext->mTotalBytes = mLaneStride;
    mIsrContext->mNumLanes = numLanes;
    mIsrContext->mCurrentByte = 0;
    mIsrContext->mStreamComplete.store(false, fl::memory_order_release);
    mErrorOccurred.store(false, fl::memory_order_release);
    mIsrContext->mTransmitting.store(false, fl::memory_order_release);

    // Initialize ring buffer counters
    mIsrContext->mChunksEncoded = 0;
    mIsrContext->mChunksSubmitted.store(0);
    mIsrContext->mChunksAccepted.store(0);
    mIsrContext->mDrySinceUs.store(0);
    mIsrContext->mChunksCompleted = 0;
    mIsrContext->mRingError.store(false, fl::memory_order_release);
    mIsrContext->mHardwareIdle.store(false, fl::memory_order_release);
    mIsrContext->mUnderrunCount = 0;
    mIsrContext->mNextByteOffset = 0;

    // Initialize counters
    mIsrContext->mIsrCount = 0;
    mIsrContext->mBytesTransmitted = 0;
    mIsrContext->mTransmissionActive.store(true, fl::memory_order_release);
    mIsrContext->mEndTimeUs = 0;

    // Initialize debug counters
    mIsrContext->mDebugTxDoneCount = 0;
    mIsrContext->mDebugRefillCount = 0;
    mIsrContext->mDebugLastTxDoneTime = 0;

    // Pre-populate ring buffers (fill all buffers if possible)
    FL_LOG_PARLIO("PARLIO_TX: Pre-populating ring buffers - mScratchBuffer=" << ((void*)mScratchBuffer) << " stride=" << mLaneStride);
    while (hasRingSpace() && populateNextDMABuffer()) {
        // Buffer populated into ring
    }

    // Get actual number of buffers populated
    size_t buffers_populated = mIsrContext->mChunksEncoded;
    FL_LOG_PARLIO("PARLIO_TX: Ring buffers populated - count=" << buffers_populated);

    // Debug: Log input_sizes array
    FL_LOG_PARLIO("PARLIO: DEBUG input_sizes[0]=" << mRingBuffer->input_sizes[0] << " [1]=" << mRingBuffer->input_sizes[1] << " [2]=" << mRingBuffer->input_sizes[2] << " buffers=" << buffers_populated << " total=" << totalBytes);

    // Clocked LEDs do not mind a pause; clockless ones can take it for a latch.
    if (buffers_populated > 1 && mEncodingMode == EncodingMode::CLOCKLESS) {
        FL_WARN_ONCE("PARLIO: frame does not fit one DMA transfer; sent in pieces, LEDs may glitch at the gaps");
    }

    // Verify at least one buffer was populated
    if (buffers_populated == 0) {
        FL_LOG_PARLIO("PARLIO: No buffers populated - cannot start transmission");
        mErrorOccurred.store(true, fl::memory_order_release);
        return false;
    }

    // CRITICAL: Always disable and re-enable the PARLIO peripheral between transmissions.
    // The ESP32 PARLIO hardware requires a disable/enable cycle to reset its DMA state
    // machine. Without this, consecutive transmissions with the same config silently fail
    // (DMA doesn't start, TX produces no output, RX captures 0 bytes).
    // Measured cost: ~25-30 µs (negligible).
    if (mTxUnitEnabled) {
        FL_LOG_PARLIO("PARLIO_TX: Disabling peripheral for re-enable cycle");
        mPeripheral->disable();
        mTxUnitEnabled = false;
    }

    FL_LOG_PARLIO("PARLIO_TX: Enabling peripheral");
    if (!mPeripheral->enable()) {
        FL_LOG_PARLIO("PARLIO: Failed to enable peripheral");
        mErrorOccurred.store(true, fl::memory_order_release);
        return false;
    }
    mTxUnitEnabled = true;
    FL_LOG_PARLIO("PARLIO_TX: Peripheral enabled successfully");

    // Queue first buffer to start transmission
    FL_LOG_PARLIO("PARLIO: Starting ISR-based streaming | first_buffer_size=" << mRingBuffer->sizes[0] << " | buffers_ready=" << buffers_populated);

    FL_LOG_PARLIO("PARLIO_TX: Starting transmission - first_buffer=" << mRingBuffer->sizes[0] << " bytes, buffers_ready=" << buffers_populated);

    // CRITICAL FIX: Mark transmission started BEFORE submitting buffer
    // This closes the race window where txDoneCallback could fire before flag is set (Issue #2)
    mIsrContext->mTransmitting.store(true, fl::memory_order_release);

    const bool needs_refill = mIsrContext->mNextByteOffset < mIsrContext->mTotalBytes;
    if (buffers_populated > 1 && !mPeripheral->setRefillCallback(&ParlioEngine::refillCallback, this)) {
        mIsrContext->mTransmitting.store(false, fl::memory_order_release);
        mErrorOccurred.store(true, fl::memory_order_release);
        return false;
    }

#if FL_PARLIO_EAGER_QUEUE
    const size_t submit_now = buffers_populated;
#else
    const size_t submit_now = 1;
#endif
    for (size_t i = 0; i < submit_now; i++) {
        if (!submitNextChunk()) {
            FL_LOG_PARLIO("PARLIO: Failed to queue buffer " << i);
            mIsrContext->mTransmitting.store(false, fl::memory_order_release);
            return false;
        }
    }
    FL_LOG_PARLIO("PARLIO_TX: " << submit_now << " buffer(s) submitted - transmission started");

    if (needs_refill) {
        // Until here a refill would have raced the loop above for the ring.
        mIsrContext->mRefillEnabled.store(true);
        mPeripheral->requestRefill();
    }

    // For test/mock environments, block and wait for completion
    // Real hardware uses async mode where caller polls via poll() method
    #ifdef FASTLED_STUB_IMPL
    // Block until transmission completes by polling
    FL_LOG_PARLIO("PARLIO STUB: Entering polling loop - totalBytes=" << totalBytes << " streamComplete=" << (mIsrContext->mStreamComplete.load(fl::memory_order_acquire)));
    size_t poll_iterations = 0;
    while (!mIsrContext->mStreamComplete.load(fl::memory_order_acquire) &&
           !mErrorOccurred.load(fl::memory_order_acquire)) {
        ParlioEngineState state = poll();
        poll_iterations++;

        if (poll_iterations % 100 == 0) {
            FL_LOG_PARLIO("PARLIO STUB: Poll iteration " << poll_iterations << " - bytesTransmitted=" << mIsrContext->mBytesTransmitted << "/" << mIsrContext->mTotalBytes << " streamComplete=" << (mIsrContext->mStreamComplete.load(fl::memory_order_acquire)) << " transmitting=" << (mIsrContext->mTransmitting.load(fl::memory_order_acquire)) << " submitted=" << mIsrContext->mChunksSubmitted.load() << " txDone=" << mIsrContext->mDebugTxDoneCount << " refills=" << mIsrContext->mDebugRefillCount);
        }

        if (state == ParlioEngineState::ERROR) {
            return false;
        }
        if (state == ParlioEngineState::READY) {
            break;
        }
        // Small delay to avoid busy-wait
        mPeripheral->delay(1);
    }
    FL_LOG_PARLIO("PARLIO STUB: Exited polling loop after " << poll_iterations << " iterations");

    if (mErrorOccurred.load(fl::memory_order_acquire)) {
        FL_LOG_PARLIO("PARLIO: Error occurred during transmission");
        return false;
    }
    #endif

#ifdef FL_DEBUG
    // Debug task: Logs ISR state every 500ms for diagnostics
    // Iteration 7 confirmed: Debug task is NOT the cause of crash
    if (!mDebugTask.is_valid()) {
        // Create debug task using unified task API (wraps TaskCoroutine)
        // Lambda captures 'this' to access ParlioEngine instance
        CoroutineConfig config;
        config.func = [this]() { debugTaskFunction(this); };
        config.name = "parlio_debug";
        config.stack_size = 4096;  // 4KB stack (increased for ESP32-C6 RISC-V - stack overflow at 2KB)
        config.priority = 1;       // Low priority (tskIDLE_PRIORITY + 1)
        mDebugTask = fl::task::coroutine(config);

        FL_LOG_PARLIO("PARLIO: Debug task created (500ms logging interval)");
    }
#endif

    FL_LOG_PARLIO("DEBUG: Transmission started (async) | submitted=" << mIsrContext->mChunksSubmitted.load() << " | txDone_count=" << mIsrContext->mDebugTxDoneCount);

    // PHASE 1: ASYNC MODE - Return immediately without blocking
    // ISRs will handle buffer population and hardware submission in background
    // Caller must use poll() to check transmission progress
    // Cleanup (disable TX unit, stop timer) now handled in poll() when complete

    return true; // Transmission started successfully (async)
}

ParlioEngineState ParlioEngine::poll() FL_NO_EXCEPT {
    if (!mInitialized || !mPeripheral || !mIsrContext) {
        return ParlioEngineState::READY;
    }

    // Check for errors
    if (mErrorOccurred.load(fl::memory_order_acquire)) {
        stopRefill(); // first: the refill may still report an error
        mErrorOccurred.store(false, fl::memory_order_release);
        if (mIsrContext->mUnderrunCount != 0) {
            FL_WARN_ONCE("PARLIO: the next piece of a frame was not encoded in time; frame cut short");
        }
        FL_LOG_PARLIO("PARLIO: Error occurred during transmission");
        mIsrContext->mTransmitting.store(false, fl::memory_order_release);
        mIsrContext->mTransmissionActive.store(false, fl::memory_order_release);
        return ParlioEngineState::ERROR;
    }

    // Check if streaming is complete
    if (mIsrContext->mStreamComplete.load(fl::memory_order_acquire)) {
        // Wait for final chunk to complete (non-blocking poll)
        if (mPeripheral->waitAllDone(0)) {
            // Clear completion flags only once the peripheral is truly idle.
            mIsrContext->mTransmitting.store(false, fl::memory_order_release);
            mIsrContext->mStreamComplete.store(false, fl::memory_order_release);

            // All transmissions complete - disable peripheral (only if currently enabled)
            if (mTxUnitEnabled) {
                if (!mPeripheral->disable()) {
                    FL_LOG_PARLIO("PARLIO: Failed to disable peripheral");
                } else {
                    mTxUnitEnabled = false;
                }
            }

            // No settle delay here (#5351): the frame's reset/latch low
            // time is already in the DMA buffer (resetPaddingBytes), and
            // delayMicroseconds() yields at least one FreeRTOS tick (~1 ms).
            return ParlioEngineState::READY;
        } else {
            // Still draining final transmission
            return ParlioEngineState::DRAINING;
        }
    }

    // If not transmitting, we're ready
    if (!mIsrContext->mTransmitting.load(fl::memory_order_acquire)) {
        return ParlioEngineState::READY;
    }

    // refillCallback() alone refills the ring; doing it here as well would race it.

    // Transmission in progress (ISR-driven, async)
    return ParlioEngineState::DRAINING;
}

bool ParlioEngine::isTransmitting() const FL_NO_EXCEPT {
    if (!mIsrContext) {
        return false;
    }
    return mIsrContext->mTransmitting.load(fl::memory_order_acquire);
}

ParlioDebugMetrics ParlioEngine::getDebugMetrics() const FL_NO_EXCEPT {
    ParlioDebugMetrics metrics = {};

    if (!mIsrContext) {
        return metrics;
    }

    (void)mIsrContext->mStreamComplete.load(fl::memory_order_acquire);
    (void)mIsrContext->mTransmitting.load(fl::memory_order_acquire);

    metrics.mStartTimeUs = 0; // Not tracked yet
    metrics.mEndTimeUs = mIsrContext->mEndTimeUs;
    metrics.mIsrCount = mIsrContext->mIsrCount;
    metrics.mChunksQueued = 0; // Not tracked yet
    metrics.mChunksCompleted = mIsrContext->mChunksCompleted;
    metrics.mBytesTotal = mIsrContext->mTotalBytes;
    metrics.mBytesTransmitted = mIsrContext->mBytesTransmitted;
    metrics.mTxDoneCount = mIsrContext->mDebugTxDoneCount;
    metrics.mTotalTxDoneCount = mIsrContext->mDebugTotalTxDoneCount;
    metrics.mWorkerIsrCount = mIsrContext->mDebugRefillCount;
    metrics.mUnderrunCount = mIsrContext->mUnderrunCount;
    metrics.mRingCount = mIsrContext->mChunksEncoded - mIsrContext->mChunksCompleted;
    metrics.mErrorCode = mErrorOccurred.load(fl::memory_order_acquire) ? 1 : 0;
    metrics.mRingError = mIsrContext->mRingError.load(fl::memory_order_acquire);
    metrics.mHardwareIdle = mIsrContext->mHardwareIdle.load(fl::memory_order_acquire);
    metrics.mTransmissionActive =
        mIsrContext->mTransmissionActive.load(fl::memory_order_acquire);

    return metrics;
}

} // namespace detail
} // namespace fl

FL_OPTIMIZATION_LEVEL_O3_END

#endif // (ESP32 && FASTLED_ESP32_HAS_PARLIO) || FASTLED_STUB_IMPL
