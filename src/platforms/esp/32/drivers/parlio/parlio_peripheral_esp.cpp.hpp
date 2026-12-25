// IWYU pragma: private

/// @file parlio_peripheral_esp.cpp
/// @brief Real ESP32 PARLIO peripheral implementation
///
/// Thin wrapper around ESP-IDF PARLIO TX driver APIs. This implementation
/// contains ZERO business logic - all methods delegate directly to ESP-IDF.

#include "platforms/is_platform.h"
#ifdef FL_IS_ESP32

#include "platforms/esp/32/feature_flags/enabled.h"

#if FASTLED_ESP32_HAS_PARLIO

#include "platforms/esp/32/drivers/parlio/parlio_peripheral_esp.h"
#include "fl/log/log.h"
#include "fl/task/executor.h"
#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/stl/sstream.h"
#include "fl/stl/charconv.h"  // For fl::to_hex
#include "fl/stl/limits.h"

// Include ESP-IDF headers ONLY in .cpp file
FL_EXTERN_C_BEGIN
// IWYU pragma: begin_keep
#include "driver/gpio.h"
#include "driver/gptimer.h"
// IWYU pragma: end_keep
// IWYU pragma: begin_keep
#include "driver/parlio_tx.h"
// IWYU pragma: end_keep
#include "esp_cache.h"      // For esp_cache_msync (DMA cache coherency)
#include "esp_heap_caps.h"
#include "esp_timer.h"      // For esp_timer_get_time()
#include "soc/gpio_reg.h"  // IWYU pragma: keep
#include "soc/soc.h"  // IWYU pragma: keep
// IWYU pragma: begin_keep
#include "freertos/FreeRTOS.h"
// IWYU pragma: end_keep
// IWYU pragma: begin_keep
#include "freertos/task.h"
// IWYU pragma: end_keep
FL_EXTERN_C_END

#include "platforms/memory_barrier.h"  // For FL_MEMORY_BARRIER
#include "fl/stl/noexcept.h"

#ifndef CONFIG_PARLIO_TX_ISR_HANDLER_IN_IRAM
#warning \
    "PARLIO: CONFIG_PARLIO_TX_ISR_HANDLER_IN_IRAM is not defined! Add 'build_flags = -DCONFIG_PARLIO_TX_ISR_HANDLER_IN_IRAM=1' to platformio.ini or your build system"
#endif

namespace fl {
namespace detail {

//=============================================================================
// Implementation Class (internal)
//=============================================================================

/// @brief Internal implementation of ParlioPeripheralESP
///
/// This class contains all ESP-IDF-specific implementation details.
class ParlioPeripheralESPImpl : public ParlioPeripheralESP {
public:
    ParlioPeripheralESPImpl() FL_NO_EXCEPT;
    ~ParlioPeripheralESPImpl() override;

    // IParlioPeripheral Interface Implementation
    bool initialize(const ParlioPeripheralConfig& config) FL_NO_EXCEPT override;
    bool deinitialize() FL_NO_EXCEPT override;
    bool enable() FL_NO_EXCEPT override;
    bool disable() FL_NO_EXCEPT override;
    bool isInitialized() const FL_NO_EXCEPT override;
    bool ownsPins() const FL_NO_EXCEPT override;
    bool transmit(const u8* buffer, size_t bit_count, u16 idle_value) FL_NO_EXCEPT override;
    bool waitAllDone(u32 timeout_ms) FL_NO_EXCEPT override;
    bool registerTxDoneCallback(void* callback, void* user_ctx) FL_NO_EXCEPT override;
    bool setRefillCallback(void (*callback)(void*), void* user_ctx) FL_NO_EXCEPT override;
    void requestRefill() FL_NO_EXCEPT override;
    u8* allocateDmaBuffer(size_t size) FL_NO_EXCEPT override;
    void freeDmaBuffer(u8* buffer) FL_NO_EXCEPT override;
    void delay(u32 ms) FL_NO_EXCEPT override;
    void delayMicroseconds(u32 us) FL_NO_EXCEPT override;
    u32 millis() FL_NO_EXCEPT override;
    u64 getMicroseconds() FL_NO_EXCEPT override;
    void freeDmaBuffer(void* ptr) FL_NO_EXCEPT override;

private:
    bool deleteTxUnitKeepingPinsDriven() FL_NO_EXCEPT;

