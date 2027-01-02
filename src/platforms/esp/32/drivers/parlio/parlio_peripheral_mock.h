/// @file parlio_peripheral_mock.h
/// @brief Mock PARLIO peripheral for unit testing
///
/// This class simulates ESP32 PARLIO hardware behavior for host-based unit tests.
/// It provides:
/// - Waveform data capture for validation
/// - ISR callback simulation
/// - Error injection for negative testing
/// - State inspection for debugging
///
/// ## Design Philosophy
///
/// The mock implementation is designed for TESTING, not perfect hardware simulation:
/// - Captures all transmitted data for analysis
/// - Provides hooks to inject failures
/// - Simulates ISR timing (simplified model)
/// - Exposes internal state for assertions
///
/// ## Usage in Unit Tests
///
/// ```cpp
/// // Get singleton mock peripheral instance
/// auto& mock = ParlioPeripheralMock::instance();
///
/// // Configure
/// ParlioPeripheralConfig config = {...};
/// mock.initialize(config);
///
/// // Register callback
/// mock.registerTxDoneCallback(callback, ctx);
///
/// // Transmit
/// mock.enable();
/// mock.transmit(buffer, bits, idle);
///
/// // Simulate transmission complete (trigger ISR)
/// mock.simulateTransmitComplete();
///
/// // Inspect captured waveform
/// const auto& history = mock.getTransmissionHistory();
/// REQUIRE(history.size() == 1);
/// CHECK(history[0].bit_count == expected_bits);
/// ```
///
/// ## Singleton Access Pattern
///
/// For tests that need to inspect mock state after ParlioEngine hides it:
/// ```cpp
/// ParlioEngine& driver = ParlioEngine::getInstance();
/// driver.initialize(...);
///
/// // Get mock instance via singleton
/// auto& mock = ParlioPeripheralMock::instance();
///
/// // Inspect mock state
/// CHECK(mock.isInitialized());
/// CHECK(mock.getConfig().data_width == 4);
/// ```

#pragma once

// IWYU pragma: private

// Mock implementation has no platform guards - runs on all platforms for testing
#include "platforms/esp/32/drivers/parlio/iparlio_peripheral.h"
#include "fl/stl/vector.h"
#include "fl/stl/stdint.h"
#include "fl/stl/span.h"
#include "fl/stl/map.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace detail {

//=============================================================================
// Mock Peripheral Interface
//=============================================================================

/// @brief Mock PARLIO peripheral for unit testing
///
/// Simulates PARLIO hardware with data capture and ISR simulation.
/// Designed for host-based testing without real ESP32 hardware.
///
/// This is an abstract interface - use instance() to access the singleton.
class ParlioPeripheralMock : public IParlioPeripheral {
public:
    //=========================================================================
    // Singleton Access
    //=========================================================================

    /// @brief Get the singleton mock peripheral instance
    /// @return Reference to the singleton mock peripheral
    ///
    /// This mirrors the hardware constraint that there is only one PARLIO peripheral.
    /// The instance is created on first access and persists for the program lifetime.
    static ParlioPeripheralMock& instance() FL_NO_EXCEPT;

    //=========================================================================
    // Lifecycle
    //=========================================================================

    ~ParlioPeripheralMock() override = default;

    //=========================================================================
    // IParlioPeripheral Interface Implementation
    //=========================================================================

    bool initialize(const ParlioPeripheralConfig& config) FL_NO_EXCEPT override = 0;
    bool deinitialize() FL_NO_EXCEPT override = 0;
    bool enable() FL_NO_EXCEPT override = 0;
    bool disable() FL_NO_EXCEPT override = 0;
    bool transmit(const u8* buffer, size_t bit_count, u16 idle_value) FL_NO_EXCEPT override = 0;
    bool waitAllDone(u32 timeout_ms) FL_NO_EXCEPT override = 0;
    bool registerTxDoneCallback(void* callback, void* user_ctx) FL_NO_EXCEPT override = 0;
    bool setRefillCallback(void (*callback)(void*), void* user_ctx) FL_NO_EXCEPT override = 0;
    void requestRefill() FL_NO_EXCEPT override = 0;
    u8* allocateDmaBuffer(size_t size) FL_NO_EXCEPT override = 0;
    void freeDmaBuffer(u8* buffer) FL_NO_EXCEPT override = 0;
    void delay(u32 ms) FL_NO_EXCEPT override = 0;
    u64 getMicroseconds() FL_NO_EXCEPT override = 0;
    void freeDmaBuffer(void* ptr) FL_NO_EXCEPT override = 0;

