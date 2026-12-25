/// @file parlio_engine.h
/// @brief Low-level PARLIO hardware abstraction layer (HAL) for ESP32
///
/// ⚠️ ⚠️ ⚠️  CRITICAL AI AGENT WARNING: NO LOGGING IN HOT PATHS ⚠️ ⚠️ ⚠️
///
/// This HAL contains CRITICAL PERFORMANCE HOT PATHS that are called 20+ times
/// per transmission in tight timing loops competing with hardware:
///
/// **HOT PATH FUNCTIONS (NO LOGGING ALLOWED):**
/// - `populateNextDMABuffer()` - Main thread computation loop
/// - `txDoneCallback()` - ISR callback (runs in interrupt context)
/// - `populateDmaBuffer()` - DMA buffer generation helper
/// - The blocking loop inside `beginTransmission()` after first buffer queued
///
/// **WHY LOGGING IS FORBIDDEN:**
/// - UART overhead: ~9ms per log call @ 115200 baud (80 chars/log)
/// - CPU budget: Only 600μs available per buffer (hardware transmission time)
/// - Performance impact: Logging causes 98× slowdown (1.2s vs 12ms per frame)
/// - Ring buffer underruns: Hardware drains faster than CPU can refill
/// - System crashes: ISR logging can cause watchdog timeouts
///
/// **ALLOWED LOGGING:**
/// - ✅ One-time initialization logs (before hot path entry)
/// - ✅ Error conditions (infrequent, non-hot path)
/// - ✅ Summary logs AFTER transmission completes
/// - ❌ FORBIDDEN: FL_LOG_PARLIO, FL_WARN, FL_DBG, printf in hot paths
///
/// **IF YOU NEED TO DEBUG HOT PATHS:**
/// 1. Use logic analyzer or oscilloscope (hardware timing)
/// 2. Increment counters and log AFTER transmission completes
/// 3. Enable logging ONLY for single-shot debugging, then REMOVE IT
///
/// See channel_driver_parlio.cpp lines 60-74, 399-426, 686-707, 1206-1226
/// and TASK.md UPDATE #2/#3 for detailed investigation of logging impact.
///
/// ⚠️ ⚠️ ⚠️  DO NOT ADD LOGGING TO HOT PATHS - YOU WILL BREAK THE CODE ⚠️ ⚠️ ⚠️
///
/// **KNOWN LIMITATIONS:**
///
/// 1. **Buffer-Boundary Corruption (ESP32-C6 PARLIO Hardware Bug)**
///    - Accuracy: 99.97% (1 LED in 3000 may show corruption)
///    - Location: Last LED in first DMA buffer (typically LED ~103 for large strips)
///    - Signature: +1 bit on blue channel (0xAA → 0xAB), timing glitch (H 125ns vs H 500ns)
///    - Root cause: PARLIO peripheral hardware-level timing bug during buffer transition
///    - Investigation: 6 iterations, 9 mitigation strategies tested, ZERO successes
///      * Cache coherency (non-cacheable memory) - FAILED
///      * Memory ordering (RISC-V fence) - FAILED
///      * Cache line alignment - FAILED
///      * Buffer transition delays (50µs) - FAILED
///      * Padding workarounds - FAILED (caused system hangs)
///    - Recommendation: Accept 99.97% accuracy as documented limitation
///    - Alternatives: Switch to RMT driver (100% accuracy) or report bug to Espressif
///    - See PARLIO_RESEARCH.md for complete investigation details
///
/// 2. **ESP-IDF Version Dependency**
///    - Requires Arduino-ESP32 v5.5.0+ for cache sync APIs
///    - esp_cache_msync() returns ESP_ERR_INVALID_ARG (258) for DMA memory (expected)
///    - Error is benign - function provides beneficial side-effects despite error code

#pragma once

// IWYU pragma: private

#include "fl/stl/compiler_control.h"
#include "fl/stl/isr.h"
#include "fl/stl/singleton.h"
#include "fl/stl/static_assert.h"

