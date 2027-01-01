/// @file rmt5_peripheral_mock.h
/// @brief Mock RMT5 peripheral for unit testing
///
/// This class simulates ESP32 RMT5 hardware behavior for host-based unit tests.
/// It provides:
/// - Waveform data capture for validation
/// - Transmission completion callback simulation
/// - Error injection for negative testing
/// - State inspection for debugging
///
/// ## Design Philosophy
///
/// The mock implementation is designed for TESTING, not perfect hardware simulation:
/// - Captures all transmitted pixel data for analysis
/// - Provides hooks to inject failures
/// - Simulates transmission completion timing (simplified model)
/// - Exposes internal state for assertions
///
/// ## Usage in Unit Tests
///
/// ```cpp
/// // Get singleton mock peripheral instance
/// auto& mock = Rmt5PeripheralMock::instance();
///
/// // Create channel
/// void* channel_handle;
/// Rmt5ChannelConfig config(18, 40000000, 64, 1, true);
/// mock.createTxChannel(config, &channel_handle);
///
/// // Create encoder
/// void* encoder = mock.createEncoder(WS2812_TIMING, 40000000);
///
/// // Register callback
/// mock.registerTxCallback(channel_handle, callback, ctx);
///
/// // Transmit pixels
/// uint8_t pixels[] = {0xFF, 0x00, 0x00};  // Red pixel
/// mock.transmit(channel_handle, encoder, pixels, sizeof(pixels));
///
/// // Simulate transmission complete (trigger callback)
/// mock.simulateTransmitDone(channel_handle);
///
/// // Inspect captured data
/// const auto& history = mock.getTransmissionHistory();
/// REQUIRE(history.size() == 1);
/// CHECK(verifyPixelData(history[0], {0xFF, 0x00, 0x00}));
/// ```
///
/// ## Singleton Access Pattern
///
/// For tests that need to inspect mock state after ChannelEngineRMT hides it:
/// ```cpp
/// auto driver = ChannelEngineRMT::create();
/// driver->initialize(...);
///
/// // Get mock instance via singleton
/// auto& mock = Rmt5PeripheralMock::instance();
///
/// // Inspect mock state
/// CHECK(mock.getChannelCount() > 0);
/// ```

#pragma once

// IWYU pragma: private

// Mock implementation has no platform guards - runs on all platforms for testing
#include "platforms/esp/32/drivers/rmt/rmt_5/irmt5_peripheral.h"
#include "fl/chipsets/led_timing.h"
#include "fl/stl/vector.h"
#include "fl/stl/stdint.h"
#include "fl/stl/span.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace detail {

//=============================================================================
// Mock Peripheral Interface
//=============================================================================

/// @brief Mock RMT5 peripheral for unit testing
///
/// Simulates RMT5 hardware with pixel data capture and transmission simulation.
/// Designed for host-based testing without real ESP32 hardware.
///
/// This is an abstract interface - use instance() to access the singleton.
class Rmt5PeripheralMock : public IRMT5Peripheral {
public:
    //=========================================================================
    // Singleton Access
    //=========================================================================

    /// @brief Get the singleton mock peripheral instance
    /// @return Reference to the singleton mock peripheral
    ///
    /// This mirrors the hardware constraint that there is only one RMT peripheral.
    /// The instance is created on first access and persists for the program lifetime.
    static Rmt5PeripheralMock& instance() FL_NO_EXCEPT;

    //=========================================================================
    // Lifecycle
    //=========================================================================

    ~Rmt5PeripheralMock() override = default;

    //=========================================================================
    // IRMT5Peripheral Interface Implementation
    //=========================================================================