    ::parlio_tx_unit_handle_t mTxUnit;  ///< ESP-IDF TX unit handle
    bool mEnabled;                       ///< Track enable state (for cleanup)
    esp_timer_handle_t mRefillTimer;     ///< Runs the refill callback; made on first use
    bool mPreferPsram;                   ///< Prefer PSRAM for DMA buffers
    static u32 padState(int pin) FL_NO_EXCEPT;

    int mDataPins[16];                   ///< Data GPIOs of mTxUnit (-1 = unused)
    u32 mPadStates[16] = {};             ///< padState() of each after initialize()
};

//=============================================================================
// Singleton Instance
//=============================================================================

ParlioPeripheralESP& ParlioPeripheralESP::instance() FL_NO_EXCEPT {
    return Singleton<ParlioPeripheralESPImpl>::instance();
}

//=============================================================================
// Destructor (base class)
//=============================================================================

ParlioPeripheralESP::~ParlioPeripheralESP() {
    // Empty - implementation in ParlioPeripheralESPImpl
}

//=============================================================================
// Constructor / Destructor (implementation)
//=============================================================================

ParlioPeripheralESPImpl::ParlioPeripheralESPImpl() FL_NO_EXCEPT
    : mTxUnit(nullptr),
      mEnabled(false),
      mRefillTimer(nullptr),
      mPreferPsram(true) {
    for (int& pin : mDataPins) {
        pin = -1;
    }
}

ParlioPeripheralESPImpl::~ParlioPeripheralESPImpl() {
    if (mRefillTimer != nullptr) {
        esp_timer_stop(mRefillTimer);
        esp_timer_delete(mRefillTimer);
    }

    // Clean up TX unit if initialized
    if (mTxUnit != nullptr) {
        // Wait for any pending transmissions (with timeout)
        esp_err_t err = parlio_tx_unit_wait_all_done(mTxUnit, 1000);
        if (err != ESP_OK) {
            FL_LOG_PARLIO("ParlioPeripheralESP: Wait timeout during cleanup: " << err);
        }

        // Disable TX unit if enabled
        if (mEnabled) {
            err = parlio_tx_unit_disable(mTxUnit);
            if (err != ESP_OK) {
                FL_LOG_PARLIO("ParlioPeripheralESP: Failed to disable TX unit: " << err);
            }
            mEnabled = false;
        }

        if (!deleteTxUnitKeepingPinsDriven()) {
            mTxUnit = nullptr;
        }
    }
}

//=============================================================================
// Lifecycle Methods
//=============================================================================

bool ParlioPeripheralESPImpl::initialize(const ParlioPeripheralConfig& config) FL_NO_EXCEPT {
    FL_LOG_PARLIO("PARLIO_PERIPH: initialize() called - data_width=" << config.data_width << " clock=" << config.clock_freq_hz);

    // ⚠️ ESP32-C6 KNOWN HARDWARE LIMITATION:
    // The ESP32-C6 PARLIO peripheral has an undocumented hardware timing issue causing
    // ~30% single-bit corruption rate during LED transmission. This is NOT a software bug.
    // Investigation (2025-01): MSB packing verified correct, software reviewed clean,
    // scale-independent failure pattern indicates silicon-level timing glitch.
    // Recommendation: Use RMT driver for >95% reliability requirements on ESP32-C6.
    // See: src/platforms/esp/32/drivers/parlio/README.md (ESP32-C6 Hardware Reliability Issue)

    // Store PSRAM preference (respects config on all platforms)
    mPreferPsram = config.prefer_psram;

    // If already initialized, clean up first so re-initialization can succeed.
    // This prevents the "Already initialized" retry loop when a previous init
    // partially succeeded (TX unit created) but a later step (e.g., ring buffer
    // allocation) failed and the caller is retrying.
    if (mTxUnit != nullptr) {
        FL_LOG_PARLIO("ParlioPeripheralESP: Already initialized, deinitializing for re-init");
        deinitialize();
    }

    // Configure PARLIO TX unit (maps directly to ESP-IDF structure)
    parlio_tx_unit_config_t esp_config = {};
    esp_config.clk_src = PARLIO_CLK_SRC_DEFAULT;
    esp_config.clk_in_gpio_num = static_cast<gpio_num_t>(-1);
    esp_config.output_clk_freq_hz = config.clock_freq_hz;
    esp_config.data_width = config.data_width;
    esp_config.trans_queue_depth = config.queue_depth;
    esp_config.max_transfer_size = config.max_transfer_size;
    esp_config.bit_pack_order = (config.packing == fl::detail::ParlioBitPackOrder::FL_PARLIO_LSB)
        ? PARLIO_BIT_PACK_ORDER_LSB
        : PARLIO_BIT_PACK_ORDER_MSB;
    esp_config.sample_edge = PARLIO_SAMPLE_EDGE_POS;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 3, 2)
    // Older PARLIO drivers select the DMA burst internally.
    esp_config.dma_burst_size = 64;  // Match ESP32-P4 cache line size (64 bytes)
#endif