#include "fl/channels/wave3.h"
#include "fl/channels/wave8.h"
#include "fl/chipsets/led_timing.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/channels/driver.h"
#include "fl/stl/span.h"
#include "fl/stl/vector.h"
#include "fl/stl/unique_ptr.h"

// Include extracted headers
#include "platforms/esp/32/drivers/parlio/parlio_isr_context.h"
#include "platforms/esp/32/drivers/parlio/parlio_buffer_calc.h"
#include "platforms/esp/32/drivers/parlio/parlio_debug.h"
#include "platforms/esp/32/drivers/parlio/parlio_ring_buffer.h"

// Include peripheral interface
#include "platforms/esp/32/drivers/parlio/iparlio_peripheral.h"
#include "fl/stl/noexcept.h"

FL_OPTIMIZATION_LEVEL_O3_BEGIN

namespace fl {
namespace detail {

//=============================================================================
// Engine State Enum
//=============================================================================

enum class ParlioEngineState {
    READY,      ///< Engine ready for new transmission (idle)
    BUSY,       ///< Engine actively blocked (never happens in current async implementation)
    DRAINING,   ///< Transmission in progress (ISR-driven, async)
    ERROR       ///< Error occurred during transmission
};

//=============================================================================
// PARLIO Engine - Hardware Abstraction Layer
//=============================================================================

/// @brief Singleton PARLIO hardware engine for ESP32
///
/// This class encapsulates all PARLIO hardware management, ISR handling,
/// and DMA transmission logic. The channel driver uses this HAL to submit
/// LED data without dealing with hardware details.
///
/// ## Lifecycle
/// 1. Get instance via getInstance()
/// 2. Call initialize() with hardware config (one-time setup)
/// 3. Call beginTransmission() to start LED data transmission (blocking)
/// 4. Call poll() to check status and continue populating buffers
/// 5. Repeat steps 3-4 for each frame
///
/// ## Memory Layout
/// Caller provides scratch buffer with per-lane layout:
/// ```
/// [lane0_data (laneStride bytes)][lane1_data (laneStride bytes)]...[laneN_data]
/// ```
/// Engine generates DMA buffers with PARLIO bit-parallel layout.
///
/// ## Ring Buffer Memory Management
/// - Total buffer size capped at FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES
/// - Default caps: 256 KB (ESP32-C6/S3), 512 KB (ESP32-P4)
/// - Override via build flags: -DFASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES=<bytes>
/// - When cap exceeded, system uses streaming mode (multiple iterations)
/// - Performance impact: ~30 µs overhead per streaming iteration
/// - Prevents OOM on constrained platforms while maintaining functionality
///
/// ## Interrupt Priority Configuration
/// - Default ISR priority: Level 3 (highest for C handlers on ESP32)
/// - Override via build flag: -DFL_ESP_PARLIO_ISR_PRIORITY=<level>
/// - Level 3 is recommended maximum (Level 4+ requires assembly handlers)
/// - WiFi runs at level 4, so PARLIO ISRs may be preempted during WiFi activity
/// - Supported range: 1 (low) to 3 (high) for C handlers
///
/// ## Thread Safety
/// - initialize() is NOT thread-safe (call once during setup)
/// - beginTransmission() blocks until complete (no concurrent calls)
/// - poll() safe to call anytime
/// - ISR runs asynchronously, uses memory barriers for synchronization
class ParlioEngine {
public:
    /// @brief Get singleton instance
    static ParlioEngine& getInstance() FL_NO_EXCEPT;

    /// @brief Encoding mode for the PARLIO engine
    enum class EncodingMode { CLOCKLESS, SPI };

    /// @brief Initialize PARLIO hardware for clockless mode (one-time setup)
    /// @param dataWidth PARLIO data width (1, 2, 4, 8, or 16)
    /// @param pins GPIO pins for each lane (size must equal dataWidth)
    /// @param timing Chipset timing configuration (T1, T2, T3)
    /// @param maxLedsPerChannel Maximum LEDs per channel (for buffer sizing)
    /// @return true on success, false on error
    bool initialize(size_t dataWidth,
                   const fl::vector<int>& pins,
                   const ChipsetTimingConfig& timing,
                   size_t maxLedsPerChannel) FL_NO_EXCEPT;

