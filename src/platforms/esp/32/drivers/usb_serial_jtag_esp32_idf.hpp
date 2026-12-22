// IWYU pragma: private

// ESP32 USB-Serial JTAG Driver Implementation - Full Feature Support

#include "platforms/is_platform.h"
#ifdef FL_IS_ESP32

#include "usb_serial_jtag_esp32.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
#include "platforms/esp/esp_version.h"
#include "platforms/esp/32/detail/console_config.h"

// ESP-IDF headers (only in .cpp.hpp, not in .h)
FL_EXTERN_C_BEGIN
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(6, 0, 0)
#include "esp_rom_serial_output.h"
#elif ESP_IDF_VERSION_4_OR_HIGHER
#include "esp_rom_uart.h"
#else
// IWYU pragma: begin_keep
#include "rom/uart.h"
// IWYU pragma: end_keep
#endif

#if FL_ESP_HAS_USB_SERIAL_JTAG
#define FL_HAS_USB_SERIAL_JTAG 1
// IWYU pragma: begin_keep
#include "driver/usb_serial_jtag.h"
// IWYU pragma: end_keep
// IWYU pragma: begin_keep
#include "freertos/FreeRTOS.h"  // For vTaskDelay
// IWYU pragma: end_keep
// IWYU pragma: begin_keep
#include "freertos/task.h"       // For portTICK_PERIOD_MS
// IWYU pragma: end_keep
#endif

FL_EXTERN_C_END

// Compatibility: esp_rom_output_tx_one_char was added in ESP-IDF 5.3.
// Older IDF versions only have esp_rom_uart_tx_one_char.
#if !ESP_IDF_VERSION_4_OR_HIGHER
#define esp_rom_output_tx_one_char(c) uart_tx_one_char(c)
#elif ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 3, 0)
#define esp_rom_output_tx_one_char(c) esp_rom_uart_tx_one_char(c)
#endif