    //=========================================================================
    // Mock-Specific API (for unit tests)
    //=========================================================================

    /// @brief Transmission record (captured waveform data)
    struct TransmissionRecord {
        fl::vector<u8> buffer_copy;  ///< Copy of transmitted buffer
        size_t bit_count;                  ///< Number of bits transmitted
        u16 idle_value;               ///< Idle value used
        u64 timestamp_us;             ///< Simulated timestamp (microseconds)
        ParlioPeripheralConfig config; ///< Unit settings at that time (width, pins, clock)
    };

    //-------------------------------------------------------------------------
    // Simulation Control
    //-------------------------------------------------------------------------

    /// @brief Set simulated transmission delay
    /// @param microseconds Delay in microseconds (0 = instant)
    ///
    /// Simulates hardware transmission time. Affects waitAllDone() behavior.
    virtual void setTransmitDelay(u32 microseconds) FL_NO_EXCEPT = 0;

    /// @brief Manually trigger transmission completion (fire ISR callback)
    ///
    /// Simulates the hardware "transmission done" interrupt. Calls the
    /// registered ISR callback if one is set.
    ///
    /// Use in tests to advance the simulation:
    /// ```cpp
    /// driver.beginTransmission(...);
    /// mock->simulateTransmitComplete();  // Trigger ISR
    /// driver.poll();  // Process completion
    /// ```
    virtual void simulateTransmitComplete() FL_NO_EXCEPT = 0;

    /// @brief Inject transmission failure for negative testing
    /// @param should_fail true = fail next transmit(), false = succeed
    ///
    /// Use to test error handling paths:
    /// ```cpp
    /// mock->setTransmitFailure(true);
    /// bool result = driver.beginTransmission(...);
    /// CHECK_FALSE(result);  // Should fail
    /// ```
    virtual void setTransmitFailure(bool should_fail) FL_NO_EXCEPT = 0;

    /// Force waitAllDone() to report that the queue could not be drained.
    virtual void setWaitFailure(bool should_fail) FL_NO_EXCEPT = 0;

    /// Force initialize() to fail for negative testing.
    virtual void setInitializeFailure(bool should_fail) FL_NO_EXCEPT = 0;

    /// Force registerTxDoneCallback() to fail for negative testing.
    virtual void setRegisterCallbackFailure(bool should_fail) FL_NO_EXCEPT = 0;

    /// Make allocateDmaBuffer() fail for requests above max_bytes, as a
    /// fragmented heap does (0 = no limit).
    virtual void setDmaAllocationLimit(size_t max_bytes) FL_NO_EXCEPT = 0;

    /// Keep each transfer running, as DMA does: every delay() completes one.
    /// The transfer then records what its buffer holds when it completes, so a
    /// write to a buffer the hardware is still reading shows up in the history.
    virtual void setHoldTransfers(bool hold) FL_NO_EXCEPT = 0;

    /// Number of currently live DMA buffers allocated via allocateDmaBuffer().
    /// @brief Let the refill run only after the queue ran dry, as a busy chip does
    virtual void setRefillStall(bool stall) FL_NO_EXCEPT = 0;

    /// @brief At the n-th transmit() from now (1 = next), let all queued pieces
    /// end while it runs: `us` before it accepts its piece, or, with
    /// `itself`, right after that, together with the piece.
    virtual void setQueueEndsInTransmit(int n, u32 us, bool itself) FL_NO_EXCEPT = 0;

    /// @brief Act as if other code took a data pin; initialize() takes it back
    virtual void takePins() FL_NO_EXCEPT = 0;

    /// @brief How often a held transfer ended with none queued behind it
    /// although the frame went on: the line idles until the next transmit().
    virtual size_t getStarvedCount() const FL_NO_EXCEPT = 0;

    virtual size_t getActiveDmaAllocationCount() const FL_NO_EXCEPT = 0;

    /// @brief DMA buffers allocated since reset() before setRefillCallback()
    /// was first called
    virtual size_t getBuffersBeforeRefillCallback() const FL_NO_EXCEPT = 0;

    //-------------------------------------------------------------------------
    // Waveform Capture (for validation)
    //-------------------------------------------------------------------------