    /// @brief Same as initialize(), sized by LED data bytes per lane, so that
    /// RGBW lanes are not rounded to whole 3-byte LEDs.
    /// @param allowPieces if no buffer for one transfer is free, send the
    /// frame in pieces instead of failing
    bool initializeForLaneBytes(size_t dataWidth,
                                const fl::vector<int>& pins, // fl-lint: int-template-ok GPIO numbers, as in initialize()
                                const ChipsetTimingConfig& timing,
                                size_t laneBytes,
                                bool allowPieces = true) FL_NO_EXCEPT;

    /// @brief Bytes of the one-transfer buffer that the last failed
    /// initializeForLaneBytes(allowPieces = false) could not get, else 0.
    size_t missingBufferBytes() const FL_NO_EXCEPT;

    /// @brief Make every one-transfer buffer at least this large, and keep it
    /// when the bus width changes. For a frame sent in several groups; 0 = off.
    void setBufferReserve(size_t bytes) FL_NO_EXCEPT;

    /// @brief Wave encoding and clock that a chipset timing gets.
    static ParlioBufferCalculator calculatorFor(size_t dataWidth,
                                                const ChipsetTimingConfig& timing) FL_NO_EXCEPT;

    /// @brief Initialize for SPI-over-PARLIO mode (2-bit: clock + data)
    /// @param pins GPIO pins: {clockPin, dataPin} (must have exactly 2 entries)
    /// @param spiClockHz SPI clock frequency in Hz (e.g., 6000000 for APA102)
    /// @param maxBytesPerChannel Maximum encoded bytes per channel (for buffer sizing)
    /// @param mayPause The LEDs just wait if a piece comes late. Not for chips
    ///        that latch when the clock rests, like WS2801.
    /// @return true on success, false on error
    bool initializeSpi(const fl::vector<int>& pins,
                      u32 spiClockHz,
                      size_t maxBytesPerChannel,
                      bool mayPause = false) FL_NO_EXCEPT;

    /// @brief Encode a single SPI byte into 4 DMA bytes (static utility for testing)
    /// @param dataByte The SPI data byte to encode
    /// @param output 4-byte output buffer
    static void encodeSpiByteForTest(u8 dataByte, u8 output[4]) FL_NO_EXCEPT;

    /// @brief Begin LED data transmission (blocking until complete)
    /// @param scratchBuffer Per-lane scratch buffer (caller-owned)
    /// @param totalBytes Total bytes in scratch buffer (all lanes)
    /// @param numLanes Number of active lanes (1 to dataWidth)
    /// @param laneStride Bytes per lane in scratch buffer
    /// @return true on success, false on error
    ///
    /// ⚠️  CRITICAL: This function contains HOT PATH code (blocking loop)
    /// DO NOT add logging inside the blocking loop after first buffer submission
    bool beginTransmission(const u8* scratchBuffer,
                          size_t totalBytes,
                          size_t numLanes,
                          size_t laneStride) FL_NO_EXCEPT;

    /// @brief Poll engine state and continue buffer population
    /// @return Current engine state (READY, BUSY, or ERROR)
    ParlioEngineState poll() FL_NO_EXCEPT;

    /// @brief Check if transmission is in progress
    bool isTransmitting() const FL_NO_EXCEPT;

    /// @brief Get debug metrics for transmission analysis
    ParlioDebugMetrics getDebugMetrics() const FL_NO_EXCEPT;

    /// @brief Clean up debug task before DLL unload (TEST_DLL_MODE only)
    ///
    /// Call this function before DLL unload to properly join the debug task thread.
    /// The singleton is NOT destroyed - only the debug task is cleaned up.
    /// This prevents memory leaks detected by LeakSanitizer in test mode.
    void cleanup() FL_NO_EXCEPT;

    /// @brief Destructor - cleans up PARLIO hardware
    ~ParlioEngine();

    /// @brief Access the underlying peripheral (for time/delay delegation)
    IParlioPeripheral* peripheral() FL_NO_EXCEPT { return mPeripheral; }

