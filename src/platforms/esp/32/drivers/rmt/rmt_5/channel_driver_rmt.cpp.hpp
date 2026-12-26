// IWYU pragma: private

/// @file channel_driver_rmt.cpp
/// @brief RMT5 ChannelEngine implementation
///
/// To enable RMT operational logging (channel creation, queueing,
/// transmission):
///   #define FL_LOG_RMT_ENABLED
///
/// RMT logging uses FL_LOG_RMT which is compile-time controlled via fl/log/log.h.
/// When disabled (default), FL_LOG_RMT produces no code overhead (zero-cost
/// abstraction).

// Allow compilation on both ESP32 hardware and stub platforms (for testing)
#include "platforms/is_platform.h"
#if defined(FL_IS_ESP32) || defined(FASTLED_STUB_IMPL)

#include "fl/stl/compiler_control.h"

#ifdef FL_IS_ESP32
#include "platforms/esp/32/feature_flags/enabled.h"
#endif

// On ESP32: Check FASTLED_RMT5 flag
// On stub platforms: Always allow compilation (no feature flag check)
#if !defined(FL_IS_ESP32) || FASTLED_RMT5

#include "platforms/esp/32/drivers/rmt/rmt_5/channel_driver_rmt.h"
// FL_RMT5_USE_DMA / FL_RMT5_DMA_AUTO / FL_RMT5_DMA_MIN_SYMBOLS. Header-only and
// ESP-IDF-free, so it is available on the stub build too.
#include "platforms/esp/32/drivers/rmt/rmt_5/config.h"
#include "fl/chipsets/led_timing.h"
#include "fl/log/log.h"
#include "fl/system/delay.h"
#include "fl/task/executor.h"
#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/system/pin.h"
#include "fl/log/log.h"
#include "fl/stl/algorithm.h"
#include "fl/stl/array.h"
#include "fl/stl/bit_cast.h"
#include "fl/stl/assert.h"
#include "fl/stl/optional.h"
#include "fl/stl/scope_exit.h"
#include "fl/stl/sstream.h"
#include "fl/stl/chrono.h"
#include "fl/stl/unique_ptr.h"
#include "fl/system/trace.h"
#include "platforms/memory_barrier.h" // For FL_MEMORY_BARRIER
#include "fl/stl/noexcept.h"

// Peripheral interface includes
#include "platforms/esp/32/drivers/rmt/rmt_5/irmt5_peripheral.h"

// Platform-specific peripheral implementations
// Note: These headers define the concrete peripheral classes (ESP32 or Mock)
// and all necessary support types (RMT types, buffer pools, network detection).
// The #ifdef is isolated to these includes only - no conditional code below.
#ifndef FASTLED_STUB_IMPL
    // ESP32 platform: Real hardware drivers
    FL_EXTERN_C_BEGIN
    // IWYU pragma: begin_keep
    #include "driver/rmt_tx.h"  // For rmt_channel_handle_t, rmt_tx_done_event_data_t (callback signature)
    // IWYU pragma: end_keep
    FL_EXTERN_C_END
    #include "platforms/esp/32/drivers/rmt/rmt_5/rmt5_peripheral_esp.h"
    #include "platforms/esp/32/drivers/rmt/rmt_5/common.h"  // ESP32 constants (FASTLED_RMT5_CLOCK_HZ, IRAM_ATTR, etc.)
    #include "platforms/esp/32/drivers/rmt/rmt_5/rmt_memory_manager.h"  // RmtMemoryManager
    #include "platforms/esp/32/drivers/rmt/rmt_5/buffer_pool.h"  // RMTBufferPool
    #include "platforms/esp/32/drivers/rmt/rmt_5/network_state_tracker.h"  // NetworkStateTracker
#else
    // Stub platform: Mock implementations for testing
    #include "platforms/shared/mock/esp/32/drivers/rmt5_peripheral_mock.h"
    #include "platforms/shared/mock/esp/32/drivers/rmt5_support_stubs.h"
#endif

namespace fl {

namespace detail {
bool IRMT5Peripheral::isPinRoutingCurrent(int pin, u32 routing) FL_NO_EXCEPT {
    return getPinRouting(pin) == routing;
}
} // namespace detail

// Import types from detail namespace
using detail::IRMT5Peripheral;
using detail::Rmt5ChannelConfig;

// On ESP32: These types are in fl:: namespace
// On stub platforms: These types are in detail:: namespace
#ifdef FASTLED_STUB_IMPL
using detail::RmtMemoryManager;
using detail::NetworkStateTracker;
using detail::RMTBufferPool;
#endif
// On ESP32, these types are already in fl:: namespace so no using needed

//=============================================================================
// Platform Peripheral Selection
//=============================================================================

/// @brief Get the default peripheral instance for the current platform
/// @return Reference to platform-specific peripheral (ESP32 or Mock)
///
/// This factory function hides the platform selection logic behind a single
/// function call. The #ifdef is isolated here rather than scattered throughout
/// the codebase.
static IRMT5Peripheral& getDefaultPeripheral() FL_NO_EXCEPT {
#ifdef FASTLED_STUB_IMPL
    return detail::Rmt5PeripheralMock::instance();
#else
    return detail::Rmt5PeripheralESP::instance();
#endif
}

#if FL_HAS_WARN || FL_HAS_RMT_LOG
namespace {

enum class PendingChannelLog : u8 {
    MISSING_ENCODER,
    BUFFER_ACQUIRE_FAILED,
#if FL_HAS_RMT_LOG
    ENABLE_FAILED,
    RESET_FAILED,
#endif
    TRANSMIT_FAILED,
#if FL_HAS_RMT_LOG
    STARTED,
#endif
};

FL_NO_INLINE FL_COLD void emitPendingChannelLog(
    PendingChannelLog event, int pin, fl::size data_size,
    bool use_dma) FL_NO_EXCEPT {
    switch (event) {
#if FL_HAS_WARN
    case PendingChannelLog::MISSING_ENCODER:
        FL_WARN("Channel missing encoder for pin " << pin);
        break;
    case PendingChannelLog::BUFFER_ACQUIRE_FAILED:
        FL_WARN("Failed to acquire pooled buffer for pin " << pin << " (" << data_size << " bytes, DMA=" << use_dma << ")");
        break;
    case PendingChannelLog::TRANSMIT_FAILED:
        FL_WARN("[RMT TX] transmit() FAILED on pin " << pin);
        break;
#endif
#if FL_HAS_RMT_LOG
    case PendingChannelLog::ENABLE_FAILED:
        FL_LOG_RMT("Failed to enable channel");
        break;
    case PendingChannelLog::RESET_FAILED:
        FL_LOG_RMT("Failed to reset encoder");
        break;
    case PendingChannelLog::STARTED:
        FL_LOG_RMT("Started transmission for pin " << pin << " (" << data_size << " bytes)");
        break;
#endif
    }
}

} // namespace
#endif

#if FL_HAS_WARN
namespace {

enum class RmtChannelWarning : u8 {
    RX_DMA_CONFLICT,
    DMA_TX_ALLOCATION_FAILED,
    DMA_LEDGER_ALLOCATION_FAILED,
    DMA_CHANNEL_CREATION_FAILED,
    TX_ALLOCATION_FAILED,
    ENCODER_CREATION_FAILED,
    RECONFIGURE_CALLBACK_FAILED,
    RECONFIGURE_CHANNEL_FAILED,
};

/// Keep failure formatting out of createChannel() and reconfigureForNetwork().
/// These branches are exceptional and should not inflate their normal paths.
FL_NO_INLINE FL_COLD void emitRmtChannelWarning(
    RmtChannelWarning event, int channel_id = 0,
    fl::size available_words = 0, fl::size requested_words = 0,
    fl::size dma_channels_in_use = 0) FL_NO_EXCEPT {
    switch (event) {
    case RmtChannelWarning::RX_DMA_CONFLICT:
        FL_WARN("TX Channel: RX channel detected - disabling DMA to avoid TX/RX conflict");
        break;
    case RmtChannelWarning::DMA_TX_ALLOCATION_FAILED:
        FL_WARN("Memory manager TX allocation failed for DMA channel " << channel_id);
        break;
    case RmtChannelWarning::DMA_LEDGER_ALLOCATION_FAILED:
        FL_WARN("DMA hardware creation succeeded but memory manager allocation failed");
        break;
    case RmtChannelWarning::DMA_CHANNEL_CREATION_FAILED:
        FL_WARN("DMA channel creation failed - unexpected failure on DMA-capable platform, falling back to non-DMA");
        break;
    case RmtChannelWarning::TX_ALLOCATION_FAILED:
        FL_WARN("Memory manager TX allocation failed for channel " << channel_id << " - insufficient on-chip memory");
        FL_WARN("  Available: " << available_words << " words");
        FL_WARN("  Requested: " << requested_words << " words");
        FL_WARN("  DMA channels in use: " << dma_channels_in_use << "/1");
        break;
    case RmtChannelWarning::ENCODER_CREATION_FAILED:
        FL_WARN("Failed to create encoder for channel");
        break;
    case RmtChannelWarning::RECONFIGURE_CALLBACK_FAILED:
        FL_WARN("Failed to re-register callback for reconfigured channel " << channel_id);
        break;
    case RmtChannelWarning::RECONFIGURE_CHANNEL_FAILED:
        FL_WARN("Failed to recreate channel " << channel_id << " during Network reconfiguration");
        break;
    }
}

} // namespace
#endif

//=============================================================================
// ChannelEngineRMTImpl - Implementation class
//=============================================================================
//
// NOTE: Rmt5EncoderImpl is now in rmt5_peripheral_esp.cpp (implementation detail).
// Encoders are created via mPeripheral.createEncoder() which returns opaque void*.
//=============================================================================

/**
 * @brief Implementation class for RMT5 Channel Engine
 *
 * All ESP-IDF types, state, and implementation details are kept in this
 * private implementation class. The public interface (ChannelEngineRMT)
 * remains clean and header-only.
 */
class ChannelEngineRMTImpl : public ChannelEngineRMT {
  public:
    // Production constructor: Use default platform peripheral
    ChannelEngineRMTImpl() FL_NO_EXCEPT
        : ChannelEngineRMTImpl(getDefaultPeripheral()) {
    }

    // Testing constructor: Inject peripheral
    explicit ChannelEngineRMTImpl(IRMT5Peripheral& peripheral) FL_NO_EXCEPT
        : mPeripheral(peripheral),
          mPollNeededCallback(),
          mDMAChannelsInUse(0), mAllocationFailed(false),
          mMemoryReductionOffset(0),
          mConsecutiveAllocationFailures(0), mRecoveryWarningShown(false) {
        // Configure platform-specific logging (RMT and cache log levels)
        mPeripheral.configureLogging();

        FL_LOG_RMT("RMT Channel Engine initialized");
    }

    ~ChannelEngineRMTImpl() override {
        // The destructor body (drain-wait + per-channel cleanup loop +
        // FL_WARN timeout diagnostic + FL_LOG_RMT trailer) is a cold path -
        // only reached at process end. Move it into an FL_NO_INLINE helper
        // so its operator<< instantiations + cleanup loop body don't
        // contribute to icache footprint. #2856 item 3.1.
        destructorCleanup();
    }