namespace fl {

// ============================================================================
// UsbSerialJtagEsp32 Implementation
// ============================================================================

UsbSerialJtagEsp32::UsbSerialJtagEsp32(const UsbSerialJtagConfig& config) FL_NO_EXCEPT
    : mConfig(config)
    , mBuffered(false)
    , mInstalledDriver(false)
    , mHasPeek(false)
    , mPeekByte(0)
    , mInitOutcome(InitOutcome::kNotInitialized)
    , mInitError(0)
    , mRxCacheRead(0)
    , mRxCacheCount(0)
    , mTxState(config.txTimeoutMs, false)
    , mLegacyStallMs(0) {

    // Initialize driver
    initDriver();
}

UsbSerialJtagEsp32::~UsbSerialJtagEsp32() {
#ifdef FL_HAS_USB_SERIAL_JTAG
    // Only uninstall if WE installed it (don't uninstall Arduino's driver)
    if (mInstalledDriver) {
        usb_serial_jtag_driver_uninstall();
    }
#endif
}

UsbSerialJtagEsp32::UsbSerialJtagEsp32(UsbSerialJtagEsp32&& other) FL_NO_EXCEPT
    : mConfig(other.mConfig)
    , mBuffered(other.mBuffered)
    , mInstalledDriver(other.mInstalledDriver)
    , mHasPeek(other.mHasPeek)
    , mPeekByte(other.mPeekByte)
    , mInitOutcome(other.mInitOutcome)
    , mInitError(other.mInitError)
    , mRxCacheRead(other.mRxCacheRead)
    , mRxCacheCount(other.mRxCacheCount)
    , mTxState(other.mTxState)
    , mLegacyStallMs(other.mLegacyStallMs.load()) {
    for (size_t i = 0; i < kRxCacheSize; ++i) {
        mRxCache[i] = other.mRxCache[i];
    }
    // Mark other as invalid (prevent double-uninstall)
    other.mBuffered = false;
    other.mInstalledDriver = false;
    other.mHasPeek = false;
    other.mPeekByte = 0;
    other.mRxCacheRead = 0;
    other.mRxCacheCount = 0;
    other.mTxState.setStalled(false);
}

UsbSerialJtagEsp32& UsbSerialJtagEsp32::operator=(UsbSerialJtagEsp32&& other) FL_NO_EXCEPT {
    if (this != &other) {
#ifdef FL_HAS_USB_SERIAL_JTAG
        // Uninstall our current driver if we own it
        if (mInstalledDriver) {
            usb_serial_jtag_driver_uninstall();
        }
#endif

        // Take ownership of other's driver
        mConfig = other.mConfig;
        mBuffered = other.mBuffered;
        mInstalledDriver = other.mInstalledDriver;
        mHasPeek = other.mHasPeek;
        mPeekByte = other.mPeekByte;
        mInitOutcome = other.mInitOutcome;
        mInitError = other.mInitError;
        mRxCacheRead = other.mRxCacheRead;
        mRxCacheCount = other.mRxCacheCount;
        mTxState = other.mTxState;
        mLegacyStallMs.store(other.mLegacyStallMs.load());
        for (size_t i = 0; i < kRxCacheSize; ++i) {
            mRxCache[i] = other.mRxCache[i];
        }

        // Mark other as invalid
        other.mBuffered = false;
        other.mInstalledDriver = false;
        other.mHasPeek = false;
        other.mPeekByte = 0;
        other.mRxCacheRead = 0;
        other.mRxCacheCount = 0;
        other.mTxState.setStalled(false);
    }
    return *this;
}

bool UsbSerialJtagEsp32::initDriver() FL_NO_EXCEPT {
    // NOTE: this runs from the UsbSerialJtagEsp32 / EspIO singleton
    // constructor — FL_PRINT would re-enter the in-progress singleton. All
    // outcome state is recorded in mInitOutcome / mInitError; EspIO surfaces
    // a single human-readable diagnostic once the normal logging sink is up.
#ifdef FL_HAS_USB_SERIAL_JTAG
    // ROBUST DRIVER DETECTION:
    // usb_serial_jtag_is_driver_installed() was added in ESP-IDF 5.4.0
    // For earlier versions, we attempt to install and handle errors
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
    // Use usb_serial_jtag_is_driver_installed() to check if driver already exists
    if (usb_serial_jtag_is_driver_installed()) {
        mBuffered = true;
        mInstalledDriver = false;  // We didn't install it, so don't uninstall it
        mInitOutcome = InitOutcome::kPreInstalled;
        return true;  // Success: driver is installed and functional
    }
#endif

    // Configure USB-Serial JTAG with buffer sizes
    usb_serial_jtag_driver_config_t usb_config = {};
    usb_config.tx_buffer_size = static_cast<u32>(mConfig.txBufferSize);
    usb_config.rx_buffer_size = static_cast<u32>(mConfig.rxBufferSize);

    esp_err_t err = usb_serial_jtag_driver_install(&usb_config);

    if (err == ESP_OK) {
        mBuffered = true;
        mInstalledDriver = true;  // We installed it, so we'll uninstall it later

        // Add small delay after driver installation (similar to UART)
        vTaskDelay(50 / portTICK_PERIOD_MS);  // 50ms delay

        // Verify installation worked (only if function is available)
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
        if (usb_serial_jtag_is_driver_installed()) {
            mInitOutcome = InitOutcome::kInstalledOk;
        } else {
            mInitOutcome = InitOutcome::kVerificationFailed;
        }
#else
        mInitOutcome = InitOutcome::kInstalledUnverified;
#endif

        return true;
    }

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
    // Installation failed - will fall back to ROM UART
    mInitOutcome = InitOutcome::kInstallFailed;
    mInitError = static_cast<i32>(err);
    return false;
#else
    // ESP-IDF < 5.4.0: If installation failed with ESP_ERR_INVALID_STATE, driver is already installed by Arduino
    if (err == ESP_ERR_INVALID_STATE) {
        mBuffered = true;
        mInstalledDriver = false;  // We didn't install it, so don't uninstall it
        mInitOutcome = InitOutcome::kPreInstalled;
        return true;
    }

    // Other errors - fall back to ROM UART
    mInitOutcome = InitOutcome::kInstallFailed;
    mInitError = static_cast<i32>(err);
    return false;
#endif

#else
    // USB-Serial JTAG not available on this chip - fall back to ROM UART
    mInitOutcome = InitOutcome::kNotAvailable;
    return false;
#endif
}

#ifdef FL_HAS_USB_SERIAL_JTAG
static inline TickType_t usjMsToTicks(u32 ms) FL_NO_EXCEPT {
    if (ms == 0) {
        return 0;
    }
    constexpr u64 kMaxTicks = static_cast<u64>(portMAX_DELAY / 2);
    const u64 period = static_cast<u64>(portTICK_PERIOD_MS > 0 ? portTICK_PERIOD_MS : 1);
    const u64 ticks = (static_cast<u64>(ms) + period - 1) / period;
    if (ticks > kMaxTicks) {
        return static_cast<TickType_t>(kMaxTicks);
    }
    return ticks > 0 ? static_cast<TickType_t>(ticks) : 1;
}

static inline u32 usjNowMs() FL_NO_EXCEPT {
    const u64 period = static_cast<u64>(portTICK_PERIOD_MS > 0 ? portTICK_PERIOD_MS : 1);
    return static_cast<u32>(static_cast<u64>(xTaskGetTickCount()) * period);
}
#endif

void UsbSerialJtagEsp32::write(const char* str) FL_NO_EXCEPT {
    if (!str)
        return;

    size_t len = 0;
    const char* p = str;
    while (*p++) len++;
    if (len == 0)
        return;

    write(reinterpret_cast<const u8*>(str), len);  // ok reinterpret cast - byte transport boundary
}

size_t UsbSerialJtagEsp32::write(const u8* buffer, size_t size) FL_NO_EXCEPT {
    if (!buffer || size == 0)
        return 0;

#ifdef FL_HAS_USB_SERIAL_JTAG
    if (mBuffered) {
        const u32 startMs = usjNowMs();
        const u32 budgetMs = mTxState.timeoutMs();
#if ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(5, 3, 0)
        // ESP-IDF < 5.3 usb_serial_jtag_write_bytes() ignores xRingbufferSend()
        // timeouts and returns `chunk` even when dropped. During a 1000 ms
        // cooldown after a detected timeout, perform non-blocking 0-tick writes
        // without clearing `stalled`; after 1000 ms, probe once with `budgetMs`.
        constexpr u32 kLegacyStallCooldownMs = 1000;
        if (mTxState.isStalled()) {
            if ((startMs - mLegacyStallMs.load()) < kLegacyStallCooldownMs) {
                size_t total = 0;
                const u8* src = buffer;
                size_t rem = size;
                while (rem > 0) {
                    const size_t chunk = rem < 512 ? rem : 512;
                    const i32 res = static_cast<i32>(
                        usb_serial_jtag_write_bytes(src, chunk, 0));
                    if (res <= 0) {
                        break;
                    }
                    const size_t n = static_cast<size_t>(res);
                    const size_t adv = n < chunk ? n : chunk;
                    src += adv;
                    rem -= adv;
                    total += adv;
                }
                return total;
            }
            mTxState.setStalled(false);
        }
        const size_t written = detail::writeUsbBounded(
            mTxState, fl::span<const u8>(buffer, size), 512, startMs, budgetMs,
            [this]() FL_NO_EXCEPT { return isConnected(); },
            []() FL_NO_EXCEPT { return usjNowMs(); },
            [this](const u8* src, size_t chunk, u32 waitMs) FL_NO_EXCEPT -> i32 {
                const u32 callStart = usjNowMs();
                const i32 res = static_cast<i32>(
                    usb_serial_jtag_write_bytes(src, chunk, usjMsToTicks(waitMs)));
                if (waitMs > 0 && res > 0 && (usjNowMs() - callStart) >= waitMs) {
                    mLegacyStallMs.store(usjNowMs());
                    return 0;
                }
                return res;
            });
        return written;
#else
        return detail::writeUsbBounded(
            mTxState, fl::span<const u8>(buffer, size), 512, startMs, budgetMs,
            [this]() FL_NO_EXCEPT { return isConnected(); },
            []() FL_NO_EXCEPT { return usjNowMs(); },
            [](const u8* src, size_t chunk, u32 waitMs) FL_NO_EXCEPT -> i32 {
                return static_cast<i32>(
                    usb_serial_jtag_write_bytes(src, chunk, usjMsToTicks(waitMs)));
            });
#endif
    }
#endif

    // Fallback to ROM UART (byte-by-byte)
    for (size_t i = 0; i < size; i++) {
        esp_rom_output_tx_one_char(static_cast<char>(buffer[i]));
    }
    return size;
}

void UsbSerialJtagEsp32::writeln(const char* str) FL_NO_EXCEPT {
    if (!str)
        return;

    write(str);
    if (mBuffered && mTxState.isStalled()) {
        return;
    }
    const u8 nl = '\n';
    write(&nl, 1);
}

int UsbSerialJtagEsp32::available() FL_NO_EXCEPT {
#ifdef FL_HAS_USB_SERIAL_JTAG
    if (!mBuffered) {
        return 0;  // Driver not installed, no data available
    }

    fillRxCache();
    return static_cast<int>(mRxCacheCount + (mHasPeek ? 1 : 0));
#else
    return 0;
#endif
}

int UsbSerialJtagEsp32::read() FL_NO_EXCEPT {
#ifdef FL_HAS_USB_SERIAL_JTAG
    if (!mBuffered) {
        return -1;  // Driver not installed, cannot read
    }

    if (mHasPeek) {
        mHasPeek = false;
        return static_cast<int>(mPeekByte);
    }

    if (mRxCacheCount > 0) {
        u8 c = mRxCache[mRxCacheRead];
        mRxCacheRead = (mRxCacheRead + 1) % kRxCacheSize;
        mRxCacheCount--;
        return static_cast<int>(c);
    }

    u8 c = 0;
    int len = usb_serial_jtag_read_bytes(&c, 1, 0);  // timeout=0 (non-blocking)

    if (len == 1) {
        return static_cast<int>(c);  // Success: return byte as unsigned
    } else {
        return -1;  // No data available or error
    }
#else
    return -1;
#endif
}

void UsbSerialJtagEsp32::fillRxCache() FL_NO_EXCEPT {
#ifdef FL_HAS_USB_SERIAL_JTAG
    if (!mBuffered) {
        return;
    }

    while (mRxCacheCount < kRxCacheSize) {
        size_t write_idx = (mRxCacheRead + mRxCacheCount) % kRxCacheSize;
        size_t contiguous = kRxCacheSize - write_idx;
        size_t free_count = kRxCacheSize - mRxCacheCount;
        if (contiguous > free_count) {
            contiguous = free_count;
        }

        int len = usb_serial_jtag_read_bytes(
            &mRxCache[write_idx],
            static_cast<u32>(contiguous),
            0);
        if (len <= 0) {
            return;
        }

        mRxCacheCount += static_cast<size_t>(len);
        if (static_cast<size_t>(len) < contiguous) {
            return;
        }
    }
#endif
}

bool UsbSerialJtagEsp32::flush(u32 timeoutMs) FL_NO_EXCEPT {
#ifdef FL_HAS_USB_SERIAL_JTAG
    if (!mBuffered) {
        return false;
    }
    if (!isConnected()) {
        mTxState.setStalled(false);
        return false;
    }
    if (mTxState.isStalled()) {
        return false;
    }

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0)
    // Wait for TX buffer to empty (all data transmitted)
    const TickType_t timeout_ticks = usjMsToTicks(timeoutMs);
    const esp_err_t err = usb_serial_jtag_wait_tx_done(timeout_ticks);
    if (err != ESP_OK) {
        if (!isConnected()) {
            mTxState.setStalled(false);
        } else if (err == ESP_ERR_TIMEOUT && timeoutMs > 0) {
            mTxState.setStalled(true);
        }
        return false;
    }
    return true;
#else
    // ESP-IDF < 5.4.0: usb_serial_jtag_wait_tx_done() not available
    (void)timeoutMs;
    vTaskDelay(usjMsToTicks(10));
    return true;
#endif
#else
    (void)timeoutMs;
    return false;
#endif
}

bool UsbSerialJtagEsp32::isConnected() const FL_NO_EXCEPT {
#ifdef FL_HAS_USB_SERIAL_JTAG
    if (!mBuffered) {
        return false;  // Driver not installed, cannot check connection
    }

#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 0)
    return usb_serial_jtag_is_connected();
#else
    return true;  // Fallback for older IDF versions
#endif
#else
    return false;
#endif
}

} // namespace fl

#endif // FL_IS_ESP32