    /// @brief Get history of all transmitted waveforms
    /// @return Vector of transmission records (chronological order)
    ///
    /// Each record contains a copy of the transmitted buffer, allowing
    /// tests to validate waveform correctness.
    virtual const fl::vector<TransmissionRecord>& getTransmissionHistory() const FL_NO_EXCEPT = 0;

    /// @brief Clear transmission history (reset for next test)
    virtual void clearTransmissionHistory() FL_NO_EXCEPT = 0;

    /// @brief Get transmission data for a specific GPIO pin from the most recent transmission
    /// @param gpio_pin GPIO pin number (e.g., 1, 2, 4, 8 - actual pin numbers from config)
    /// @return Span of transmission data for the specified pin (empty if no transmission or invalid pin)
    ///
    /// Returns the untransposed waveform data for a specific GPIO pin from the most recent
    /// transmission. This is useful for validating per-pin output patterns in tests.
    ///
    /// Example:
    /// ```cpp
    /// auto& mock = ParlioPeripheralMock::instance();
    /// // ... initialize with pins {1, 2} and perform transmission ...
    /// fl::span<const uint8_t> pin1_data = mock.getTransmissionDataForPin(1);
    /// REQUIRE(pin1_data[0] == 0xFF);  // Check first byte of GPIO pin 1 waveform
    /// ```
    virtual fl::span<const u8> getTransmissionDataForPin(int gpio_pin) const FL_NO_EXCEPT = 0;

    /// @brief Untranspose interleaved bit-parallel data to per-pin waveforms
    /// @param transposed_data Interleaved bit data (output from wave8Transpose_N)
    /// @param pins GPIO pin numbers corresponding to lanes in the transposed data
    /// @return Map of GPIO pin number to waveform data
    ///
    /// This function reverses the transposition performed by wave8Transpose_N to extract
    /// the original waveform for each pin. The transposed data is in bit-parallel format
    /// where bits from multiple pins are interleaved.
    ///
    /// Example for 2-lane:
    /// ```cpp
    /// fl::vector_fixed<int, 2> pins = {1, 2};
    /// fl::vector<uint8_t> transposed = {0xAA, 0xAA, ...};  // Alternating bits
    /// auto result = untransposeParlioBitstream(transposed, pins);
    /// // result[1] = {0xFF, 0xFF, ...}  // Lane 0 waveform (all high)
    /// // result[2] = {0x00, 0x00, ...}  // Lane 1 waveform (all low)
    /// ```
    static fl::vector<fl::pair<int, fl::vector<u8>>> untransposeParlioBitstream(
        fl::span<const u8> transposed_data,
        fl::span<const int> pins,  // Pin order that will be return in the result.
        ParlioBitPackOrder packing = ParlioBitPackOrder::FL_PARLIO_MSB) FL_NO_EXCEPT;

    //-------------------------------------------------------------------------
    // State Inspection
    //-------------------------------------------------------------------------

    /// @brief Check if peripheral is initialized
    bool isInitialized() const FL_NO_EXCEPT override = 0;
    bool ownsPins() const FL_NO_EXCEPT override = 0;

    /// @brief Check if peripheral is enabled
    virtual bool isEnabled() const FL_NO_EXCEPT = 0;

    /// @brief Check if transmission is in progress
    virtual bool isTransmitting() const FL_NO_EXCEPT = 0;

    /// @brief Get total number of transmit() calls
    /// @note Waits for all pending transmissions to complete before returning
    virtual size_t getTransmitCount() const FL_NO_EXCEPT = 0;

    /// @brief Get current configuration
    virtual const ParlioPeripheralConfig& getConfig() const FL_NO_EXCEPT = 0;

    /// @brief Reset mock to uninitialized state (for testing)
    /// @note Waits for worker thread to finish pending transmissions
    /// @note Does NOT stop or restart the worker thread
    virtual void reset() FL_NO_EXCEPT = 0;
};

//=============================================================================
// Global Cleanup Function
//=============================================================================

/// @brief Clean up mock peripheral before DLL/process exit
///
/// This function should be called before DLL unload or program exit to:
/// 1. Stop the simulation thread gracefully
/// 2. Clear all allocated memory to prevent LSAN leaks
///
/// Call this from run_tests() before returning, similar to cleanup_coroutine_threads().
void cleanup_parlio_mock() FL_NO_EXCEPT;

} // namespace detail
} // namespace fl