    // Assign GPIO pins
    FL_LOG_PARLIO("PARLIO_PERIPH: GPIO pins:");
    for (size_t i = 0; i < 16; i++) {
        esp_config.data_gpio_nums[i] = static_cast<gpio_num_t>(config.gpio_pins[i]);
        if (config.gpio_pins[i] >= 0) {
            FL_LOG_PARLIO("  [" << i << "] = GPIO " << config.gpio_pins[i]);
        }
    }

    // No external clock or valid signal
    esp_config.clk_out_gpio_num = static_cast<gpio_num_t>(-1);
    esp_config.valid_gpio_num = static_cast<gpio_num_t>(-1);

    // Log heap availability before allocation attempts (visible with FL_LOG_PARLIO_ENABLED)
    FL_LOG_PARLIO("PARLIO_PERIPH: DMA heap - free: " << heap_caps_get_free_size(MALLOC_CAP_DMA) << ", largest block: " << heap_caps_get_largest_free_block(MALLOC_CAP_DMA));
    FL_LOG_PARLIO("PARLIO_PERIPH: PSRAM heap - free: " << heap_caps_get_free_size(MALLOC_CAP_SPIRAM) << ", largest block: " << heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM));

    // Create TX unit (delegate to ESP-IDF)
    FL_LOG_PARLIO("PARLIO_PERIPH: Calling parlio_new_tx_unit()");
    esp_err_t err = parlio_new_tx_unit(&esp_config, &mTxUnit);
    if (err != ESP_OK) {
        FL_WARN("ParlioPeripheralESP: parlio_new_tx_unit() failed: " << esp_err_to_name(err) << " (" << err << ") data_width=" << config.data_width);
        mTxUnit = nullptr;
        return false;
    }
    FL_LOG_PARLIO("PARLIO_PERIPH: parlio_new_tx_unit() SUCCESS - handle=" << ((void*)mTxUnit));
    for (size_t i = 0; i < 16; i++) {
        mDataPins[i] = (i < config.data_width) ? config.gpio_pins[i] : -1;
        mPadStates[i] = mDataPins[i] >= 0 ? padState(mDataPins[i]) : 0;
    }

    FL_LOG_PARLIO("PARLIO: Initialized (data_width=" << config.data_width << ", clock=" << config.clock_freq_hz << " Hz)");

    return true;
}