    bool createTxChannel(const Rmt5ChannelConfig& config,
                         void** out_handle) FL_NO_EXCEPT override = 0;
    bool deleteChannel(void* channel_handle) FL_NO_EXCEPT override = 0;
    bool enableChannel(void* channel_handle) FL_NO_EXCEPT override = 0;
    bool disableChannel(void* channel_handle) FL_NO_EXCEPT override = 0;
    bool transmit(void* channel_handle, void* encoder_handle,
                  const u8* buffer, size_t buffer_size) FL_NO_EXCEPT override = 0;
    bool waitAllDone(void* channel_handle, u32 timeout_ms) FL_NO_EXCEPT override = 0;
    void* createEncoder(const ChipsetTiming& timing,
                        u32 resolution_hz) FL_NO_EXCEPT override = 0;
    void deleteEncoder(void* encoder_handle) FL_NO_EXCEPT override = 0;
    bool resetEncoder(void* encoder_handle) FL_NO_EXCEPT override = 0;
    bool registerTxCallback(void* channel_handle,
                            Rmt5TxDoneCallback callback,
                            void* user_ctx) FL_NO_EXCEPT override = 0;
    void configureLogging() FL_NO_EXCEPT override = 0;
    bool syncCache(void* buffer, size_t size) FL_NO_EXCEPT override = 0;
    u8* allocateDmaBuffer(size_t size) FL_NO_EXCEPT override = 0;
    void freeDmaBuffer(u8* buffer) FL_NO_EXCEPT override = 0;
    u32 getPinRouting(int pin) FL_NO_EXCEPT override = 0;
    bool isPinRoutingCurrent(int pin, u32 routing) FL_NO_EXCEPT override = 0;
    PinRebindResult rebindTxPin(void* channel_handle, int pin) FL_NO_EXCEPT override = 0;
    void holdPin(int pin, bool hold) FL_NO_EXCEPT override = 0;

    //=========================================================================
    // Mock-Specific API (for unit tests)
    //=========================================================================

    /// @brief Transmission record (captured pixel data)
    struct TransmissionRecord {
        fl::vector<u8> buffer_copy;  ///< Copy of transmitted pixel data
        size_t buffer_size;                ///< Size of buffer in bytes
        int gpio_pin;                      ///< GPIO pin number
        ChipsetTiming timing;              ///< LED chipset timing
        u32 resolution_hz;            ///< Channel clock resolution
        bool used_dma;                     ///< Whether DMA was enabled
        size_t mem_block_symbols = 0;      ///< Channel RMT mem_block_symbols
        size_t channel_count = 0;          ///< TX channels that existed when this started
        u64 timestamp_us;             ///< Simulated timestamp (microseconds)
    };

    //-------------------------------------------------------------------------
    // Simulation Control
    //-------------------------------------------------------------------------

    /// @brief Manually trigger transmission completion for a channel (fire callback)
    /// @param channel_handle Channel handle from createTxChannel()
    ///
    /// Simulates the hardware "transmission done" interrupt. Calls the
    /// registered TX callback if one is set for this channel.
    ///
    /// Use in tests to advance the simulation:
    /// ```cpp
    /// driver.transmit(channel, encoder, pixels, size);
    /// mock.simulateTransmitDone(channel);  // Trigger callback
    /// driver.poll();  // Process completion
    /// ```
    virtual void simulateTransmitDone(void* channel_handle) FL_NO_EXCEPT = 0;

    /// @brief Inject transmission failure for negative testing
    /// @param should_fail true = fail next transmit(), false = succeed
    ///
    /// Use to test error handling paths:
    /// ```cpp
    /// mock.setTransmitFailure(true);
    /// bool result = driver.transmit(...);
    /// CHECK_FALSE(result);  // Should fail
    /// ```
    virtual void setTransmitFailure(bool should_fail) FL_NO_EXCEPT = 0;
    virtual void setDisableFailure(bool should_fail) FL_NO_EXCEPT = 0;

    /// Set whether TX callback registration fails.
    virtual void setCallbackRegistrationFailure(bool should_fail) FL_NO_EXCEPT = 0;

    virtual void setChannelDeletionFailure(bool should_fail) FL_NO_EXCEPT = 0;

    virtual void setWaitFailure(bool should_fail) FL_NO_EXCEPT = 0;

    /// @brief Inject encoder creation failure for negative testing
    virtual void setEncoderCreationFailure(bool should_fail) FL_NO_EXCEPT = 0;

    virtual void setPinRebindDisableFailure(bool should_fail) FL_NO_EXCEPT = 0;

    virtual void setPinRebindFailure(bool should_fail) FL_NO_EXCEPT = 0;