    FL_NO_INLINE void destructorCleanup() FL_NO_EXCEPT {
        // Wait for all active transmissions to complete (with timeout)
        // Must wait for READY (not just !BUSY) since poll() can return DRAINING
        int timeout_iterations = 100000; // 10 seconds at 100us per iteration
        DriverState state = poll();
        while (state.state != DriverState::READY && state.state != DriverState::ERROR && timeout_iterations > 0) {
            task::yield_system(250);
            timeout_iterations--;
            state = poll();
        }
        if (timeout_iterations == 0) {
            FL_WARN_LIT("[RMT] ChannelEngineRMT destructor timeout - forcing cleanup");
        }

        // Get memory manager reference
        auto &memMgr = RmtMemoryManager::instance();

        // Destroy all channels
        for (auto &ch : mChannels) {
            if (ch.channel) {
                mPeripheral.waitAllDone(ch.channel, 1000);
                deleteHwChannel(&ch);

                // Restore GPIO pulldown when RMT channel is destroyed
                // This ensures pin returns to stable LOW state
                (fl::pinMode)(ch.pin, fl::PinMode::InputPulldown);

                // Free DMA if this channel was using it
                if (ch.useDMA) {
                    memMgr.freeDMA(ch.memoryChannelId,
                                   true); // true = TX channel
                    mDMAChannelsInUse--;
                }

                // Free memory from memory manager
                memMgr.free(ch.memoryChannelId, true); // true = TX channel
            }

            // Delete per-channel encoder
            if (ch.encoder) {
                mPeripheral.deleteEncoder(ch.encoder);
                ch.encoder = nullptr;
            }
        }
        mChannels.clear();

        FL_LOG_RMT("RMT Channel Engine destroyed");
    }

    // IChannelDriver interface implementation
    bool canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT override {
        if (!data) {
            return false;
        }
        // Clockless drivers only handle non-SPI chipsets
        return !data->isSpi();
    }

    void enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT override {
        mEnqueuedChannels.push_back(fl::move(channelData));
    }

    void show() FL_NO_EXCEPT override;

    DriverState poll() FL_NO_EXCEPT override;

    void setPollNeededCallback(PollNeededCallback callback) FL_NO_EXCEPT override {
        mPollNeededCallback.set(callback);
    }

  private:
    /// @brief Map transmission progress to a driver state.
    ///
    /// BUSY only while strips still wait for a hardware channel. Once every
    /// strip is on the wire its bytes live in our pool buffer, so the state is
    /// DRAINING: ChannelManager::onEndFrame() returns on DRAINING, which lets
    /// FastLED.show() return while RMT finishes the frame in the background.
    /// Reporting BUSY here made every show() block for the full wire time
    /// plus the reset latch (#2994).
    static DriverState::Value transmissionState(bool anyActive, bool anyPending) FL_NO_EXCEPT {
        if (!anyActive) {
            return DriverState::READY;
        }
        if (anyPending) {
            return DriverState::BUSY;
        }
        return DriverState::DRAINING;
    }

    /// @brief RMT channel state (replaces RmtWorkerSimple)
    struct ChannelState {
        ChannelState() FL_NO_EXCEPT
            : owner(nullptr),
              channel(nullptr),
              encoder(nullptr),
              pin(0),
              timing{},
              transmissionComplete(false),
              inUse(false),
              useDMA(false),
              enabled(false),
              mAllocatedWithNetwork(false),
              reset_us(0),
              pooledBuffer(),
              memoryChannelId(0),
              pinRouting(IRMT5Peripheral::kPinRoutingUnknown) {}

        ChannelState(const ChannelState& other) FL_NO_EXCEPT
            : owner(other.owner),
              channel(other.channel),
              encoder(other.encoder),
              pin(other.pin),
              timing(other.timing),
              transmissionComplete(other.transmissionComplete.load(fl::memory_order_acquire)),
              inUse(other.inUse),
              useDMA(other.useDMA),
              enabled(other.enabled),
              mAllocatedWithNetwork(other.mAllocatedWithNetwork),
              reset_us(other.reset_us),
              pooledBuffer(other.pooledBuffer),
              memoryChannelId(other.memoryChannelId),
              pinRouting(other.pinRouting) {}

        ChannelState& operator=(const ChannelState& other) FL_NO_EXCEPT {
            if (this != &other) {
                owner = other.owner;
                channel = other.channel;
                encoder = other.encoder;
                pin = other.pin;
                timing = other.timing;
                transmissionComplete.store(
                    other.transmissionComplete.load(fl::memory_order_acquire),
                    fl::memory_order_release);
                inUse = other.inUse;
                useDMA = other.useDMA;
                enabled = other.enabled;
                mAllocatedWithNetwork = other.mAllocatedWithNetwork;
                reset_us = other.reset_us;
                pooledBuffer = other.pooledBuffer;
                memoryChannelId = other.memoryChannelId;
                pinRouting = other.pinRouting;
            }
            return *this;
        }

        ChannelState(ChannelState&& other) FL_NO_EXCEPT
            : ChannelState(static_cast<const ChannelState&>(other)) {}

        ChannelState& operator=(ChannelState&& other) FL_NO_EXCEPT {
            return operator=(static_cast<const ChannelState&>(other));
        }

        ChannelEngineRMTImpl* owner;
        void* channel;  // Opaque channel handle (matches IRMT5Peripheral interface)
        void* encoder;  // Encoder handle from peripheral interface (prevents race conditions)
        int pin;        // GPIO pin number (platform-agnostic)
        ChipsetTiming timing;
        fl::atomic_bool transmissionComplete;
        bool inUse;
        bool useDMA; // Whether this channel uses DMA
        bool enabled; // rmt_enable() done; stays set across frames (#5359)
        bool mAllocatedWithNetwork; // On-chip allocation mode
        u32 reset_us;
        fl::span<u8> pooledBuffer; // Buffer acquired from pool (must be
                                        // released on complete)
        u8 memoryChannelId;        // Virtual channel ID for memory manager
                                        // accounting (vector index)
        u32 pinRouting;            // Pin routing captured when the channel
                                        // took the pin (FastLED#4905)
    };

    /// @brief Pending channel data to be transmitted when HW channels become
    /// available
    struct PendingChannel {
        ChannelDataPtr data;
    };

    /// @brief Begin LED data transmission for all channels (internal)
    /// @param channelData Span of channel data to transmit
    void beginTransmission(fl::span<const ChannelDataPtr> channelData) FL_NO_EXCEPT;

    /// @brief Acquire a channel for given pin and timing
    /// @param dataSize Size of LED data in bytes (0 = use default buffer size)
    /// @return Pointer to channel state, or nullptr if no HW available
    ChannelState *acquireChannel(int pin, const ChipsetTiming &timing,
                                 fl::size dataSize = 0) FL_NO_EXCEPT;
    FL_NO_INLINE ChannelState *acquireChannelSlow(int pin, const ChipsetTiming &timing,
                                                 fl::size dataSize) FL_NO_EXCEPT;

    /// @brief True when an observed transmit-done flag implies the RMT ISR
    /// has finished its post-completion hand-off (#5364). On one core the
    /// task cannot run until the ISR returns. On two cores poll() may run
    /// while the ISR is still deciding whether to start a queued transaction;
    /// an rmt_transmit() in that window can leave a frame queued but never
    /// started (ESP-IDF 5.5), so dual-core chips keep rmt_tx_wait_all_done().
#if defined(FL_CPU_CORES) && FL_CPU_CORES > 1
    static constexpr bool kIsrHandoffComplete = false;
#else
    static constexpr bool kIsrHandoffComplete = true;  // single core / host mock
#endif

    /// @brief Release a channel (marks as available for reuse)
    /// @param hardwareDone true when the transmit-done ISR already reported
    ///        completion, so rmt_tx_wait_all_done() would only repeat it.
    void releaseChannel(ChannelState *channel,
                        bool hardwareDone = false) FL_NO_EXCEPT;

    /// @brief Out-of-line diagnostic emitters (#2773 item 2.2).
    /// Both messages are ~15 lines of multi-line literal + integer
    /// interpolation, and live only on the cold recovery / failure paths of
    /// createChannel. Keeping them inside createChannel bloated the function
    /// to ~6.3 KB because every `operator<<` instantiation got inlined.
    /// Splitting into `noinline` helpers moves those instantiations into
    /// their own (also cold-path) functions so `--gc-sections` can keep
    /// them tiny, and createChannel shrinks proportionally.
    FL_NO_INLINE void emitRecoveryWarning(
        size_t original_symbols, size_t reduced_symbols,
        size_t external_words) FL_NO_EXCEPT {
        // Recovery diagnostics are opt-in RMT logging; build the message once.
#if FL_HAS_RMT_LOG
        FL_LOG_RMT("\n========================================\n"
            << "RMT ALLOCATION RECOVERY - ACTION REQUIRED\n"
            << "========================================\n"
            << "FastLED detected external RMT memory usage!\n"
            << "  Expected: " << original_symbols << " symbols available\n"
            << "  Actual: " << reduced_symbols << " symbols available\n"
            << "  External usage: ~" << external_words << " words\n"
            << "\n"
            << "To prevent future recovery attempts, add this to setup():\n"
            << "----------------------------------------\n"
            << "  auto& rmtMgr = fl::RmtMemoryManager::instance();\n"
            << "  rmtMgr.reserveExternalMemory(" << external_words << ", 0);\n"
            << "----------------------------------------\n"
            << "\n"
            << "FastLED will continue with reduced buffer size.\n"
            << "Performance may be degraded during WiFi/network activity.\n"
            << "========================================");
#else
        (void)original_symbols;
        (void)reduced_symbols;
        (void)external_words;
#endif
    }

    /// @brief Cold-path recovery loop for failed initial RMT allocations.
    /// Extracted from createChannel so the hot path (initial allocation
    /// succeeds, which is the common case at boot) stays small. The retry
    /// loop pulls FL_LOG_RMT/FL_WARN `fl::sstream` operator<< instantiations
    /// and a per-iteration Rmt5ChannelConfig constructor - all of which the
    /// linker would otherwise have to keep live inside the hot function body.
    /// Returns true on successful recovery (caller continues to encoder
    /// creation), false otherwise (caller returns false). Mutates
    /// mem_block_symbols to the recovered size on success. See #2773 item 2.2.
    FL_NO_INLINE bool attemptAllocationRecovery(
        ChannelState *state, int pin, int intr_priority,
        fl::size &mem_block_symbols) FL_NO_EXCEPT {
        auto &memMgr = RmtMemoryManager::instance();

        FL_LOG_RMT("RMT channel allocation failed (initial request: " << mem_block_symbols << " symbols)");
        FL_LOG_RMT("Attempting progressive memory reduction recovery...");

        mConsecutiveAllocationFailures++;
        size_t original_symbols = mem_block_symbols;
        size_t retry_count = 0;
        const size_t min_symbols = SOC_RMT_MEM_WORDS_PER_CHANNEL; // Minimum 1 block
        bool recovery_succeeded = false;
        bool success = false;

        // Progressively reduce memory until it works or we hit minimum.
        // CRITICAL: mem_block_symbols MUST be a multiple of
        // SOC_RMT_MEM_WORDS_PER_CHANNEL. Step down by whole blocks
        // (48 symbols on ESP32-S3), not by 1 symbol.
        for (size_t reduced_symbols = mem_block_symbols - SOC_RMT_MEM_WORDS_PER_CHANNEL;
             reduced_symbols >= min_symbols;
             reduced_symbols -= SOC_RMT_MEM_WORDS_PER_CHANNEL) {
            retry_count++;

            // Free previous allocation attempt
            memMgr.rollbackAllocation(state->memoryChannelId, true);

            Rmt5ChannelConfig retry_config(pin, FASTLED_RMT5_CLOCK_HZ,
                                            reduced_symbols, 1, false, intr_priority);

            FL_LOG_RMT("Retry #" << retry_count << ": Attempting " << reduced_symbols << " symbols (reduced by " << ((original_symbols - reduced_symbols)) << ")");

            success = mPeripheral.createTxChannel(retry_config, (void**)&state->channel);
            if (success) {
                mMemoryReductionOffset = original_symbols - reduced_symbols;
                mConsecutiveAllocationFailures = 0;

                size_t external_words = original_symbols - reduced_symbols;

                if (!mRecoveryWarningShown) {
                    emitRecoveryWarning(original_symbols, reduced_symbols, external_words);
                    mRecoveryWarningShown = true;
                }

                memMgr.recordRecoveryAllocation(state->memoryChannelId, reduced_symbols, true);
                FL_LOG_RMT("Recovery: Re-added allocation to ledger: " << reduced_symbols << " words for channel " << (static_cast<int>(state->memoryChannelId)));

                mem_block_symbols = reduced_symbols;
                recovery_succeeded = true;
                break;
            }
        }

        if (!recovery_succeeded) {
            emitAllocationFailureError(retry_count, original_symbols,
                                       min_symbols, static_cast<int>(pin));

            state->channel = nullptr;
            memMgr.rollbackAllocation(state->memoryChannelId, true);
            return false;
        }

        return true;
    }

