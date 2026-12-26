/// @file rmt5_peripheral_esp.h
/// @brief Real ESP32 RMT5 peripheral interface (thin header)
///
/// This header provides a thin interface to the ESP32 RMT5 hardware.
/// All implementation details and ESP-IDF dependencies are in the .cpp file.
///
/// ## Design Philosophy
///
/// This implementation follows the "thin wrapper" pattern:
/// - NO business logic (pure delegation to ESP-IDF)
/// - NO state validation beyond what ESP-IDF provides
/// - NO performance overhead (inline-able calls)
/// - ALL logic stays in ChannelEngineRMT (testable via mock)
///
/// ## Thread Safety
///
/// Thread safety is inherited from ESP-IDF RMT driver:
/// - createTxChannel() NOT thread-safe (call once per channel)
/// - transmit() can be called from ISR context (ISR-safe)
/// - Other methods NOT thread-safe (caller synchronizes)
///
/// ## Error Handling
///
/// All methods return bool for success/failure:
/// - true: Operation succeeded (ESP_OK)
/// - false: Operation failed (any ESP-IDF error code)
///
/// Detailed error codes are NOT propagated through the interface.
/// The ChannelEngineRMT logs errors internally for debugging.

#pragma once

// IWYU pragma: private

#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

#include "platforms/esp/32/feature_flags/enabled.h"

#if FASTLED_RMT5

#include "platforms/esp/32/drivers/rmt/rmt_5/irmt5_peripheral.h"
#include "fl/stl/singleton.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace detail {

// Forward declaration for Singleton friendship
class Rmt5PeripheralESPImpl;

//=============================================================================
// Real Hardware Peripheral Interface
//=============================================================================

/// @brief Real ESP32 RMT5 peripheral interface
///
/// Thin wrapper around ESP-IDF RMT5 APIs. All methods delegate
/// directly to ESP-IDF with minimal overhead.
///
/// This is an abstract interface - use instance() to access the singleton.
class Rmt5PeripheralESP : public IRMT5Peripheral {
public:
    /// @brief Get the singleton instance
    /// @return Reference to the singleton peripheral
    ///
    /// Mirrors the hardware constraint that there is only one RMT peripheral
    /// (though multiple channels can be created).
    static Rmt5PeripheralESP& instance() FL_NO_EXCEPT;

    /// @brief Destructor - cleanup is handled by implementation
    ~Rmt5PeripheralESP() override;

    // Prevent copying (singleton pattern)
    Rmt5PeripheralESP(const Rmt5PeripheralESP&) = delete;
    Rmt5PeripheralESP& operator=(const Rmt5PeripheralESP&) = delete;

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
    bool isIsrHandoffComplete(void* channel_handle) FL_NO_EXCEPT override = 0;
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

protected:
    /// @brief Protected constructor for singleton
    Rmt5PeripheralESP() = default;
};

} // namespace detail
} // namespace fl

#endif // FASTLED_RMT5
#endif // FL_IS_ESP32