bool ParlioPeripheralESPImpl::deinitialize() FL_NO_EXCEPT {
    if (mTxUnit == nullptr) {
        return true; // Already deinitialized
    }

    // Disable TX unit if enabled
    if (mEnabled) {
        esp_err_t err = parlio_tx_unit_disable(mTxUnit);
        if (err != ESP_OK) {
            FL_WARN("ParlioPeripheralESP: Failed to disable TX unit during deinitialize: " << esp_err_to_name(err) << " (" << err << ")");
        }
        mEnabled = false;
    }

    return deleteTxUnitKeepingPinsDriven();
}

// parlio_del_tx_unit() calls gpio_output_disable() on every data pin and only
// then tears the unit down (ISR, DMA, group), which takes ~350 us on an
// ESP32-P4. The engine deletes and recreates the TX unit on every frame -- that
// is what routes a pad another driver borrowed back to PARLIO -- so every
// frame began with the data line floating for that long. A WS2812 DIN reads
// whatever its pad pull makes of it; on the P4 loopback bench (RX pad pulled
// up) RMT RX saw a rising edge, then >100 us of HIGH, hit its idle threshold
// and ended before the frame started, so PARLIO looked like it emitted nothing
// (FastLED#4669). Latch each pad across the delete so it keeps driving the
// idle level, re-drive it low as a plain GPIO, then release the latch.
// parlio_new_tx_unit() routes the pad back to PARLIO.
//
// parlio_del_tx_unit() also turns off the output of GPIO 0, whoever uses it:
// ESP-IDF (5.5 and 6.0 checked) leaves the pin numbers of the unused clock and
// valid signals at 0 and takes them for GPIO 0. A strip there that waits for
// its group then floated for about 1 ms before its data. Put GPIO 0 back.
bool ParlioPeripheralESPImpl::deleteTxUnitKeepingPinsDriven() FL_NO_EXCEPT {
    bool restore_gpio0 = (REG_READ(GPIO_ENABLE_REG) & 1) != 0;
    const u32 gpio0_signal = REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG);
    for (int pin : mDataPins) {
        if (pin >= 0) {
            gpio_hold_en(static_cast<gpio_num_t>(pin));
        }
        if (pin == 0) {
            restore_gpio0 = false; // handled with the data pins
        }
    }
    if (restore_gpio0) {
        gpio_hold_en(GPIO_NUM_0);
    }

    const esp_err_t err = parlio_del_tx_unit(mTxUnit);

    if (restore_gpio0) {
        REG_WRITE(GPIO_FUNC0_OUT_SEL_CFG_REG, gpio0_signal);
        REG_WRITE(GPIO_ENABLE_W1TS_REG, 1);
        gpio_hold_dis(GPIO_NUM_0);
    }

    for (int& pin : mDataPins) {
        if (pin < 0) {
            continue;
        }
        const gpio_num_t gpio = static_cast<gpio_num_t>(pin);
        if (err == ESP_OK) {
            gpio_set_level(gpio, 0);
            gpio_set_direction(gpio, GPIO_MODE_OUTPUT);
        }
        gpio_hold_dis(gpio);
    }

    if (err != ESP_OK) {
        FL_WARN("ParlioPeripheralESP: Failed to delete TX unit: " << esp_err_to_name(err) << " (" << err << ")");
        return false;
    }
    mTxUnit = nullptr;
    for (int& pin : mDataPins) {
        pin = -1;
    }
    return true;
}

bool ParlioPeripheralESPImpl::enable() FL_NO_EXCEPT {
    FL_LOG_PARLIO("PARLIO_PERIPH: enable() called");
    if (mTxUnit == nullptr) {
        FL_LOG_PARLIO("PARLIO_PERIPH: FAILED enable - not initialized");
        FL_WARN("ParlioPeripheralESP: Cannot enable - not initialized");
        return false;
    }

    // Delegate to ESP-IDF
    FL_LOG_PARLIO("PARLIO_PERIPH: Calling parlio_tx_unit_enable()");
    esp_err_t err = parlio_tx_unit_enable(mTxUnit);
    if (err != ESP_OK) {
        FL_WARN("ParlioPeripheralESP: Failed to enable TX unit: " << esp_err_to_name(err) << " (" << err << ")");
        return false;
    }

    mEnabled = true;
    FL_LOG_PARLIO("PARLIO_PERIPH: enable() SUCCESS");
    return true;
}