    FL_NO_INLINE void emitAllocationFailureError(
        size_t retry_count, size_t original_symbols, size_t min_symbols,
        int pin) FL_NO_EXCEPT {
        // Keep formatting inside the log gate and build the message once.
#if FASTLED_LOG_RUNTIME_ENABLED
        FL_ERROR("\n========================================\n"
            << "RMT CHANNEL ALLOCATION FAILED\n"
            << "========================================\n"
            << "FastLED could not allocate RMT channel after " << retry_count << " retry attempts\n"
            << "  Platform: " << CONFIG_IDF_TARGET << "\n"
            << "  Requested: " << original_symbols << " symbols\n"
            << "  Minimum attempted: " << min_symbols << " symbols\n"
            << "\n"
            << "Possible causes:\n"
            << "  1. External code is using all RMT channels\n"
            << "  2. RMT hardware failure\n"
            << "  3. Insufficient RMT memory for platform\n"
            << "\n"
            << "LEDs on pin " << pin << " will NOT work!\n"
            << "========================================");
#else
        (void)retry_count;
        (void)original_symbols;
        (void)min_symbols;
        (void)pin;
#endif
    }

    /// @brief Create new RMT channel with given configuration
    /// @param dataSize Size of LED data in bytes (0 = use default buffer size)
    /// @return true if channel created successfully
    bool createChannel(ChannelState *state, int pin,
                       const ChipsetTiming &timing, fl::size dataSize = 0) FL_NO_EXCEPT {
        // ============================================================================
        // RMT5 MEMORY MANAGEMENT - Now using centralized RmtMemoryManager
        // ============================================================================
        // Memory allocation policy:
        // - TX channels: Always double-buffer (2x
        // SOC_RMT_MEM_WORDS_PER_CHANNEL)
        // - DMA channels: Bypass on-chip memory (allocated from DRAM instead)
        // - RX channels: User-specified size (managed separately in
        // RmtRxChannel)
        //
        // The RmtMemoryManager tracks all allocations to prevent
        // over-allocation and coordinates memory usage between TX and RX
        // channels.
        // ============================================================================

        // Assign memory channel ID only for NEW channels (not during reconfiguration)
        // Check if this state already exists in mChannels vector by comparing addresses
        bool isExistingState = false;
        for (const auto& ch : mChannels) {
            if (&ch == state) {
                isExistingState = true;
                break;
            }
        }

        if (!isExistingState) {
            // New channel: assign next available ID (will be index after push_back)
            state->memoryChannelId = static_cast<u8>(mChannels.size());
        }
        // else: Existing channel being reconfigured - keep existing memoryChannelId

        // Get memory manager reference
        auto &memMgr = RmtMemoryManager::instance();

        // Get current Network state for memory allocation.
        // Under FL_RMT_STATIC_ALLOCATION the user has asserted no
        // network during LED transmission, so this resolves to a compile-
        // time constant - the linker then drops the entire NetworkDetector
        // singleton + WiFi-state-reading chain from the binary. See #2856
        // item 3.3.
#if FL_RMT_STATIC_ALLOCATION
        constexpr bool networkActive = false;
#else
        const bool networkActive = NetworkStateTracker::instance().isActive();
#endif

        // ============================================================================
        // DMA ALLOCATION POLICY - ESP32-S3 TX/RX Conflict Avoidance
        // ============================================================================
        // ESP32-S3 has ONLY ONE RMT DMA channel (hardware limitation).
        // This DMA channel is SHARED between TX and RX channels.
        //
        // CRITICAL: On ESP32-S3, using DMA for TX while RX is active can cause
        // transmission issues where TX callbacks never fire and RX receives 0 symbols.
        // This has been observed in validation testing where I2S TX + RMT RX works
        // but RMT TX (DMA) + RMT RX fails.
        //
        // Policy:
        //   1. If RX channels are active: Force non-DMA for TX (avoid conflict)
        //   2. If no RX channels: Use DMA if available
        //
        // DMA allocation is managed centrally by RmtMemoryManager to coordinate
        // between TX (ChannelEngineRMT) and RX (RmtRxChannel) drivers.
        // ============================================================================
        // Check with memory manager if DMA is available (handles platform detection)
        bool tryDMA = memMgr.isDMAAvailable();

        // ESP32-S3 TX/RX conflict avoidance: Disable TX DMA when RX is active
        // This prevents the observed issue where TX transmissions never complete
        // when both TX (DMA) and RX are using the RMT peripheral simultaneously.
        if (tryDMA && memMgr.hasActiveRxChannels()) {
#if FL_HAS_WARN
            emitRmtChannelWarning(RmtChannelWarning::RX_DMA_CONFLICT);
#endif
            tryDMA = false;
        }
        // Short-strip sizing policy (#5161 follow-up). A DMA TX channel costs a
        // fixed 4 KB DMA-capable internal-RAM block regardless of how many LEDs
        // are on the strip. When the whole encoded frame fits in a fraction of
        // that block there is nothing to stream, so DMA only spends heap: fall
        // back to the double-buffered on-chip RMT path. See
        // FL_RMT5_DMA_AUTO / FL_RMT5_DMA_MIN_SYMBOLS in config.h.
#if FL_RMT5_DMA_AUTO
        if (tryDMA && dataSize > 0) {
            // One RMT symbol per encoded bit; LED data is raw bytes here, so
            // the encoded frame is dataSize * 8 symbols.
            const fl::size encodedSymbols = dataSize * 8u;
            if (encodedSymbols <= static_cast<fl::size>(FL_RMT5_DMA_MIN_SYMBOLS)) {
                FL_LOG_RMT("TX Channel #" << ((mChannels.size() + 1))
                          << ": short strip (" << encodedSymbols
                          << " symbols <= " << FL_RMT5_DMA_MIN_SYMBOLS
                          << "), using on-chip RMT memory");
                tryDMA = false;
            }
        }
#endif

        if (tryDMA) {
            // DMA slot available - first channel across TX/RX
            FL_LOG_RMT("TX Channel #" << ((mChannels.size() + 1)) << ": DMA slot available for pin " << (static_cast<int>(pin)) << " (data size: " << dataSize << " bytes)");
        } else {
            // DMA not available (platform doesn't support it, or slot is taken)
            FL_LOG_RMT("TX Channel #" << ((mChannels.size() + 1)) << ": DMA not available, using non-DMA for pin " << (static_cast<int>(pin)));
        }

        // Under Wi-Fi, a strip beyond the on-chip channel cap waits for a free
        // channel instead of splitting the pool into smaller buffers (#5712).
        const bool wantsDma = tryDMA && dataSize > 0;
        if (!wantsDma && onChipChannelsAtCap(networkActive)) {
            FL_LOG_RMT("On-chip channels at the network-mode cap; strip queued");
            return false;
        }

        // Allocate the encoder first so a failure cannot strand a hardware channel.
        auto *encoder = mPeripheral.createEncoder(timing, FASTLED_RMT5_CLOCK_HZ);
        if (!encoder) {
#if FL_HAS_WARN
            emitRmtChannelWarning(RmtChannelWarning::ENCODER_CREATION_FAILED);
#endif
            return false;
        }
        auto releaseEncoder = fl::make_scope_exit([this, encoder] {
            mPeripheral.deleteEncoder(encoder);
        });

        // STEP 1: Try DMA channel creation (first channel only on ESP32-S3)
        if (wantsDma) {
            // Allocate memory from memory manager (DMA bypasses on-chip memory).
            // Status-code variant avoids result<> ABI at call site (#2856 item 3.5).
            size_t dma_alloc_words = 0;
            if (!memMgr.tryAllocateTx(state->memoryChannelId, true,
                                       networkActive, dma_alloc_words)) {
#if FL_HAS_WARN
                emitRmtChannelWarning(
                    RmtChannelWarning::DMA_TX_ALLOCATION_FAILED,
                    static_cast<int>(state->memoryChannelId));
#endif
                return false;
            }

            // DMA mode: Use ESP-IDF recommended buffer size
            // ESP-IDF documentation recommends mem_block_symbols = 1024 for DMA mode
            // Reference: https://docs.espressif.com/projects/esp-idf/en/latest/esp32s3/api-reference/peripherals/rmt.html
            //
            // IMPORTANT: Unlike non-DMA mode which is limited by on-chip SRAM,
            // DMA mode streams data from DRAM. The mem_block_symbols parameter
            // controls DMA chunk size, not total capacity. Using too large a value
            // (e.g., dataSize * 8) causes ESP_ERR_INVALID_ARG from rmt_new_tx_channel().
            //
            // Related issues:
            // - https://github.com/espressif/esp-idf/issues/12564
            // - https://github.com/espressif/idf-extra-components/issues/466
            fl::size dma_mem_block_symbols = 1024;  // ESP-IDF recommended DMA buffer size
            FL_LOG_RMT("DMA allocation: " << dma_mem_block_symbols << " symbols (DMA chunk size) for " << dataSize << " bytes (" << ((dataSize / 3)) << " LEDs)");

            // RMT5 interrupt priority is always set to level 3 (highest
            // supported) RMT5 hardware limitation: Cannot boost priority above
            // level 3 Network-aware priority boost is not possible with RMT5
            int intr_priority = FL_RMT5_INTERRUPT_LEVEL; // Always level 3
            // #if FASTLED_RMT_NETWORK_PRIORITY_BOOST
            // if (networkActive) {
            //     intr_priority = FL_RMT5_INTERRUPT_LEVEL_NETWORK_MODE;
            //     FL_LOG_RMT("Network active: Boosting RMT interrupt priority
            //     to level " << intr_priority);
            // }
            // #endif

            Rmt5ChannelConfig dma_config(pin, FASTLED_RMT5_CLOCK_HZ,
                                          dma_mem_block_symbols, 1, true, intr_priority);

            bool dma_success =
                mPeripheral.createTxChannel(dma_config, (void**)&state->channel);
            if (dma_success) {
                // DMA SUCCESS - claim DMA slot in memory manager
                if (!memMgr.allocateDMA(state->memoryChannelId,
                                        true)) { // true = TX channel
#if FL_HAS_WARN
                    emitRmtChannelWarning(
                        RmtChannelWarning::DMA_LEDGER_ALLOCATION_FAILED);
#endif
                    state->pin = pin;
                    deleteHwChannel(state);
                    state->channel = nullptr;
                    memMgr.rollbackAllocation(state->memoryChannelId, true);
                    return false;
                }

                mDMAChannelsInUse++;
                state->pin = pin;
                state->timing = timing;
                state->useDMA = true;
                state->transmissionComplete.store(false, fl::memory_order_release);

                state->encoder = encoder;
                releaseEncoder.release();

                FL_LOG_RMT("TX Channel #" << ((mChannels.size() + 1)) << ": DMA enabled on GPIO " << (static_cast<int>(pin)) << " (" << dma_mem_block_symbols << " symbols)");
                state->pinRouting = mPeripheral.getPinRouting(pin);
                return true;
            } else {
                // DMA FAILED - free memory and fall through to non-DMA
                // Free memory allocation
                memMgr.rollbackAllocation(state->memoryChannelId, true);
#if FL_HAS_WARN
                emitRmtChannelWarning(
                    RmtChannelWarning::DMA_CHANNEL_CREATION_FAILED);
#endif
                if (onChipChannelsAtCap(networkActive)) {
                    return false;
                }
            }
        }

        // STEP 2: Create non-DMA channel (either DMA not attempted, failed, or
        // disabled) Allocate memory from memory manager (strip-count-aware).
        // Status-code variant avoids result<> ABI at call site (#2856 item 3.5).
#if FL_RMT_STATIC_ALLOCATION
        constexpr size_t desiredOnChip = 1;
#else
        const size_t desiredOnChip = remainingOnChipChannelsToAllocate(networkActive);
#endif
        fl::size mem_block_symbols = 0;
        if (!memMgr.tryAllocateTx(state->memoryChannelId, false,
                                   networkActive, mem_block_symbols,
                                   desiredOnChip)) {
            // Memory allocation failed - this can happen when:
            // 1. External RMT users (USB CDC, etc.) consume memory
            // 2. Too many non-DMA channels requested
            // 3. Network mode requires 3x buffering but insufficient memory
            //
            // Note: DMA channels consume 0 on-chip words, but ESP32-S3 only has
            // 1 DMA channel. Subsequent channels must use non-DMA (on-chip memory).
#if FL_HAS_WARN
            emitRmtChannelWarning(
                RmtChannelWarning::TX_ALLOCATION_FAILED,
                static_cast<int>(state->memoryChannelId),
                memMgr.availableTxWords(),
                RmtMemoryManager::calculateMemoryBlocks(networkActive, desiredOnChip) *
                    memMgr.wordsPerBlock(),
                memMgr.getDMAChannelsInUse());
#endif
            return false;
        }

        // Apply previously discovered memory reduction offset (from self-healing)
        // This prevents re-running the progressive retry on every allocation
        const size_t reserved_symbols = mem_block_symbols;
        if (mMemoryReductionOffset > 0 && mem_block_symbols > mMemoryReductionOffset) {
            FL_LOG_RMT("Applying memory reduction offset: " << mMemoryReductionOffset << " symbols (learned from previous recovery)");
            mem_block_symbols -= mMemoryReductionOffset;
        }

        // Log channel number and allocation type
#ifdef FASTLED_LOG_RMT_ENABLED
        size_t channel_num = mChannels.size() + 1;
        if (memMgr.getDMAChannelsInUse() > 0) {
            FL_LOG_RMT("OK TX Channel #" << channel_num << ": Non-DMA (double-buffer: " << mem_block_symbols << " words) - DMA slot taken by another channel");
        } else {
            FL_LOG_RMT("OK TX Channel #" << channel_num << ": Non-DMA (double-buffer: " << mem_block_symbols << " words) - No DMA support on platform");
        }
#endif

        // RMT5 interrupt priority is always set to level 3 (highest supported)
        // RMT5 hardware limitation: Cannot boost priority above level 3
        // Network-aware priority boost is not possible with RMT5
        int intr_priority = FL_RMT5_INTERRUPT_LEVEL; // Always level 3
        // #if FASTLED_RMT_NETWORK_PRIORITY_BOOST
        // if (networkActive) {
        //     intr_priority = FL_RMT5_INTERRUPT_LEVEL_NETWORK_MODE;
        //     FL_LOG_RMT("Network active: Boosting RMT interrupt priority to
        //     level " << intr_priority);
        // }
        // #endif

        Rmt5ChannelConfig tx_config(pin, FASTLED_RMT5_CLOCK_HZ,
                                     mem_block_symbols, 1, false, intr_priority);

        bool success = mPeripheral.createTxChannel(tx_config, (void**)&state->channel);

        // PROGRESSIVE RETRY MECHANISM FOR MEMORY ALLOCATION RECOVERY
        // =========================================================
        // If allocation fails: Actual RMT memory may be less than accounting expects
        // (external code using RMT peripherals, or hardware issues)
        //
        // Strategy: Progressively reduce mem_block_symbols and retry
        // - Start with full allocation (mem_block_symbols)
        // - Reduce by 1 symbol per retry until success or minimum reached
        // - Minimum: SOC_RMT_MEM_WORDS_PER_CHANNEL (1 block)

        if (success) {
            if (mem_block_symbols != reserved_symbols) {
                // Match the ledger to the size accepted by the peripheral.
                memMgr.rollbackAllocation(state->memoryChannelId, true);
                memMgr.recordRecoveryAllocation(state->memoryChannelId, mem_block_symbols, true);
            }
        } else if (mem_block_symbols > SOC_RMT_MEM_WORDS_PER_CHANNEL) {
            // Progressive memory-reduction recovery is a cold path: extracted
            // into an FL_NO_INLINE helper so its FL_WARN/FL_LOG_RMT operator<<
            // instantiations don't bloat the hot createChannel body.
            // See #2773 item 2.2.
            if (!attemptAllocationRecovery(state, pin, intr_priority, mem_block_symbols)) {
                return false;
            }
        } else {
            // Non-recoverable error (already at minimum or other failure)
            FL_LOG_RMT("Failed to create non-DMA RMT channel on pin " << (static_cast<int>(pin)));
            state->channel = nullptr;
            memMgr.rollbackAllocation(state->memoryChannelId, true);
            return false;
        }

        // NOTE: Callback registration moved to registerChannelCallback()
        // to avoid dangling pointer issues when ChannelState is copied

        state->pin = pin;
        state->timing = timing;
        state->useDMA = false; // Non-DMA channel
        state->mAllocatedWithNetwork = networkActive;
        state->transmissionComplete.store(false, fl::memory_order_release);

        state->encoder = encoder;
        releaseEncoder.release();

        FL_LOG_RMT("[RMT TX] Channel created on GPIO " << (static_cast<int>(pin)) << " (" << mem_block_symbols << " symbols, non-DMA)");
        state->pinRouting = mPeripheral.getPinRouting(pin);
        return true;
    }