    /// @brief Limit how many TX channels can exist at once (0 = unlimited)
    ///
    /// Models hardware with fewer RMT TX channels than strips, so
    /// createTxChannel() fails once the limit is reached.
    virtual void setMaxChannels(size_t max_channels) FL_NO_EXCEPT = 0;
    virtual void setMaxSymbolsPerChannel(size_t max_symbols) FL_NO_EXCEPT = 0;

    /// @brief Hand @p pin to another peripheral (FastLED#4905)
    ///
    /// Models pinMode() or another driver routing the pin of an idle channel
    /// elsewhere; getPinRouting() reports the change until rebindTxPin().
    virtual bool simulatePinReroute(int pin) FL_NO_EXCEPT = 0;  ///< false: out of memory

    /// @brief Number of successful rebindTxPin() calls
    virtual size_t getPinRebindCount() const FL_NO_EXCEPT = 0;

    /// @brief Number of times a channel left a pin that was not held, so the
    /// line floated
    virtual size_t getUnheldPinReleaseCount() const FL_NO_EXCEPT = 0;

    /// @brief Number of times holdPin() latched a pin that another peripheral
    /// or the sketch had taken over, see simulatePinReroute()
    virtual size_t getForeignPinHoldCount() const FL_NO_EXCEPT = 0;

    /// @brief True while holdPin() keeps @p pin latched
    virtual bool isPinHeld(int pin) const FL_NO_EXCEPT = 0;
    virtual size_t getPinRoutingQueryCount() const FL_NO_EXCEPT = 0;

    //-------------------------------------------------------------------------
    // Waveform Capture (for validation)
    //-------------------------------------------------------------------------

    /// @brief Get history of all transmitted pixel data
    /// @return Vector of transmission records (chronological order)
    ///
    /// Each record contains a copy of the transmitted pixel buffer, allowing
    /// tests to validate pixel data correctness.
    virtual const fl::vector<TransmissionRecord>& getTransmissionHistory() const FL_NO_EXCEPT = 0;

    /// @brief Clear transmission history (reset for next test)
    virtual void clearTransmissionHistory() FL_NO_EXCEPT = 0;

    /// @brief Get the most recent transmission data
    /// @return Span of the most recent pixel buffer (empty if no transmissions)
    ///
    /// Returns the captured data from the most recent transmit() call.
    /// Useful for quick validation without iterating through history.
    virtual fl::span<const u8> getLastTransmissionData() const FL_NO_EXCEPT = 0;

    //-------------------------------------------------------------------------
    // State Inspection
    //-------------------------------------------------------------------------

    /// @brief Get number of active channels
    virtual size_t getChannelCount() const FL_NO_EXCEPT = 0;

    /// @brief Get number of active encoders
    virtual size_t getEncoderCount() const FL_NO_EXCEPT = 0;

    /// @brief Get total number of transmit() calls
    virtual size_t getTransmissionCount() const FL_NO_EXCEPT = 0;

    /// @brief Check if a channel is enabled
    /// @param channel_handle Channel handle from createTxChannel()
    virtual bool isChannelEnabled(void* channel_handle) const FL_NO_EXCEPT = 0;

    /// @brief Total number of successful enableChannel() calls
    virtual size_t getEnableCount() const FL_NO_EXCEPT = 0;

    /// @brief Total number of waitAllDone() calls
    virtual size_t getWaitAllDoneCount() const FL_NO_EXCEPT = 0;

    /// @brief Reset mock to initial state (for testing)
    ///
    /// This method:
    /// - Deletes all channels and encoders
    /// - Clears transmission history
    /// - Resets error injection flags
    /// - Resets internal ID counters
    virtual void reset() FL_NO_EXCEPT = 0;
};

//=============================================================================
// Validation Helpers
//=============================================================================

/// @brief Verify that transmitted pixel data matches expected data
/// @param record Transmission record from mock
/// @param expected Expected pixel data
/// @return true if data matches, false otherwise
///
/// Simple byte-wise comparison of pixel data.
inline bool verifyPixelData(const Rmt5PeripheralMock::TransmissionRecord& record,
                             fl::span<const u8> expected) FL_NO_EXCEPT {
    if (record.buffer_copy.size() != expected.size()) {
        return false;
    }
    for (size_t i = 0; i < expected.size(); i++) {
        if (record.buffer_copy[i] != expected[i]) {
            return false;
        }
    }
    return true;
}

} // namespace detail
} // namespace fl