    /// @brief Install the manager-owned poll-needed callback.
    void setPollNeededCallback(IChannelDriver::PollNeededCallback callback) FL_NO_EXCEPT;

private:
    // Singleton pattern - allow Singleton<T> to construct instance
    friend class fl::Singleton<ParlioEngine>;

    ParlioEngine() FL_NO_EXCEPT;
    ParlioEngine(const ParlioEngine&) = delete;
    ParlioEngine& operator=(const ParlioEngine&) = delete;

    /// @brief ISR callback for transmission completion
    /// ⚠️  CRITICAL: NO LOGGING IN THIS FUNCTION - Runs in interrupt context
    /// ⚠️  See ISR SAFETY RULES in ParlioIsrContext documentation
    /// @param tx_unit Opaque handle to TX unit (void* for interface compatibility)
    /// @param edata Event data (unused)
    /// @param user_ctx User context (ParlioEngine* instance)
    static bool txDoneCallback(void* tx_unit,
                              const void* edata,
                              void* user_ctx) FL_NO_EXCEPT;

    /// @brief Encodes and queues further pieces while ring buffers are free.
    /// Runs in the peripheral's refill task, not in the interrupt.
    /// @param user_data ParlioEngine instance pointer
    static void refillCallback(void* user_data) FL_NO_EXCEPT;

    /// @brief Hand the oldest encoded piece to the peripheral's queue. ISR-safe.
    bool submitNextChunk() FL_NO_EXCEPT;

    /// @brief Keep refillCallback() off the ring, and wait if it is running.
    void stopRefill() FL_NO_EXCEPT;

#ifdef FL_DEBUG
    /// @brief Debug task function for periodic ISR state logging
    /// @param arg ParlioEngine instance pointer
    /// @note Runs at low priority (1), logs ISR state every 500ms during transmission
    static void debugTaskFunction(void* arg) FL_NO_EXCEPT;
#endif

    /// @brief Populate a DMA buffer with waveform data (clockless or SPI)
    /// ⚠️  CRITICAL HOT PATH - NO LOGGING IN IMPLEMENTATION
    bool populateDmaBuffer(u8* outputBuffer,
                          size_t outputBufferCapacity,
                          size_t startByte,
                          size_t byteCount,
                          size_t& outputBytesWritten) FL_NO_EXCEPT;

    /// @brief Populate a DMA buffer with SPI clock+data encoding
    /// ⚠️  CRITICAL HOT PATH - NO LOGGING IN IMPLEMENTATION
    FL_OPTIMIZE_FUNCTION bool FL_IRAM populateDmaBufferSpi(
        u8* outputBuffer, size_t outputCapacity,
        size_t startByte, size_t byteCount,
        size_t& outputBytesWritten) FL_NO_EXCEPT;

    /// @brief Populate next available DMA buffer (incremental)
    /// ⚠️  CRITICAL HOT PATH - NO LOGGING IN IMPLEMENTATION
    /// ⚠️  Called 20+ times per transmission in tight timing loop
    /// ⚠️  Logging causes 98× performance degradation
    bool populateNextDMABuffer() FL_NO_EXCEPT;

    /// @brief Interrupt: no accepted piece is left. True if that ends the frame
    bool queueRanEmpty() FL_NO_EXCEPT;

    /// @brief End the frame because the next piece came too late
    void endFrameLate() FL_NO_EXCEPT;

    /// @brief Check if ring has space for more buffers
    bool hasRingSpace() const FL_NO_EXCEPT;

    /// @brief Allocate and initialize all ring buffers (one-time)
    bool allocateRingBuffers() FL_NO_EXCEPT;

    /// @brief Set mRingBufferCapacity and mRingBufferCount for a frame of
    /// laneBytes per lane under the given total DMA byte cap.
    void sizeRingBuffers(const ParlioBufferCalculator& calc, size_t laneBytes,
                         size_t totalCapBytes) FL_NO_EXCEPT;

    /// @brief Set mRingBufferCapacity, aligned and within one transfer
    void setRingBufferCapacity(size_t bytes) FL_NO_EXCEPT;