    /// @brief Route the pin back to an idle channel being reused
    ///
    /// FastLED#4905: while the channel sat idle, another peripheral (or
    /// pinMode()) could take its pin. The channel kept transmitting into a
    /// pin that no longer carried its signal, so every later frame on that
    /// pin was lost.
    bool reclaimPin(ChannelState *state) FL_NO_EXCEPT {
        FL_LOG_RMT("GPIO " << state->pin << " was rerouted while idle - reclaiming it");
        // Keep the original baseline when the rebind fails, so a later frame
        // retries instead of accepting the stolen routing (the peripheral
        // warns only once).
        const auto result = mPeripheral.rebindTxPin(state->channel, state->pin);
        if (result != IRMT5Peripheral::PinRebindResult::Failed) {
            state->enabled = false;
        }
        if (result != IRMT5Peripheral::PinRebindResult::Rebound) {
            return false;
        }
        state->pinRouting = mPeripheral.getPinRouting(state->pin);
        return true;
    }

    /// @brief Delete a channel's RMT handle, disabling it first if enabled.
    ///
    /// Channels stay enabled between frames (#5359), and rmt_del_channel()
    /// rejects an enabled channel, so every deletion goes through here.
    bool deleteHwChannel(ChannelState *state) FL_NO_EXCEPT {
        if (state->enabled) {
            if (!mPeripheral.disableChannel(state->channel)) {
                FL_WARN("RMT: failed to disable channel before deletion");
                return false;
            }
            state->enabled = false;
        }
        const int held = holdOwnPin(state);
        const bool deleted = mPeripheral.deleteChannel(state->channel);
        releaseHeldPin(held, deleted);
        return deleted;
    }

    /// @brief Latch the pin that a channel is about to leave
    /// @return The pin, or -1 when the sketch or another driver has taken it
    /// over meanwhile: then it must stay as they set it up.
    int holdOwnPin(const ChannelState *state) FL_NO_EXCEPT {
        // Where the routing cannot be read, both sides are kPinRoutingUnknown.
        if (!mPeripheral.isPinRoutingCurrent(state->pin, state->pinRouting)) {
            return -1;
        }
        mPeripheral.holdPin(state->pin, true);
        return state->pin;
    }

    /// @brief Release a pin latched by holdOwnPin(), if it did
    /// @param driveLow The channel left the pin, so take it over as a plain
    /// LOW output first. Otherwise a level shifter (e.g. 74AHCT245) floats, and
    /// a pull-up on the line sends a pulse to the strip.
    void releaseHeldPin(int pin, bool driveLow) FL_NO_EXCEPT {
        if (pin < 0) {
            return;
        }
        if (driveLow) {
            (fl::digitalWrite)(pin, fl::PinValue::Low);
            (fl::pinMode)(pin, fl::PinMode::Output);
        }
        mPeripheral.holdPin(pin, false);
    }

    /// @brief Register ISR callback for channel (must be called AFTER
    /// ChannelState is in final location)
    /// @return true if callback registered successfully
    bool registerChannelCallback(ChannelState *state) FL_NO_EXCEPT;