bool ParlioPeripheralESPImpl::disable() FL_NO_EXCEPT {
    if (mTxUnit == nullptr) {
        FL_WARN("ParlioPeripheralESP: Cannot disable - not initialized");
        return false;
    }

    // Delegate to ESP-IDF
    esp_err_t err = parlio_tx_unit_disable(mTxUnit);
    if (err != ESP_OK) {
        FL_LOG_PARLIO("ParlioPeripheralESP: Failed to disable TX unit: " << err);
        return false;
    }

    mEnabled = false;
    return true;
}

// GPIO matrix signal of the pad, and in bit 31 whether its output is on.
u32 ParlioPeripheralESPImpl::padState(int pin) FL_NO_EXCEPT {
    const u32 n = static_cast<u32>(pin);
    u32 enabled = 0;
    if (n < 32) {
        enabled = (REG_READ(GPIO_ENABLE_REG) >> n) & 1;
    } else {
#ifdef GPIO_ENABLE1_REG
        enabled = (REG_READ(GPIO_ENABLE1_REG) >> (n - 32)) & 1;
#endif
    }
    return (REG_READ(GPIO_FUNC0_OUT_SEL_CFG_REG + 4 * n) & GPIO_FUNC0_OUT_SEL) | (enabled << 31);
}

bool ParlioPeripheralESPImpl::ownsPins() const FL_NO_EXCEPT {
    for (size_t i = 0; i < 16; i++) {
        if (mDataPins[i] >= 0 && padState(mDataPins[i]) != mPadStates[i]) {
            return false;
        }
    }
    return true;
}

bool ParlioPeripheralESPImpl::isInitialized() const FL_NO_EXCEPT {
    // Real hardware: initialized if TX unit handle is valid
    return mTxUnit != nullptr;
}

//=============================================================================
// Transmission Methods
//=============================================================================

bool FL_IRAM ParlioPeripheralESPImpl::transmit(const u8* buffer, size_t bit_count, u16 idle_value) FL_NO_EXCEPT {
    // ⚠️  ISR CONTEXT - NO LOGGING ALLOWED ⚠️
    // With FL_PARLIO_EAGER_QUEUE=0, txDoneCallback() calls this.
    if (mTxUnit == nullptr) {
        return false;
    }

    if (buffer == nullptr) {
        return false;
    }

    // Memory barrier: Ensure all preceding writes complete before DMA submission
    FL_MEMORY_BARRIER;

    // Cache sync: Handled internally by ESP-IDF parlio_tx_unit_transmit()
    // which calls esp_cache_msync(C2M) for cacheable addresses.
    // No manual cache sync needed here.

    // Memory barrier: Ensure writes complete before DMA submission
    FL_MEMORY_BARRIER;

    // Prepare transmission payload
    parlio_transmit_config_t payload = {};
    payload.idle_value = idle_value;
    payload.flags.queue_nonblocking = 1;  // ISR-safe: don't block if queue full

    // Delegate to ESP-IDF (ISR-safe call)
    esp_err_t err = parlio_tx_unit_transmit(mTxUnit, buffer, bit_count, &payload);
    if (err != ESP_OK) {
        // Don't log in potential ISR context - return error silently
        return false;
    }

    return true;
}