    /// @brief Size and allocate the DMA buffers for a frame. Falls back to
    /// the streaming ring when no block is free for the whole frame.
    bool allocateRingFor(const ParlioBufferCalculator& calc, size_t laneBytes,
                         bool allowPieces) FL_NO_EXCEPT;

    void warnNoMemory() const FL_NO_EXCEPT;

    /// @brief Size calculator for the active encoding mode
    ParlioBufferCalculator bufferCalculator() const FL_NO_EXCEPT;

    /// @brief True if one allocated buffer holds a frame of laneBytes per lane
    bool fitsOneRingBuffer(size_t laneBytes) const FL_NO_EXCEPT;

    /// @brief Allocate the remaining ring slots when a frame of laneBytes
    /// per lane will not fit in the single slot allocated for it.
    bool ensureRingSlotsFor(size_t laneBytes) FL_NO_EXCEPT;

private:
    // Initialization state
    bool mInitialized;
    size_t mDataWidth;
    size_t mActualChannels;
    size_t mDummyLanes;

    // PARLIO peripheral interface (singleton - real hardware or mock)
    IParlioPeripheral* mPeripheral;

    // GPIO pin assignments
    fl::vector<int> mPins;

    // Timing configuration
    u32 mTimingT1Ns;
    u32 mTimingT2Ns;
    u32 mTimingT3Ns;
    bool mAllowWave3;  ///< False if the chipset datasheet rules out wave3
    u32 mResetUs;  // Reset time in microseconds

    // Only the selected encoding table is live between initializations.
    union WaveLookupStorage {
        fl::Wave8ByteExpansionLut wave8;
        fl::Wave3BitExpansionLut wave3;
    };
    WaveLookupStorage mWaveLookup;
    FL_STATIC_ASSERT(sizeof(WaveLookupStorage) <= 2048,
                     "PARLIO lookup storage exceeds one active encoding table");
    bool mUseWave3;
    u32 mClockFreqHz;  // Dynamic clock frequency (wave3: per-chipset, wave8: 8MHz)

    // Encoding mode (clockless or SPI)
    EncodingMode mEncodingMode;

    // SPI clock frequency (only used in SPI mode)
    bool mMayPause = false; ///< A late piece does not end the frame
    u32 mSpiClockHz;

    // ISR context (cache-aligned, 64 bytes)
    fl::unique_ptr<ParlioIsrContext> mIsrContext;

    // Main task handle for transmission completion signaling (TaskHandle_t)
    void* mMainTaskHandle;

    // Manager-owned callback signaled when ISR state changed and poll() should run.
    IChannelDriver::PollNeededCallbackSlot mPollNeededCallback;

#ifdef FL_DEBUG
    // Debug task for periodic ISR state logging (unified task API)
    fl::task::Handle mDebugTask;
#endif

    // Ring buffer for DMA streaming (fixed 3-buffer architecture)
    fl::unique_ptr<ParlioRingBuffer3> mRingBuffer;
    // Usable bytes per ring buffer, at most one transfer. The allocation is
    // rounded up to 64 bytes.
    size_t mRingBufferCapacity;
    // Ring slots actually allocated: 1 when one buffer holds the whole frame
    // (slots 1-2 would never be written), else RING_BUFFER_COUNT.
    size_t mRingBufferCount;

    size_t mBufferReserve;      // see setBufferReserve()
    size_t mMissingBufferBytes; // see missingBufferBytes()

    // Scratch buffer pointer (owned by caller, NOT by this class)
    const u8* mScratchBuffer;
    size_t mLaneStride;

    // Error state
    fl::atomic_bool mErrorOccurred; // set by the interrupt, taken by poll()

    // TX unit enable state tracking (prevents double-disable errors)
    bool mTxUnitEnabled;

    // Lane bytes the ring buffers were last sized for. Unchanged means a
    // failed one-transfer allocation is not retried every frame.
    size_t mSizedLaneBytes;
};

} // namespace detail
} // namespace fl

FL_OPTIMIZATION_LEVEL_O3_END