    /// @brief Configure existing channel (handle pin/timing changes)
    /// @param dataSize Size of LED data in bytes (0 = use default buffer size)
    bool configureChannel(ChannelState *state, int pin,
                          const ChipsetTiming &timing, fl::size dataSize = 0) FL_NO_EXCEPT {
        // Check if timing changed - if so, encoder must be recreated
        bool timingChanged =
            state->channel &&
            (state->timing.T1 != timing.T1 || state->timing.T2 != timing.T2 ||
             state->timing.T3 != timing.T3 ||
             state->timing.RESET != timing.RESET);

        // If pin changed, try fast in-place GPIO rebind (ESP-IDF >= 5.5) first
        // to preserve the hardware channel, DMA attachment, and encoder.
        if (state->channel && state->pin != pin) {
            const int oldPin = state->pin;

            // Preserve the original channel until it drains.
            if (!mPeripheral.waitAllDone(state->channel, 100)) {
                return false;
            }

            // rmt_tx_switch_gpio() requires a disabled channel (RMT_FSM_INIT).
            // Disable cleanly via our tracked state before rebinding so ESP-IDF
            // does not log an error on redundant or out-of-state disable calls.
            if (state->enabled) {
                if (!mPeripheral.disableChannel(state->channel)) {
                    return false;
                }
                state->enabled = false;
            }

            // Keep driving the old pin while no output owns it.
            const int held = holdOwnPin(state);
            const auto rebindResult = mPeripheral.rebindTxPin(state->channel, pin);
            releaseHeldPin(held, rebindResult == IRMT5Peripheral::PinRebindResult::Rebound);
            if (rebindResult != IRMT5Peripheral::PinRebindResult::Failed) {
                state->enabled = false;
            }
            if (rebindResult == IRMT5Peripheral::PinRebindResult::Rebound) {
                if (static_cast<u32>(oldPin) < mChannelForPin.size() &&
                    mChannelForPin[oldPin] == state->memoryChannelId + 1) {
                    mChannelForPin[oldPin] = 0;
                }
                state->pin = pin;
                state->pinRouting = mPeripheral.getPinRouting(pin);
            } else {
                FL_LOG_RMT("Pin changed from " << oldPin << " to " << pin << ", recreating channel");

                // Fallback (ESP-IDF < 5.5 or rebind failure): destroy and recreate channel.
                if (!deleteHwChannel(state)) {
                    return false;
                }
                state->channel = nullptr;
                if (state->encoder) {
                    mPeripheral.deleteEncoder(state->encoder);
                    state->encoder = nullptr;
                }
                if (static_cast<u32>(oldPin) < mChannelForPin.size() &&
                    mChannelForPin[oldPin] == state->memoryChannelId + 1) {
                    mChannelForPin[oldPin] = 0;
                }

                // Free DMA and memory allocation
                auto &memMgr = RmtMemoryManager::instance();
                if (state->useDMA) {
                    memMgr.rollbackDMA(state->memoryChannelId,
                                       true); // true = TX channel
                    mDMAChannelsInUse--;
                }
                memMgr.rollbackAllocation(state->memoryChannelId, true);

                state->useDMA = false;
            }
        }

        // If timing changed and the channel was kept alive (same pin or in-place
        // rebind), replace the encoder.
        if (timingChanged && state->channel) {
            // Only replace the encoder when keeping the channel.
            FL_LOG_RMT("Timing changed for pin " << (static_cast<int>(pin)) << ", recreating encoder");
            FL_LOG_RMT("  Old: T1=" << state->timing.T1 << " T2=" << state->timing.T2 << " T3=" << state->timing.T3);
            FL_LOG_RMT("  New: T1=" << timing.T1 << " T2=" << timing.T2 << " T3=" << timing.T3);

            if (!mPeripheral.waitAllDone(state->channel, 100)) {
                return false;
            }

            // Keep the existing encoder usable if the replacement cannot be allocated.
            auto *encoder = mPeripheral.createEncoder(timing, FASTLED_RMT5_CLOCK_HZ);
            if (!encoder) {
                FL_WARN("Failed to recreate encoder with new timing");
                return false;
            }
            mPeripheral.deleteEncoder(state->encoder);
            state->encoder = encoder;

            FL_LOG_RMT("Encoder recreated successfully with new timing");
        }

        // Create channel if needed
        if (!state->channel) {
            if (!createChannel(state, pin, timing, dataSize)) {
                FL_LOG_RMT("Failed to recreate channel for pin " << (static_cast<int>(pin)));
                return false;
            }

            // Register callback after creation (state pointer is already stable
            // here)
            if (!registerChannelCallback(state)) {
                FL_WARN("Failed to register callback after reconfiguration");
                rollbackUnregisteredChannel(*state);
                return false;
            }
        }

        // Update timing
        state->timing = timing;
        state->transmissionComplete.store(false, fl::memory_order_release);
        return true;
    }

    FL_NO_INLINE FL_COLD void releaseFailedPendingChannel(
        ChannelState* channel, bool disable_channel) FL_NO_EXCEPT {
        if (disable_channel && mPeripheral.disableChannel(channel->channel)) {
            channel->enabled = false;
        }
        if (channel->useDMA) {
            mBufferPool.releaseDMA();
        } else {
            mBufferPool.releaseInternal(channel->pooledBuffer);
        }
        channel->pooledBuffer = fl::span<u8>();
        releaseChannel(channel);
    }

    bool hasChannelInUse() const FL_NO_EXCEPT {
        for (const auto &ch : mChannels) {
            if (ch.inUse) {
                return true;
            }
        }
        return false;
    }

    enum class TransmissionResult { STARTED, NO_CHANNEL, RETRY };

    // Share hardware acquisition, submission, and cleanup for direct and queued strips.
    // With acquireOnly, stop once the strip has a channel.
    FL_NO_INLINE TransmissionResult transmitChannel(const ChannelDataPtr& data,
                                                    bool acquireOnly = false) FL_NO_EXCEPT;

    /// @brief Create the hardware channels this frame needs before any strip
    /// starts. Creating one can hold off the refill interrupt of a strip that
    /// is already sending, which then repeats a block of old data (#5712).
    FL_NO_INLINE FL_COLD void createMissingChannels(
        fl::span<const ChannelDataPtr> strips) FL_NO_EXCEPT {
        if (hasChannelInUse()) {
            return;  // Retry on a frame where nothing is sending.
        }
        mCreateChannelsFirst = false;
        for (const auto& data : strips) {
            // Strips that get no channel here take turns.
            (void)transmitChannel(data, /*acquireOnly=*/true);
        }
        for (auto& ch : mChannels) {
            ch.inUse = false;
        }
    }

    /// @brief Process pending channels that couldn't be started earlier
    void processPendingChannels() FL_NO_EXCEPT {
        if (mPendingChannels.empty()) {
            return;
        }

        // Try to start pending channels
        for (size_t i = 0; i < mPendingChannels.size(); ) {
            const auto& pending = mPendingChannels[i];

            const auto result = transmitChannel(pending.data);
            if (result != TransmissionResult::STARTED) {
                // Only a running transfer can trigger another attempt via poll().
                if (hasChannelInUse()) {
                    ++i;
                    continue;
                }
                if (result == TransmissionResult::NO_CHANNEL) {
                    // Give the remaining strips their own setup attempt.
                    mAllocationFailed = false;
                }
            }

            // Remove from pending queue (swap with last and pop)
            if (i < mPendingChannels.size() - 1) {
                mPendingChannels[i] = mPendingChannels[mPendingChannels.size() - 1];
            }
            mPendingChannels.pop_back();
            // Don't increment i - we just moved a new element here
        }
    }

    /// @brief Destroy a single channel and free resources
    /// @param state Channel state to destroy (must not be in use)
    bool destroyChannel(ChannelState *state) FL_NO_EXCEPT;

    /// @brief Reach the total channel target by releasing idle on-chip channels.
    bool reduceOnChipChannels(size_t targetChannels) FL_NO_EXCEPT;

    /// @brief Calculate target channel count based on network state and
    /// platform
    /// @param networkActive Whether any network (WiFi, Ethernet, or Bluetooth)
    /// is currently active
    /// @return Target number of channels for current state
    size_t calculateTargetChannelCount(bool networkActive) FL_NO_EXCEPT {
        if (!networkActive) {
            // No network: Use maximum channels for platform (2x memory blocks)
            #if defined(FL_IS_ESP_32DEV)
                return 4;  // 512 words / 128 = 4 channels
            #elif defined(FL_IS_ESP_32S2)
                return 2;  // 256 words / 128 = 2 channels
            #elif defined(FL_IS_ESP_32S3)
                return 3;  // 1 DMA + 2 on-chip (192 / 96 = 2)
            #elif defined(FL_IS_ESP_32C3) || defined(FL_IS_ESP_32C6) || \
                  defined(CONFIG_IDF_TARGET_ESP32H2) || defined(CONFIG_IDF_TARGET_ESP32C5)
                return 1;  // C3/C6/H2/C5: Only 96 words
            #else
                return 1;  // Unknown platform: conservative default
            #endif
        } else {
            // Network active: Reduce channels to allow 3x buffering (except C3/C6/H2/C5)
            #if defined(FL_IS_ESP_32DEV)
                return 2;  // 512 words / 192 = 2 channels (3x buffering)
            #elif defined(FL_IS_ESP_32S2)
                return 1;  // 256 words / 192 = 1 channel (3x buffering)
            #elif defined(FL_IS_ESP_32S3)
                return 2;  // 1 DMA + 1 on-chip (192 words / 144 = 1 on-chip with 3x)
            #elif defined(FL_IS_ESP_32C3) || defined(FL_IS_ESP_32C6) || \
                  defined(CONFIG_IDF_TARGET_ESP32H2) || defined(CONFIG_IDF_TARGET_ESP32C5)
                return 1;  // C3/C6/H2/C5: Cannot use 3x (insufficient memory), keep 1 channel
            #else
                return 1;  // Unknown platform: conservative default
            #endif
        }
    }

    /// Callback registration failure is exceptional. Keep its diagnostic and
    /// rollback sequence out of the normal network-reconfiguration loop.
    FL_NO_INLINE FL_COLD void handleReconfigureCallbackFailure(
        ChannelState &state, fl::size channel_index) FL_NO_EXCEPT {
#if FL_HAS_WARN
        emitRmtChannelWarning(
            RmtChannelWarning::RECONFIGURE_CALLBACK_FAILED,
            static_cast<int>(channel_index));
#else
        (void)channel_index;
#endif
        rollbackUnregisteredChannel(state);
    }

    FL_NO_INLINE FL_COLD void rollbackUnregisteredChannel(
        ChannelState &state) FL_NO_EXCEPT {
        if (!deleteHwChannel(&state)) {
            return;
        }
        state.channel = nullptr;
        auto &memMgr = RmtMemoryManager::instance();
        if (state.encoder) {
            mPeripheral.deleteEncoder(state.encoder);
            state.encoder = nullptr;
        }
        if (state.useDMA) {
            memMgr.rollbackDMA(state.memoryChannelId, true);
            mDMAChannelsInUse--;
            state.useDMA = false;
        }
        memMgr.rollbackAllocation(state.memoryChannelId, true);
    }

#if !FL_RMT_STATIC_ALLOCATION
    /// @brief On-chip channels that fit when each gets the full network-mode
    /// buffer. Network jitter immunity wins over parallelism, so strips beyond
    /// this count are time-multiplexed (#5712). Unlimited when the network is
    /// off or FASTLED_RMT_NETWORK_REDUCE_CHANNELS=0.
    size_t maxOnChipChannels(bool networkActive) const FL_NO_EXCEPT {
#if FASTLED_RMT_NETWORK_REDUCE_CHANNELS
        const auto& memMgr = RmtMemoryManager::instance();
        const size_t wpb = memMgr.wordsPerBlock();
        if (networkActive && memMgr.hasManagedPool() && wpb > 0) {
            const size_t freeableWords = memMgr.totalFreeableTxWords();
            const size_t blocks = memMgr.calculateMemoryBlocksForPool(
                true, 1, freeableWords);
            const size_t fit = freeableWords / (wpb * blocks);
            return fit > 0 ? fit : 1;
        }
#else
        (void)networkActive;
#endif
        return static_cast<size_t>(-1);
    }

    size_t desiredOnChipChannels(bool networkActive) const FL_NO_EXCEPT {
        const size_t dma =
            (mDMAChannelsInUse > 0 &&
             !RmtMemoryManager::instance().hasActiveRxChannels())
                ? static_cast<size_t>(mDMAChannelsInUse)
                : 0;
        const size_t wanted =
            mActiveStripCount > dma ? (mActiveStripCount - dma) : 1;
        const size_t cap = maxOnChipChannels(networkActive);
        return wanted < cap ? wanted : cap;
    }

    size_t onChipChannelCount() const FL_NO_EXCEPT {
        size_t count = 0;
        for (const auto& ch : mChannels) {
            if (ch.channel && !ch.useDMA) {
                ++count;
            }
        }
        return count;
    }

    size_t remainingOnChipChannelsToAllocate(bool networkActive) const FL_NO_EXCEPT {
        const size_t totalNeeded = desiredOnChipChannels(networkActive);
        const size_t existingOnChip = onChipChannelCount();
        return totalNeeded > existingOnChip ? (totalNeeded - existingOnChip) : 1;
    }

#endif

