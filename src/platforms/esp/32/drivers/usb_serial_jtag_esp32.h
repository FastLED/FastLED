// ESP32 USB-Serial JTAG Driver - ESP32-S3/C3/C6/H2 Support
// Provides buffered serial I/O via USB-Serial JTAG peripheral

#pragma once

// IWYU pragma: private

#include "fl/stl/stdint.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/noexcept.h"
#include "platforms/esp/32/detail/usb_tx_bounded.h"

namespace fl {

/**
 * @brief USB-Serial JTAG configuration parameters
 *
 * Simplified configuration compared to UART - USB-Serial JTAG has fewer knobs.
 */
struct UsbSerialJtagConfig {
    size_t txBufferSize = 4096;   // TX ring buffer (bytes)
    size_t rxBufferSize = 4096;   // RX ring buffer (bytes)
    u32 txTimeoutMs = detail::kDefaultUsbTxTimeoutMs;  // Bounded write timeout (ms)

    /**
     * @brief Default configuration (4096-byte buffers)
     */
    static UsbSerialJtagConfig defaults() FL_NO_EXCEPT {
        return UsbSerialJtagConfig{};
    }

    /**
     * @brief High-throughput configuration (larger buffers)
     */
    static UsbSerialJtagConfig highThroughput() FL_NO_EXCEPT {
        UsbSerialJtagConfig config;
        config.txBufferSize = 4096*4;
        config.rxBufferSize = 4096*4;
        return config;
    }
};

/**
 * @brief ESP32 USB-Serial JTAG driver with buffered I/O
 *
 * DESIGN PHILOSOPHY:
 * - Drop-in replacement for UartEsp32 when USB-Serial JTAG is available
 * - Matches UartEsp32 API surface for easy swapping
 * - Automatic detection of USB connection status
 *
 * FEATURES:
 * - Buffered TX/RX with configurable ring buffers
 * - Non-blocking writes with automatic buffering
 * - Connection detection (usb_serial_jtag_is_connected)
 * - Graceful fallback to ROM UART if driver unavailable
 *
 * PLATFORM SUPPORT:
 * - ESP32-S3: USB-Serial JTAG on pins 19 (D-) and 20 (D+)
 * - ESP32-C3: USB-Serial JTAG built-in
 * - ESP32-C6: USB-Serial JTAG built-in
 * - ESP32-H2: USB-Serial JTAG built-in
 * - Other chips: Not supported (will fall back to ROM UART)
 *
 * INITIALIZATION:
 * - Lazy: Driver initialized in constructor
 * - Safe: Detects if driver already installed
 * - Fallback: Uses ROM UART if USB-Serial JTAG unavailable
 */
class UsbSerialJtagEsp32 {
public:
    /**
     * @brief Construct USB-Serial JTAG driver with specified configuration
     * @param config USB-Serial JTAG configuration parameters
     *
     * Constructor performs:
     * 1. Checks if USB-Serial JTAG is available on this chip
     * 2. Tests if driver already installed
     * 3. If not installed, installs driver with buffer sizes from config
     * 4. If installation fails, falls back to ROM UART
     */
    explicit UsbSerialJtagEsp32(const UsbSerialJtagConfig& config = UsbSerialJtagConfig::defaults()) FL_NO_EXCEPT;

    /**
     * @brief Destructor - uninstalls driver if we installed it
     */
    ~UsbSerialJtagEsp32();

    // Disable copy (USB-Serial JTAG is a hardware resource)
    UsbSerialJtagEsp32(const UsbSerialJtagEsp32&) = delete;
    UsbSerialJtagEsp32& operator=(const UsbSerialJtagEsp32&) = delete;

    // Enable move
    UsbSerialJtagEsp32(UsbSerialJtagEsp32&& other) FL_NO_EXCEPT;
    UsbSerialJtagEsp32& operator=(UsbSerialJtagEsp32&& other) FL_NO_EXCEPT;

    /**
     * @brief Write string to USB-Serial JTAG
     * @param str Null-terminated string to write
     *
     * Buffered mode: Copies to TX ring buffer (non-blocking)
     * Fallback mode: Writes directly via ROM UART (may block if full)
     */
    void write(const char* str) FL_NO_EXCEPT;

    /**
     * @brief Write raw bytes to USB-Serial JTAG (binary data)
     * @param buffer Pointer to data buffer
     * @param size Number of bytes to write
     * @return Number of bytes written
     *
     * Buffered mode: Copies to TX ring buffer (non-blocking)
     * Fallback mode: Writes directly via ROM UART (may block if full)
     */
    size_t write(const u8* buffer, size_t size) FL_NO_EXCEPT;

    /**
     * @brief Write string with newline to USB-Serial JTAG
     * @param str Null-terminated string to write
     */
    void writeln(const char* str) FL_NO_EXCEPT;