bool ParlioPeripheralESPImpl::waitAllDone(u32 timeout_ms) FL_NO_EXCEPT {
    if (mTxUnit == nullptr) {
        FL_WARN("ParlioPeripheralESP: Cannot wait - not initialized");
        return false;
    }

    // ESP-IDF converts milliseconds to ticks internally. Zero polls the queue.
    constexpr i32 max_timeout_ms = (fl::numeric_limits<i32>::max)();
    const i32 sdk_timeout_ms = timeout_ms > static_cast<u32>(max_timeout_ms)
        ? max_timeout_ms
        : static_cast<i32>(timeout_ms);
    esp_err_t err = parlio_tx_unit_wait_all_done(mTxUnit, sdk_timeout_ms);

    // ESP_OK means all done, ESP_ERR_TIMEOUT means still busy (not an error)
    return (err == ESP_OK);
}

//=============================================================================
// ISR Callback Registration
//=============================================================================

/// Stands in for a callback in flash, see registerTxDoneCallback().
static bool flashCallbackProbe(parlio_tx_unit_handle_t, const parlio_tx_done_event_data_t*, void*) FL_NO_EXCEPT {
    return false;
}

bool ParlioPeripheralESPImpl::registerTxDoneCallback(void* callback, void* user_ctx) FL_NO_EXCEPT {
    FL_LOG_PARLIO("PARLIO_PERIPH: registerTxDoneCallback() called");
    if (mTxUnit == nullptr) {
        FL_LOG_PARLIO("PARLIO_PERIPH: FAILED register callback - not initialized");
        FL_WARN("ParlioPeripheralESP: Cannot register callback - not initialized");
        return false;
    }

    // Setup callback structure
    parlio_tx_event_callbacks_t callbacks = {};

    // Delegate to ESP-IDF
    FL_LOG_PARLIO("PARLIO_PERIPH: Calling parlio_tx_unit_register_event_callbacks()");
    // An IDF built with CONFIG_PARLIO_TX_ISR_CACHE_SAFE also runs the callback
    // while the flash cache is off. Ours is in RAM but calls code in flash and
    // would crash. Such an IDF refuses callbacks in flash, so offer one first.
    // The macro cannot tell: our board flags define it without such an IDF.
    callbacks.on_trans_done = flashCallbackProbe;
    esp_err_t err = parlio_tx_unit_register_event_callbacks(mTxUnit, &callbacks, user_ctx);
    if (err == ESP_OK) {
        callbacks.on_trans_done = reinterpret_cast<parlio_tx_done_callback_t>(callback); // ok reinterpret cast
        err = parlio_tx_unit_register_event_callbacks(mTxUnit, &callbacks, user_ctx);
    }
    if (err != ESP_OK) {
        FL_WARN("ParlioPeripheralESP: Failed to register callbacks: " << esp_err_to_name(err) << " (" << err << ")");
        return false;
    }

    FL_LOG_PARLIO("PARLIO_PERIPH: registerTxDoneCallback() SUCCESS");
    return true;
}

bool ParlioPeripheralESPImpl::setRefillCallback(void (*callback)(void*), void* user_ctx) FL_NO_EXCEPT {
    if (mRefillTimer != nullptr) {
        return true; // the engine is a singleton: same callback every time
    }
    esp_timer_create_args_t args = {};
    args.callback = callback;
    args.arg = user_ctx;
    args.dispatch_method = ESP_TIMER_TASK;
    args.name = "parlio_refill";
    const esp_err_t err = esp_timer_create(&args, &mRefillTimer);
    if (err != ESP_OK) {
        FL_WARN("ParlioPeripheralESP: esp_timer_create() failed: " << esp_err_to_name(err));
        mRefillTimer = nullptr;
        return false;
    }
    return true;
}

void IRAM_ATTR ParlioPeripheralESPImpl::requestRefill() FL_NO_EXCEPT {
    // In RAM only to save time, see ParlioEngine::txDoneCallback().
    // Fails harmlessly if the timer is armed: that run has yet to start.
    esp_timer_start_once(mRefillTimer, 0);
}

//=============================================================================
// DMA Memory Management
//=============================================================================