    /// @brief True when creating another on-chip channel would exceed the
    /// network-mode channel cap.
    bool onChipChannelsAtCap(bool networkActive) const FL_NO_EXCEPT {
#if FL_RMT_STATIC_ALLOCATION
        (void)networkActive;
        return false;
#else
        return onChipChannelCount() >= maxOnChipChannels(networkActive);
#endif
    }

#if !FL_RMT_STATIC_ALLOCATION
    /// @brief Shrink oversized idle on-chip channels when active strip count grows
    /// so new strips can coexist on memory-constrained platforms (#5706, #1873).
    FL_NO_INLINE FL_COLD void reconfigureForStripCount() FL_NO_EXCEPT {
        if (!mStripCountReconfigurationPending) {
            return;
        }
        auto& memMgr = RmtMemoryManager::instance();
        const bool networkActive = NetworkStateTracker::instance().isActive();
        const size_t desiredOnChip = desiredOnChipChannels(networkActive);
        const size_t targetBlocks = memMgr.calculateMemoryBlocksForPool(
            networkActive, desiredOnChip, memMgr.totalFreeableTxWords());
        const size_t targetWords = targetBlocks * memMgr.wordsPerBlock();

        fl::vector_inlined<size_t, 16> toRecreate;
        bool deferredBusy = false;
        for (size_t i = 0; i < mChannels.size(); ++i) {
            ChannelState& state = mChannels[i];
            if (!state.channel || state.useDMA) {
                continue;
            }
            const size_t currentWords =
                memMgr.getAllocatedWords(state.memoryChannelId, true);
            if (currentWords <= targetWords) {
                continue;
            }
            if (state.inUse || !mPeripheral.waitAllDone(state.channel, 100) ||
                !deleteHwChannel(&state)) {
                deferredBusy = true;
                continue;
            }
            state.channel = nullptr;
            if (state.encoder) {
                mPeripheral.deleteEncoder(state.encoder);
                state.encoder = nullptr;
            }
            memMgr.rollbackAllocation(state.memoryChannelId, true);
            toRecreate.push_back(i);
        }

        mStripCountReconfigurationPending = deferredBusy;

        for (size_t idx : toRecreate) {
            ChannelState& state = mChannels[idx];
            if (createChannel(&state, state.pin, state.timing, 0)) {
                if (!registerChannelCallback(&state)) {
                    handleReconfigureCallbackFailure(state, idx);
                }
            } else {
#if FL_HAS_WARN
                emitRmtChannelWarning(
                    RmtChannelWarning::RECONFIGURE_CHANNEL_FAILED,
                    static_cast<int>(idx));
#endif
            }
        }
    }
#endif

#if FASTLED_RMT_NETWORK_REDUCE_CHANNELS && !FL_RMT_STATIC_ALLOCATION
    /// @brief Reconfigure channels for network state change (destroy/recreate
    /// as needed)
    void reconfigureForNetwork() FL_NO_EXCEPT {
        if (!mNetworkReconfigurationPending &&
            !RmtMemoryManager::instance().hasDistinctNetworkBlockStrategy()) {
            return;
        }
        auto& networkTracker = NetworkStateTracker::instance();
        if (!networkTracker.hasChanged() && !mNetworkReconfigurationPending) {
            return;
        }

        auto& memMgr = RmtMemoryManager::instance();
        const bool networkActive = networkTracker.isActive();
        const size_t desiredOnChip = desiredOnChipChannels(networkActive);
        const size_t freeableWords = memMgr.totalFreeableTxWords();
        const size_t nextBlocks = memMgr.calculateMemoryBlocksForPool(
            networkActive, desiredOnChip, freeableWords);
        // Compare on the post-release TX pool so existing allocations do not
        // hide an upgrade (e.g. 2x -> 3x on S3/ESP32 when Wi-Fi activates).
        if (!mNetworkReconfigurationPending &&
            memMgr.calculateMemoryBlocksForPool(
                !networkActive, desiredOnChipChannels(!networkActive),
                freeableWords) == nextBlocks) {
            return;
        }

        // Calculate target channel count for new Network state. When a managed
        // pool is present (all real ESP32 targets and pool-configured host
        // tests), derive the fit count from the actual pool and strategy so
        // Phase 1 never over-evicts channels that fit in Phase 2 (#5706).
        size_t targetChannels = calculateTargetChannelCount(networkActive);
        if (memMgr.hasManagedPool()) {
            const size_t wpb = memMgr.wordsPerBlock();
            const size_t onChipFit =
                (wpb > 0 && nextBlocks > 0)
                    ? (freeableWords / wpb) / nextBlocks
                    : 1;
            const size_t dma = mDMAChannelsInUse > 0
                                   ? static_cast<size_t>(mDMAChannelsInUse)
                                   : 0;
            targetChannels = dma + (onChipFit > 0 ? onChipFit : 1);
        }
        FL_DBG("Target channel count: " << targetChannels << " (current: " << mChannels.size() << ")");

        // PHASE 1: Free on-chip memory for larger network-mode buffers.
        if (networkActive && mChannels.size() > targetChannels &&
            !reduceOnChipChannels(targetChannels)) {
            mNetworkReconfigurationPending = true;
            return;
        }
        mNetworkReconfigurationPending = false;
        mCreateChannelsFirst = true;

        // PHASE 2: Free all idle on-chip channels needing resize first so
        // multi-channel recreations see the full released pool (#5706).
        fl::vector_inlined<size_t, 16> toRecreate;
        for (size_t i = 0; i < mChannels.size(); ++i) {
            ChannelState& state = mChannels[i];

            // DMA channels do not use the on-chip blocks being resized.
            if (!state.channel || state.useDMA ||
                state.mAllocatedWithNetwork == networkActive) {
                continue;
            }

            if (state.inUse || !mPeripheral.waitAllDone(state.channel, 100) ||
                !deleteHwChannel(&state)) {
                mNetworkReconfigurationPending = true;
                continue;
            }
            state.channel = nullptr;
            if (state.encoder) {
                mPeripheral.deleteEncoder(state.encoder);
                state.encoder = nullptr;
            }

            // Free memory allocation
            memMgr.rollbackAllocation(state.memoryChannelId,
                                      true);  // true = TX channel
            toRecreate.push_back(i);
        }

        size_t reconfigured = 0;
        for (size_t i : toRecreate) {
            ChannelState& state = mChannels[i];

            // Recreate channel with Network-appropriate memory allocation
            // Note: createChannel() will call memMgr.allocateTx() with current Network state
            if (createChannel(&state, state.pin, state.timing, 0)) {
                // Re-register callback for the recreated channel
                if (!registerChannelCallback(&state)) {
                    handleReconfigureCallbackFailure(state, i);
                } else {
                    reconfigured++;
                    FL_DBG("Successfully reconfigured channel " << i);
                }
            } else {
#if FL_HAS_WARN
                emitRmtChannelWarning(
                    RmtChannelWarning::RECONFIGURE_CHANNEL_FAILED,
                    static_cast<int>(i));
#endif
            }
        }

        FL_DBG("Network reconfiguration complete - " << reconfigured << " channels reconfigured");
    }
#endif

    /// @brief ISR callback for transmission completion
    static bool IRAM_ATTR transmitDoneCallback(
        void* channel, const void* edata,
        void* user_data) FL_NO_EXCEPT;

    /// @brief Peripheral interface (real or mock)
    IRMT5Peripheral& mPeripheral;

    /// @brief Manager-owned callback signaled from TX-done ISR.
    PollNeededCallbackSlot mPollNeededCallback;

    /// @brief All RMT channels (active and idle)
    fl::vector_inlined<ChannelState, 16> mChannels;
    // One-based channel indices, never borrowed vector pointers. Stale entries
    // after a pop/reconfiguration are rejected by size, handle and pin checks.
    fl::array<u8, 64> mChannelForPin{};

    /// @brief Pending channel data waiting for show() to be called
    fl::vector_inlined<ChannelDataPtr, 16> mEnqueuedChannels;

    /// @brief Pending channels waiting for available HW (after show() called)
    fl::vector_inlined<PendingChannel, 16> mPendingChannels;

    /// @brief Channels currently being transmitted (for cleanup on poll())
    fl::vector_inlined<ChannelDataPtr, 16> mTransmittingChannels;

    /// @brief Buffer pool for PSRAM -> DRAM/DMA memory transfer
    RMTBufferPool mBufferPool;

    /// @brief Track DMA channel usage
    ///
    /// ESP32-S3 Hardware Limitation: Only 1 RMT DMA channel available
    /// - mDMAChannelsInUse == 0: DMA available (first channel)
    /// - mDMAChannelsInUse >= 1: DMA exhausted (all subsequent channels use
    /// non-DMA)
    ///
    /// This counter is incremented when a DMA channel is successfully created
    /// and decremented when a DMA channel is destroyed.
    int mDMAChannelsInUse;

    /// @brief Track allocation failures to avoid hammering the driver
    bool mAllocationFailed;

    /// @brief Channels were added or rebuilt: see createMissingChannels().
    bool mCreateChannelsFirst = true;

    /// @brief Retry resizing channels after the network edge was consumed.
    bool mNetworkReconfigurationPending = false;

#if !FL_RMT_STATIC_ALLOCATION
    /// @brief High-water mark of simultaneously submitted strips (#5706).
    size_t mActiveStripCount = 1;

    /// @brief Retry shrinking oversized on-chip channels after strip count grows.
    bool mStripCountReconfigurationPending = false;
#endif

    /// @brief Progressive retry: Memory reduction offset (symbols to reduce per retry)
    /// When RMT allocation fails, progressively reduce memory allocation by this amount
    size_t mMemoryReductionOffset;

    /// @brief Track consecutive allocation failures for progressive retry
    size_t mConsecutiveAllocationFailures;