    /**
     * @brief Check how many bytes are available to read
     * @return Number of bytes in RX ring buffer (0 if fallback mode or no data)
     *
     * Only works in buffered mode. Returns 0 in fallback mode.
     */
    int available() FL_NO_EXCEPT;

    /**
     * @brief Read single byte from USB-Serial JTAG
     * @return Byte value (0-255) if data available, -1 if no data or fallback mode
     *
     * Non-blocking read (timeout=0).
     * Only works in buffered mode. Returns -1 in fallback mode.
     */
    int read() FL_NO_EXCEPT;

    /**
     * @brief Flush TX buffer and wait for transmission to complete
     * @param timeoutMs Maximum time to wait (milliseconds), clamped to the
     *                  configured TX timeout (`txTimeoutMs()`)
     * @return On ESP-IDF >= 5.4: true if TX drained, false if unbuffered,
     *         disconnected, stalled, or timed out. On ESP-IDF < 5.4 (where the
     *         SDK exposes no TX-drain or occupancy API): true if the effective
     *         timeout is 0 ms (no delay) or after the bounded best-effort
     *         delay (at most 10 ms) elapses; false if unbuffered, stalled,
     *         disconnected (IDF 5.3 only; IDF < 5.3 `isConnected()` always
     *         returns true), or a nonzero sub-tick budget could not sleep.
     *
     * Only works in buffered mode.
     */
    bool flush(u32 timeoutMs = 1000) FL_NO_EXCEPT;

    /**
     * @brief Check if USB-Serial JTAG is connected to host
     * @return true if USB cable connected and host enumerated device
     *
     * Uses usb_serial_jtag_is_connected() ESP-IDF function.
     * Returns false if driver not installed.
     */
    bool isConnected() const FL_NO_EXCEPT;

    /**
     * @brief Check if driver is in buffered mode
     * @return true if driver successfully installed, false if using ROM fallback
     */
    // USB transport speed is independent of the console baud setting.
    bool setBaudRate(u32) FL_NO_EXCEPT { return true; }

    bool isBuffered() const FL_NO_EXCEPT { return mBuffered; }
    bool isReady() const FL_NO_EXCEPT { return isBuffered() && isConnected(); }
    void setTxTimeoutMs(u32 timeoutMs) FL_NO_EXCEPT { mTxState.setTimeoutMs(timeoutMs); }
    u32 txTimeoutMs() const FL_NO_EXCEPT { return mTxState.timeoutMs(); }
    bool isTxStalled() const FL_NO_EXCEPT { return mTxState.isStalled(); }

    /**
     * @brief Outcome of the constructor's driver-install attempt
     *
     * Records what happened during initDriver() so callers (notably EspIO)
     * can surface a single human-readable diagnostic once the normal logging
     * sink is up — the install runs inside the singleton constructor where
     * FL_PRINT would re-enter the in-progress singleton.
     */
    enum class InitOutcome : u8 {
        kNotInitialized = 0,
        kPreInstalled,          ///< driver was already installed (Arduino/bootloader)
        kInstalledOk,           ///< we installed and verified the driver
        kInstalledUnverified,   ///< we installed, verification API unavailable (IDF<5.4)
        kInstallFailed,         ///< usb_serial_jtag_driver_install returned non-OK
        kVerificationFailed,    ///< installed but is_driver_installed() returned false
        kNotAvailable,          ///< chip lacks USB-Serial JTAG support
    };

    InitOutcome initOutcome() const FL_NO_EXCEPT { return mInitOutcome; }
    // esp_err_t == int32_t. Returns ESP_OK (0) unless initOutcome() == kInstallFailed.
    i32 initError() const FL_NO_EXCEPT { return mInitError; }

private:
    UsbSerialJtagConfig mConfig;  // Configuration parameters
    bool mBuffered;               // true if driver installed, false if using ROM fallback
    bool mInstalledDriver;        // true if WE installed the driver (vs inherited from Arduino)
    bool mHasPeek;                // true if available() cached one byte
    u8 mPeekByte;                 // cached byte from the non-blocking availability probe
    InitOutcome mInitOutcome;     // recorded constructor outcome (see InitOutcome)
    i32 mInitError;               // esp_err_t from driver_install on kInstallFailed
    static constexpr size_t kRxCacheSize = 64;
    u8 mRxCache[kRxCacheSize];    // bytes prefetched by available()
    size_t mRxCacheRead;          // read index into mRxCache
    size_t mRxCacheCount;         // number of valid cached bytes
    detail::UsbTxState mTxState;  // bounded TX timeout + fast-drop stall state

    // Helper: Initialize USB-Serial JTAG driver (called by constructor)
    bool initDriver() FL_NO_EXCEPT;
    void fillRxCache() FL_NO_EXCEPT;
};

} // namespace fl