u8* ParlioPeripheralESPImpl::allocateDmaBuffer(size_t size) FL_NO_EXCEPT {
    // Round up to 64-byte multiple for cache line alignment
    size_t aligned_size = ((size + 63) / 64) * 64;

    u8* buffer = nullptr;

    // Try PSRAM first if enabled (follows I2S LCD CAM and MoonBase pattern)
    // PSRAM provides much larger memory pool (~8MB on ESP32-P4) vs internal SRAM (~512KB)
    // Use calloc (zero-initialized) for deterministic behavior
    // Note: ESP-IDF parlio_tx_unit_transmit() handles cache sync internally
    // via esp_cache_msync(C2M) for cacheable addresses (PSRAM on ESP32-P4).
    if (mPreferPsram) {
#if defined(CONFIG_IDF_TARGET_ESP32P4)
        // ESP32-P4 PSRAM does not carry MALLOC_CAP_DMA in ESP-IDF 5.5+; PARLIO
        // AXI-DMA streams directly from 64-byte cache-aligned PSRAM with msync.
        constexpr u32 psram_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_CACHE_ALIGNED | MALLOC_CAP_8BIT;
#elif defined(MALLOC_CAP_CACHE_ALIGNED)
        constexpr u32 psram_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_CACHE_ALIGNED | MALLOC_CAP_8BIT;
#else
        // IDF 5.1 has no cache alignment capability. The aligned allocator
        // below still enforces 64-byte alignment and the DMA requirement.
        constexpr u32 psram_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA | MALLOC_CAP_8BIT;
#endif
        buffer = static_cast<u8*>(
            heap_caps_aligned_calloc(64, aligned_size, 1, psram_caps)
        );
    }

    // Fallback to internal DMA memory
    if (buffer == nullptr) {
        buffer = static_cast<u8*>(
            heap_caps_aligned_calloc(64, aligned_size, 1,
                MALLOC_CAP_DMA | MALLOC_CAP_8BIT)
        );
    }

    if (buffer == nullptr) {
        FL_WARN("ParlioPeripheralESP: Failed to allocate DMA buffer (" << aligned_size << " bytes)");
        // Detailed heap stats visible with FL_LOG_PARLIO_ENABLED
        FL_LOG_PARLIO("  DMA heap: " << heap_caps_get_free_size(MALLOC_CAP_DMA) << " free, " << heap_caps_get_largest_free_block(MALLOC_CAP_DMA) << " largest block");
        if (mPreferPsram) {
            FL_LOG_PARLIO("  PSRAM heap: " << heap_caps_get_free_size(MALLOC_CAP_SPIRAM) << " free, " << heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM) << " largest block");
        }
    }

    return buffer;
}

void ParlioPeripheralESPImpl::freeDmaBuffer(u8* buffer) FL_NO_EXCEPT {
    if (buffer != nullptr) {
        heap_caps_free(buffer);
    }
}

void ParlioPeripheralESPImpl::delay(u32 ms) FL_NO_EXCEPT {
    // Map to FreeRTOS vTaskDelay
    // pdMS_TO_TICKS converts milliseconds to RTOS ticks
    vTaskDelay(pdMS_TO_TICKS(ms));
}

void ParlioPeripheralESPImpl::delayMicroseconds(u32 us) FL_NO_EXCEPT {
    task::yield_system(us);
}

u32 ParlioPeripheralESPImpl::millis() FL_NO_EXCEPT {
    return static_cast<u32>(esp_timer_get_time() / 1000);
}

u64 FL_IRAM ParlioPeripheralESPImpl::getMicroseconds() FL_NO_EXCEPT {
    return esp_timer_get_time();
}

void ParlioPeripheralESPImpl::freeDmaBuffer(void* ptr) FL_NO_EXCEPT {
    if (ptr) {
        heap_caps_free(ptr);
    }
}

} // namespace detail
} // namespace fl

#endif // FASTLED_ESP32_HAS_PARLIO
#endif // FL_IS_ESP32