    /// @brief Track whether recovery warning has been shown to user
    bool mRecoveryWarningShown;
};

//=============================================================================
// Internal Transmission Logic
//=============================================================================

// On S3 keep the per-frame submission and polling path in instruction RAM
// to reduce flash fetch stalls (#5356). Define these outside the class so
// Xtensa GCC can place literals before each function. They still call flash
// code and must run in task context with the cache enabled.
#if defined(FL_IS_ESP_32S3) && !defined(FASTLED_STUB_IMPL)
IRAM_ATTR
#endif
void ChannelEngineRMTImpl::show() FL_NO_EXCEPT {
    FL_SCOPED_TRACE;
    // Callers can populate queued data up until show().
    if (mEnqueuedChannels.size() == 1) {
        if (mEnqueuedChannels[0]->getSize() == 0) {
            mEnqueuedChannels.pop_back();
            return;
        }
    } else if (!mEnqueuedChannels.empty()) {
        auto end = fl::remove_if(mEnqueuedChannels.begin(), mEnqueuedChannels.end(),
                                 [](const ChannelDataPtr& channel) FL_NO_EXCEPT {
                                     return channel->getSize() == 0;
                                 });
        while (end != mEnqueuedChannels.end()) {
            mEnqueuedChannels.pop_back();
        }
        if (mEnqueuedChannels.empty()) {
            return;
        }
    } else {
        return;
    }
    if ((hasChannelInUse() || !mPendingChannels.empty() ||
         !mTransmittingChannels.empty()) &&
        !waitForReady()) {
        // Preserve the active frame until its completion callback arrives.
        mEnqueuedChannels.clear();
        return;
    }

    // Mark all channels as in use before transmission
    for (auto &channel : mEnqueuedChannels) {
        channel->setInUse(true);
    }

    // Create a const span from the enqueued channels and pass to
    // beginTransmission
    fl::span<const ChannelDataPtr> channelSpan(mEnqueuedChannels.data(),
                                               mEnqueuedChannels.size());
    beginTransmission(channelSpan);

    // Move enqueued channels to transmitting list (async operation started)
    // Don't clear mInUse flags yet - poll() will do that when transmission
    // completes
    mTransmittingChannels = fl::move(mEnqueuedChannels);
}

#if defined(FL_IS_ESP_32S3) && !defined(FASTLED_STUB_IMPL)
IRAM_ATTR
#endif
ChannelEngineRMTImpl::DriverState ChannelEngineRMTImpl::poll() FL_NO_EXCEPT {
    // Check hardware status
    bool anyActive = false;
    int activeCount = 0;
#ifdef FASTLED_LOG_RMT_ENABLED
    int completedCount = 0;
#endif

    // Check each channel for completion
    for (auto &ch : mChannels) {
        if (!ch.inUse) {
            continue;
        }

        activeCount++;
        anyActive = true;

        if (ch.transmissionComplete.load(fl::memory_order_acquire)) {
#ifdef FASTLED_LOG_RMT_ENABLED
            completedCount++;
#endif
            FL_LOG_RMT("Channel on pin " << ch.pin << " completed transmission");

            if (!kIsrHandoffComplete &&
                !mPeripheral.isIsrHandoffComplete(ch.channel) &&
                !mPeripheral.waitAllDone(ch.channel, 100)) {
                // ISR handoff did not finish within timeout; keep ch.inUse
                // set so it stays unavailable for disable, rebind, or
                // resubmission until a subsequent poll() succeeds.
                continue;
            }

            // Without power management the channel stays enabled: the
            // next frame on this pin reuses it, and a disable/enable pair
            // per frame cost ~45 us of show() latency (#5359).
            // deleteHwChannel() disables it before deletion. With
            // CONFIG_PM_ENABLE, rmt_enable() holds a PM lock (no light
            // sleep, APB max), so release it once the frame is done.
#if defined(CONFIG_PM_ENABLE)
            if (ch.channel && ch.enabled) {
                if (mPeripheral.disableChannel(ch.channel)) {
                    ch.enabled = false;
                } else {
                    FL_LOG_RMT("Failed to disable channel");
                }
            }
#endif

            // Release channel back to pool
            FL_LOG_RMT("Releasing channel " << ch.pin);
            // On dual-core chips waitAllDone() above already completed the
            // SDK drain and cross-core ISR handoff barrier; on single-core
            // chips the ISR has returned before this task runs (#5364).
            releaseChannel(&ch, /*hardwareDone=*/true);

            // Decrement activeCount since we just released this channel
            activeCount--;

            // Try to start pending channels
            processPendingChannels();
        } else {
            FL_LOG_RMT("Channel on pin " << ch.pin << " still transmitting (inUse=true, complete=false)");
        }
    }

    // Check if any pending channels remain
    bool anyPending = false;
    if (!mPendingChannels.empty()) {
        anyActive = true;
        anyPending = true;
        FL_LOG_RMT("Pending channels: " << mPendingChannels.size());
    } else if (activeCount > 0 || hasChannelInUse()) {
        // hasChannelInUse(): a release above may have started a pending
        // strip on an already-visited channel, which activeCount missed.
        anyActive = true;
        FL_LOG_RMT("No pending channels, but " << activeCount << " active channels (" << completedCount << " completed)");
    } else {
        // No active channels and no pending channels
        anyActive = false;
    }

    // When transmission completes (READY), clear the "in use" flags and
    // release the transmitted channels.
    DriverState state = transmissionState(anyActive, anyPending);
    if (state == DriverState::READY) {
        for (auto &channel : mTransmittingChannels) {
            channel->setInUse(false);
        }
        mTransmittingChannels.clear();
    }

    return state;
}

#if defined(FL_IS_ESP_32S3) && !defined(FASTLED_STUB_IMPL)
IRAM_ATTR
#endif
void ChannelEngineRMTImpl::beginTransmission(fl::span<const ChannelDataPtr> channelData) FL_NO_EXCEPT {
    if (channelData.size() == 0) {
        FL_LOG_RMT("beginTransmission: No channels to transmit");
        return;
    }
    FL_LOG_RMT("ChannelEngineRMT::beginTransmission() is running");

#if !FL_RMT_STATIC_ALLOCATION
    if (channelData.size() > mActiveStripCount) {
        mActiveStripCount = channelData.size();
        mCreateChannelsFirst = true;
        if (!mChannels.empty()) {
            mStripCountReconfigurationPending = true;
        }
    }
    if (mStripCountReconfigurationPending) {
        reconfigureForStripCount();
    }
#endif

    // Network-aware channel reconfiguration (once per frame)
    #if FASTLED_RMT_NETWORK_REDUCE_CHANNELS && !FL_RMT_STATIC_ALLOCATION
        reconfigureForNetwork();
    #endif

    // Reset allocation failure flag at start of each frame to allow retry
    if (mAllocationFailed) {
        FL_LOG_RMT("Resetting allocation failure flag (retry at start of frame)");
        mAllocationFailed = false;
    }

    // A lone strip needs no sorting or temporary shared_ptr owners (#5382).
    if (channelData.size() == 1 && mPendingChannels.empty()) {
        const auto& data = channelData[0];
        const auto result = transmitChannel(data);
        if (result == TransmissionResult::STARTED) {
            return;
        }
        if (!hasChannelInUse()) {
            // A failed submission has no completion callback to retry it.
            mAllocationFailed = false;
            return;
        }
        mPendingChannels.push_back({data});
        return;
    }

    // Sort: smallest strips first (helps async parallelism).
    // Container is bounded at 16 by construction (fl::vector_inlined<T, 16>),
    // so use sort_small to avoid instantiating quicksort_impl in the
    // ClocklessIdf5 transitive closure - see #2907.
    fl::vector_inlined<ChannelDataPtr, 16> sorted;
    for (const auto& data : channelData) {
        sorted.push_back(data);
    }
    fl::sort_small(sorted.begin(), sorted.end(), [](const ChannelDataPtr& a, const ChannelDataPtr& b) FL_NO_EXCEPT {
        return a->getSize() > b->getSize();  // Reverse order for back-to-front processing
    });

    if (mCreateChannelsFirst) {
        createMissingChannels(sorted);
    }

    // Queue all channels as pending first. Timing remains in ChannelData.
    for (const auto& data : sorted) {
        mPendingChannels.push_back({data});
    }

    // Start as many transmissions as HW channels allow
    processPendingChannels();
}

#if defined(FL_IS_ESP_32S3) && !defined(FASTLED_STUB_IMPL)
IRAM_ATTR
#endif
ChannelEngineRMTImpl::TransmissionResult ChannelEngineRMTImpl::transmitChannel(
    const ChannelDataPtr& data, bool acquireOnly) FL_NO_EXCEPT {
    const fl::size dataSize = data->getSize();
    const auto& timingCfg = data->getTiming();
    ChipsetTiming timing = {
        timingCfg.t1_ns, timingCfg.t2_ns, timingCfg.t3_ns,
        timingCfg.reset_us, timingCfg.name
    };
    ChannelState* channel = acquireChannel(data->getPin(), timing, dataSize);
    if (!channel) {
        return TransmissionResult::NO_CHANNEL;
    }
    if (acquireOnly) {
        return TransmissionResult::STARTED;
    }

    // Verify channel has encoder (should always be true if createChannel succeeded)
    if (!channel->encoder) {
#if FL_HAS_WARN
        emitPendingChannelLog(PendingChannelLog::MISSING_ENCODER,
                              channel->pin, dataSize, channel->useDMA);
#endif
        releaseChannel(channel);
        return TransmissionResult::RETRY;
    }

    // Start transmission
    channel->reset_us = timingCfg.reset_us;
    channel->transmissionComplete.store(false, fl::memory_order_release);

    // Acquire buffer from pool (PSRAM -> DRAM/DMA transfer)
    // Note: dataSize already retrieved earlier for channel acquisition
    fl::span<u8> pooledBuffer = channel->useDMA ?
        mBufferPool.acquireDMA(dataSize) :
        mBufferPool.acquireInternal(dataSize);

    if (pooledBuffer.empty()) {
#if FL_HAS_WARN
        emitPendingChannelLog(PendingChannelLog::BUFFER_ACQUIRE_FAILED,
                              channel->pin, dataSize, channel->useDMA);
#endif
        releaseChannel(channel);
        return TransmissionResult::RETRY;
    }

    // Copy data from PSRAM to pooled buffer using writeWithPadding
    // Note: writeWithPadding uses zero padding since RMT can handle any byte array size
    data->writeWithPadding(pooledBuffer);

    // Store pooled buffer in channel state for release on completion
    channel->pooledBuffer = pooledBuffer;

    bool enable_success = channel->enabled;
    if (!enable_success) {
        // An unregistered channel is retained if its deletion failed.
        enable_success = (channel->owner || registerChannelCallback(channel)) &&
                         mPeripheral.enableChannel(channel->channel);
        channel->enabled = enable_success;
    }
    if (!enable_success) {
#if FL_HAS_RMT_LOG
        emitPendingChannelLog(PendingChannelLog::ENABLE_FAILED,
                              channel->pin, dataSize, channel->useDMA);
#endif
        releaseFailedPendingChannel(channel, false);
        return TransmissionResult::RETRY;
    }

    // Explicitly reset encoder before each transmission to ensure clean state
    if (!mPeripheral.resetEncoder(channel->encoder)) {
#if FL_HAS_RMT_LOG
        emitPendingChannelLog(PendingChannelLog::RESET_FAILED,
                              channel->pin, dataSize, channel->useDMA);
#endif
        releaseFailedPendingChannel(channel, true);
        return TransmissionResult::RETRY;
    }

    // CRITICAL: Synchronize cache before DMA transmission
    // This ensures CPU writes to the LED buffer are flushed to SRAM
    // before RMT DMA reads the data. Without this, DMA may read stale
    // cache data, causing LED color corruption on ESP32-S3/C3/C6/H2.
    // NOTE: Only call syncCache() for DMA buffers.
    // Non-DMA buffers use internal SRAM (no cache coherency issues).
    if (channel->useDMA) {
        mPeripheral.syncCache(pooledBuffer.data(), pooledBuffer.size());
    }

    // Pass pooled buffer (DRAM/DMA) instead of PSRAM pointer
    bool tx_success = mPeripheral.transmit(channel->channel, channel->encoder,
                                            pooledBuffer.data(),
                                            pooledBuffer.size());
    if (!tx_success) {
#if FL_HAS_WARN
        emitPendingChannelLog(PendingChannelLog::TRANSMIT_FAILED,
                              static_cast<int>(channel->pin), dataSize,
                              channel->useDMA);
#endif
        releaseFailedPendingChannel(channel, true);
        return TransmissionResult::RETRY;
    }

#if FL_HAS_RMT_LOG
    emitPendingChannelLog(PendingChannelLog::STARTED, channel->pin,
                          data->getSize(), channel->useDMA);
#endif

    return TransmissionResult::STARTED;
}

//=============================================================================
// Channel Management
//=============================================================================

#if defined(FL_IS_ESP_32S3) && !defined(FASTLED_STUB_IMPL)
IRAM_ATTR
#endif
ChannelEngineRMTImpl::ChannelState *ChannelEngineRMTImpl::acquireChannel(
    int pin, const ChipsetTiming &timing, fl::size dataSize) FL_NO_EXCEPT {
    if (static_cast<u32>(pin) < mChannelForPin.size()) {
        const u8 cached = mChannelForPin[pin];
        if (cached && cached <= mChannels.size()) {
            auto &ch = mChannels[cached - 1];
            if (!ch.inUse && ch.channel && ch.pin == pin) {
#if !FL_RMT_STATIC_ALLOCATION
                if (ch.timing.T1 != timing.T1 ||
                    ch.timing.T2 != timing.T2 || ch.timing.T3 != timing.T3 ||
                    ch.timing.RESET != timing.RESET) {
                    if (!configureChannel(&ch, pin, timing, dataSize)) {
                        mAllocationFailed = true;
                        return nullptr;
                    }
                }
#endif
                if (ch.pinRouting != IRMT5Peripheral::kPinRoutingUnknown &&
                    !mPeripheral.isPinRoutingCurrent(pin, ch.pinRouting) &&
                    !reclaimPin(&ch)) {
                    return nullptr;
                }
                ch.inUse = true;
                return &ch;
            }
        }
    }
    auto *channel = acquireChannelSlow(pin, timing, dataSize);
    if (channel && static_cast<u32>(pin) < mChannelForPin.size()) {
        mChannelForPin[pin] = channel->memoryChannelId + 1;
    }
    return channel;
}

ChannelEngineRMTImpl::ChannelState *ChannelEngineRMTImpl::acquireChannelSlow(
    int pin, const ChipsetTiming &timing, fl::size dataSize) FL_NO_EXCEPT {
    // Strategy 1: Find channel with matching pin (zero-cost reuse)
    // This applies to both DMA and non-DMA channels
    FL_LOG_RMT("acquireChannel: Finding channel with matching pin " << (static_cast<int>(pin)));
    for (auto &ch : mChannels) {
        if (ch.channel && ch.pin == pin) {
            // A second channel would take over the GPIO routing mid-frame.
            if (ch.inUse) {
                return nullptr;
            }
#if FL_RMT_STATIC_ALLOCATION
            // The static-allocation contract keeps the channel's pin and
            // timing immutable after setup, so reuse it without the dynamic
            // reconfiguration path.
#else
            if (!configureChannel(&ch, pin, timing, dataSize)) {
                mAllocationFailed = true;
                return nullptr;
            }
#endif
            if (ch.pinRouting != IRMT5Peripheral::kPinRoutingUnknown &&
                !mPeripheral.isPinRoutingCurrent(pin, ch.pinRouting) &&
                !reclaimPin(&ch)) {
                return nullptr;
            }
            ch.inUse = true;
            FL_LOG_RMT("Reusing " << ((ch.useDMA ? "DMA" : "non-DMA")) << " channel for pin " << (static_cast<int>(pin)));
            return &ch;
        }
    }

    // Strategy 2: Prefer any idle channel (DMA or non-DMA) that already owns
    // hardware so DMA channels are reused across multiplexed waves instead of
    // sitting idle after their initial strip finishes, while preserving the
    // RX-active DMA exclusion enforced by createChannel(). If none is
    // available, a vacant slot can hold a fresh allocation.
#if !FL_RMT_STATIC_ALLOCATION
    const bool rxActive = RmtMemoryManager::instance().hasActiveRxChannels();
    ChannelState *reusable = nullptr;
    for (auto &ch : mChannels) {
        if (ch.inUse || (ch.useDMA && rxActive)) {
            continue;
        }
        if (ch.channel) {
            reusable = &ch;
            break;
        }
        if (!reusable && !mAllocationFailed) {
            reusable = &ch;
        }
    }
    if (reusable) {
        reusable->inUse = true;
        if (!configureChannel(reusable, pin, timing, dataSize)) {
            reusable->inUse = false;
            mAllocationFailed = true;
            return nullptr;
        }
        FL_LOG_RMT("Reconfigured idle channel for pin " << (static_cast<int>(pin)));
        return reusable;
    }
#endif

    // Strategy 3: Create new channel if HW available
    // BUT: Skip if allocation previously failed (reset at start of next frame
    // in beginTransmission)
    if (mAllocationFailed) {
        FL_LOG_RMT("Skipping channel creation (allocation failed, will retry "
                   "next frame)");
        return nullptr;
    }

    ChannelState newCh = {};
    if (createChannel(&newCh, pin, timing, dataSize)) {
        newCh.inUse = true;
        mChannels.push_back(fl::move(newCh));

        // CRITICAL: Register callback AFTER pushing to vector to ensure stable
        // pointer
        ChannelState *stablePtr = &mChannels.back();
        if (!registerChannelCallback(stablePtr)) {
            FL_WARN("Failed to register callback for new channel");
            stablePtr->inUse = false;
            rollbackUnregisteredChannel(*stablePtr);
            if (!stablePtr->channel) {
                mChannels.pop_back();
            }
            mAllocationFailed = true; // Mark failure
            return nullptr;
        }

        FL_LOG_RMT("Created new channel for pin " << (static_cast<int>(pin)) << " (total: " << mChannels.size() << ")");
        return stablePtr;
    }

    // No HW channels available - mark allocation failed
    FL_LOG_RMT("Channel allocation failed - max channels reached");
    mAllocationFailed = true;
    return nullptr;
}

void ChannelEngineRMTImpl::releaseChannel(ChannelState *channel,
                                          bool hardwareDone) FL_NO_EXCEPT {
    FL_ASSERT(channel != nullptr, "releaseChannel called with nullptr");

    // ESP-IDF invokes the transmit-done callback from the TX-end interrupt,
    // after the RMT has sent the last symbol, so the pooled buffer is free.
    // rmt_tx_wait_all_done() only moves the finished transaction descriptor
    // from the complete queue back to the ready queue, which rmt_transmit()
    // also does on demand; repeating it cost ~2.1k instructions per frame
    // (#5364). The caller passes hardwareDone only where that is safe
    // (kIsrHandoffComplete); failure paths have no completion event and
    // still wait.
    if (!hardwareDone) {
        bool wait_success = mPeripheral.waitAllDone(channel->channel, 100);
        FL_ASSERT(wait_success,
                  "RMT transmission wait timeout - hardware may be stalled");
    }

    // Release pooled buffer if one was acquired
    if (!channel->pooledBuffer.empty()) {
        if (channel->useDMA) {
            mBufferPool.releaseDMA();
        } else {
            mBufferPool.releaseInternal(channel->pooledBuffer);
        }
        channel->pooledBuffer = fl::span<u8>();
    }

    channel->inUse = false;
    channel->transmissionComplete.store(false, fl::memory_order_release);

    // NOTE: Removed GPIO reconfiguration to InputPulldown
    // This was breaking RMT's GPIO matrix routing on ESP32-S3.
    // The RMT peripheral maintains ownership of the GPIO, and reconfiguring
    // it as input breaks the TX output routing for subsequent transmissions.
    // fl::pinMode(channel->pin, fl::PinMode::InputPulldown);

    // NOTE: Keep channel and encoder alive for reuse
}

bool ChannelEngineRMTImpl::registerChannelCallback(ChannelState *state) FL_NO_EXCEPT {
    FL_ASSERT(state != nullptr, "registerChannelCallback called with nullptr");
    FL_ASSERT(state->channel != nullptr,
              "registerChannelCallback called with null channel");
    state->owner = this;

    // Register transmission completion callback
    // CRITICAL: state pointer must be stable (not on stack, not subject to
    // vector reallocation)
    bool success = mPeripheral.registerTxCallback(
        state->channel,
        &transmitDoneCallback,
        state);
    if (!success) {
        state->owner = nullptr;
        FL_WARN("Failed to register callbacks");
        return false;
    }

    FL_LOG_RMT("Registered callback for channel on GPIO " << (static_cast<int>(state->pin)));
    return true;
}

//=============================================================================
// Network-Aware Channel Destruction Helpers
//=============================================================================

bool ChannelEngineRMTImpl::destroyChannel(ChannelState *state) FL_NO_EXCEPT {
    FL_ASSERT(state != nullptr, "destroyChannel called with nullptr");

    if (!state->channel) {
        return true; // Already destroyed
    }

    if (!mPeripheral.waitAllDone(state->channel, 100) ||
        !deleteHwChannel(state)) {
        FL_WARN("destroyChannel: Failed to delete channel");
        return false;
    }
    state->channel = nullptr;

    if (state->encoder) {
        mPeripheral.deleteEncoder(state->encoder);
        state->encoder = nullptr;
    }

    // Free memory resources
    auto &memMgr = RmtMemoryManager::instance();
    if (state->useDMA) {
        memMgr.freeDMA(state->memoryChannelId, true); // true = TX channel
        mDMAChannelsInUse--;
    }
    memMgr.free(state->memoryChannelId, true); // true = TX channel

    state->useDMA = false;

    FL_LOG_RMT("Destroyed channel on pin " << (static_cast<int>(state->pin)) << " (memoryChannelId: " << (static_cast<int>(state->memoryChannelId)) << ")");
    return true;
}

bool ChannelEngineRMTImpl::reduceOnChipChannels(size_t targetChannels) FL_NO_EXCEPT {
    size_t activeChannels = 0;
    for (const auto &state : mChannels) {
        if (state.channel) {
            ++activeChannels;
        }
    }

    // Walk backward without moving surviving slots. SDK callbacks retain their addresses.
    for (size_t i = mChannels.size(); i > 0 && activeChannels > targetChannels; --i) {
        auto &state = mChannels[i - 1];
        if (!state.channel || state.useDMA || state.inUse) {
            continue;
        }
        if (!destroyChannel(&state)) {
            return false;
        }
        --activeChannels;
    }
    while (!mChannels.empty() && !mChannels.back().channel) {
        mChannels.pop_back();
    }
    return activeChannels <= targetChannels;
}

//=============================================================================
// ISR Callback
//=============================================================================

/// @brief ISR callback fired when RMT transmission completes
///
/// TIMING CONTRACT:
/// ESP-IDF invokes this callback from the RMT TX-end interrupt, after the
/// peripheral has sent the final symbol, so the transmission (and any DMA or
/// encoder read of the pooled buffer) is complete when the flag is set.
///
/// SYNCHRONIZATION STRATEGY:
/// - ISR: Sets transmissionComplete flag (lightweight, non-blocking)
/// - Main thread poll(): Calls releaseChannel() when transmissionComplete is
///   true; the buffer and channel are reused from there. On single-core
///   chips it skips rmt_tx_wait_all_done(): the ISR has returned before the
///   task runs, and the wait only recycles the transaction descriptor, which
///   rmt_transmit() does itself (#5364).
/// - Dual-core: poll() may run while this ISR is still deciding whether to
///   start a queued transaction, and an rmt_transmit() in that window can
///   leave the frame queued but unstarted, so those chips keep the wait
///   (kIsrHandoffComplete).
/// - ChannelData::isInUse() stays set until releaseChannel() runs, which
///   keeps a controller from re-encoding into data still being sent.
bool IRAM_ATTR ChannelEngineRMTImpl::transmitDoneCallback(
    void* channel, const void* edata,
    void* user_data) FL_NO_EXCEPT {
    // Note: edata is rmt_tx_done_event_data_t* on ESP32, but we don't use it
    ChannelState *state = static_cast<ChannelState *>(user_data);
    if (!state) {
        // ISR callback received null user_data - this is a bug
        return false;
    }

    // Mark transmission as complete (polled by main thread)
    // NOTE: This flag triggers releaseChannel() from the main thread.
    state->transmissionComplete.store(true, fl::memory_order_release);
    if (state->owner != nullptr) {
        state->owner->mPollNeededCallback.invoke();
    }

    // Non-blocking design - the manager-owned callback performs any wakeup.
    return false; // No task switch needed
}

//=============================================================================
// Factory Method Implementation
//=============================================================================

fl::shared_ptr<ChannelEngineRMT> ChannelEngineRMT::create() FL_NO_EXCEPT {
    return fl::make_shared<ChannelEngineRMTImpl>();
}


} // namespace fl

#endif // FASTLED_RMT5 or FASTLED_STUB_IMPL

#endif // FL_IS_ESP32 or FASTLED_STUB_IMPL
