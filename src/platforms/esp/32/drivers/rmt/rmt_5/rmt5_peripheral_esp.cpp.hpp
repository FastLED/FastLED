// IWYU pragma: private

/// @file rmt5_peripheral_esp.cpp
/// @brief Real ESP32 RMT5 peripheral implementation
///
/// Thin wrapper around ESP-IDF RMT5 driver APIs. This implementation
/// contains ZERO business logic - all methods delegate directly to ESP-IDF.

#include "platforms/is_platform.h"
#ifdef FL_IS_ESP32

#include "platforms/esp/32/feature_flags/enabled.h"
#include "platforms/esp/esp_version.h"

#if FASTLED_RMT5

#include "platforms/esp/32/drivers/rmt/rmt_5/rmt5_peripheral_esp.h"
#include "platforms/memory_barrier.h"
#include "fl/chipsets/led_timing.h"
#include "fl/system/delay.h"
#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/stl/bit_cast.h"
#include "fl/stl/array.h"
#include "fl/stl/atomic.h"
#include "fl/stl/has_include.h"
#include "fl/stl/limits.h"

// Include ESP-IDF headers ONLY in .cpp file
FL_EXTERN_C_BEGIN
// IWYU pragma: begin_keep
#include "driver/gpio.h"
// IWYU pragma: end_keep
// IWYU pragma: begin_keep
#include "driver/rmt_tx.h"
// IWYU pragma: end_keep
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_rom_gpio.h"  // For esp_rom_gpio_connect_out_signal
#if !defined(CONFIG_FREERTOS_UNICORE)
#if !defined(FL_RMT5_HAS_NONBLOCKING_IPC)
#if FL_HAS_INCLUDE("esp_private/esp_ipc.h")
#define FL_RMT5_HAS_NONBLOCKING_IPC 1
#else
#define FL_RMT5_HAS_NONBLOCKING_IPC 0
#endif
#endif
#if FL_RMT5_HAS_NONBLOCKING_IPC
#include "esp_private/esp_ipc.h"  // IWYU pragma: keep
#endif
#include "esp_timer.h"
// IWYU pragma: begin_keep
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
// IWYU pragma: end_keep
#endif
// IWYU pragma: begin_keep
#include "soc/gpio_sig_map.h"  // For RMT_SIG_OUT0_IDX etc.
// IWYU pragma: end_keep
#include "soc/soc_caps.h"  // IWYU pragma: keep
#include "soc/gpio_reg.h" // IWYU pragma: keep
#include "soc/gpio_periph.h" // IWYU pragma: keep
#include "soc/io_mux_reg.h" // IWYU pragma: keep
#if defined(FL_IS_ESP_32S31) || defined(FL_IS_ESP_32C5)
#include "soc/io_mux_struct.h" // IWYU pragma: keep
#endif
FL_EXTERN_C_END

// Latch a pad at its present level, or release it. These run from ROM, so they
// cost no flash; driver/gpio.h's gpio_hold_en() and gpio_hold_dis() do.
// IWYU pragma: begin_keep
#if defined(CONFIG_IDF_TARGET_ESP32)
#include "esp32/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32S2)
#include "esp32s2/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32S3)
#include "esp32s3/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32C3)
#include "esp32c3/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32C5)
#include "esp32c5/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32C6)
#include "esp32c6/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32H2)
#include "esp32h2/rom/gpio.h"
#elif defined(CONFIG_IDF_TARGET_ESP32P4)
#include "esp32p4/rom/gpio.h"
#else
#define rom_gpio_pad_hold(pin) gpio_hold_en(static_cast<gpio_num_t>(pin))
#define rom_gpio_pad_unhold(pin) gpio_hold_dis(static_cast<gpio_num_t>(pin))
#endif
// IWYU pragma: end_keep
#if !ESP_IDF_VERSION_6_OR_HIGHER && !defined(rom_gpio_pad_hold)
#define rom_gpio_pad_hold gpio_pad_hold
#define rom_gpio_pad_unhold gpio_pad_unhold
#endif

// IDF 6 moved the RMT instance/channel counts from SoC caps to the HAL.
#if !defined(SOC_RMT_TX_CANDIDATES_PER_GROUP)
#include "hal/rmt_ll.h"  // IWYU pragma: keep
#endif

// ESP-IDF 5.2+ compatibility: ESP_CACHE_MSYNC_FLAG_DIR_C2M.
// Centralized so every driver gets the same shim regardless of unity-build
// include order. See FastLED #2619 for the lcd_spi / rmt5 ordering bug that
// motivated extracting this.
#include "platforms/esp/esp_cache_compat.h"

// FL_MEMORY_BARRIER for ISR synchronization
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace detail {

#if FL_HAS_WARN
namespace {

FL_NO_INLINE FL_COLD void emitRmt5EncoderCreateFailure(
    const char* encoder_kind, esp_err_t error) FL_NO_EXCEPT {
    FL_WARN("[RMT5_ENCODER] Failed to create " << encoder_kind << " encoder: " << esp_err_to_name(error));
}

FL_NO_INLINE FL_COLD void emitRmt5TransmitNullParam() FL_NO_EXCEPT {
    FL_WARN("Rmt5PeripheralESP: Invalid parameter (nullptr)");
}

FL_NO_INLINE FL_COLD void emitRmt5TransmitFailure(esp_err_t error) FL_NO_EXCEPT {
    FL_WARN("RMT5_PERIPH: rmt_transmit() FAILED: " << esp_err_to_name(error));
}

} // namespace
#endif

//=============================================================================
// Encoder Implementation (forward declaration)
//=============================================================================

// Forward declare the encoder implementation (defined at end of file)
struct Rmt5EncoderImpl;

#if defined(SOC_RMT_TX_CANDIDATES_PER_GROUP)
static constexpr size_t kTxCallbackSlots = SOC_RMT_GROUPS * SOC_RMT_TX_CANDIDATES_PER_GROUP;
#else
static constexpr size_t kTxCallbackSlots = RMT_LL_INST_NUM * RMT_LL_TX_CANDIDATES_PER_INST;
#endif

#if !defined(CONFIG_FREERTOS_UNICORE)
#if defined(SOC_CPU_CORES_NUM)
static constexpr size_t kMaxQuiesceCores = SOC_CPU_CORES_NUM;
#elif defined(portNUM_PROCESSORS)
static constexpr size_t kMaxQuiesceCores = portNUM_PROCESSORS;
#else
static constexpr size_t kMaxQuiesceCores = 2;
#endif
#endif

// Stable ISR user data, owned by the peripheral until the SDK releases the
// channel. A hardware-bounded slot avoids allocating on channel recreation.
struct TxCallbackContext {
    void* channel_handle = nullptr;
    Rmt5TxDoneCallback callback;
    void* user_ctx;
#if !defined(CONFIG_FREERTOS_UNICORE)
    // CPU core that owns/last ran this channel's TX-done ISR (-1 if none).
    fl::atomic_i32 isr_core{-1};
    // Monotonic counter incremented before each rmt_transmit().
    fl::atomic_u32 tx_seq{0};
    // Monotonic counter incremented after txDoneCallbackWrapper() records isr_core.
    fl::atomic_u32 cb_done_seq{0};
    // Highest tx_seq confirmed complete by both rmt_tx_wait_all_done() == ESP_OK
    // and cb_done_seq.
    fl::atomic_u32 tx_done_seq{0};
    // Per-core epoch allocated only after SDK completion for tx_done_seq.
    fl::array<fl::atomic_u32, kMaxQuiesceCores> barrier_epoch{};
    // Highest tx_done_seq confirmed by task-context execution on isr_core.
    fl::atomic_u32 quiesce_ack{0};
#endif
};

#if !defined(CONFIG_FREERTOS_UNICORE)
namespace {

struct CoreQuiesceSlot {
    fl::atomic_u32 req_epoch{0};
    fl::atomic_u32 ack_epoch{0};
#if !FL_RMT5_HAS_NONBLOCKING_IPC
    fl::atomic_int init_state{0};  // 0 = uninit, 1 = creating, 2 = ready
    TaskHandle_t task = nullptr;
#if defined(configSUPPORT_STATIC_ALLOCATION) && configSUPPORT_STATIC_ALLOCATION
    StaticTask_t tcb{};
    StackType_t stack[2048 / sizeof(StackType_t)]{};
#endif
#endif
};

struct CoreQuiesceSlots {
    fl::array<CoreQuiesceSlot, kMaxQuiesceCores> slots{};
};

CoreQuiesceSlot& quiesceSlotForCore(size_t core) FL_NO_EXCEPT {
    return Singleton<CoreQuiesceSlots>::instance().slots[core];
}

u32 acquireCoreBarrierEpoch(size_t core) FL_NO_EXCEPT {
    return quiesceSlotForCore(core).req_epoch.fetch_add(1u) + 1u;
}

void ackCoreBarrierEpoch(CoreQuiesceSlot* slot) FL_NO_EXCEPT {
    const u32 req = slot->req_epoch.load(fl::memory_order_acquire);
    u32 cur = slot->ack_epoch.load(fl::memory_order_relaxed);
    while (static_cast<i32>(cur - req) < 0 &&
           !slot->ack_epoch.compare_exchange_weak(cur, req, fl::memory_order_release)) {}
}

#if FL_RMT5_HAS_NONBLOCKING_IPC
void isrQuiesceIpcCallback(void* arg) FL_NO_EXCEPT {
    ackCoreBarrierEpoch(static_cast<CoreQuiesceSlot*>(arg));
}
#else
void coreQuiesceWorkerTask(void* arg) FL_NO_EXCEPT {
    CoreQuiesceSlot* slot = static_cast<CoreQuiesceSlot*>(arg);
    for (;;) {
        if (ulTaskNotifyTake(pdTRUE, portMAX_DELAY) > 0) {
            ackCoreBarrierEpoch(slot);
        }
    }
}
#endif

} // namespace
#endif

//=============================================================================
// Implementation Class (internal)
//=============================================================================

/// @brief Internal implementation of Rmt5PeripheralESP
///
/// This class contains all ESP-IDF-specific implementation details.
class Rmt5PeripheralESPImpl : public Rmt5PeripheralESP {
public:
    Rmt5PeripheralESPImpl() FL_NO_EXCEPT;
    ~Rmt5PeripheralESPImpl() override;

    // IRMT5Peripheral Interface Implementation
    bool createTxChannel(const Rmt5ChannelConfig& config,
                         void** out_handle) FL_NO_EXCEPT override;
    bool deleteChannel(void* channel_handle) FL_NO_EXCEPT override;
    bool enableChannel(void* channel_handle) FL_NO_EXCEPT override;
    bool disableChannel(void* channel_handle) FL_NO_EXCEPT override;
    bool transmit(void* channel_handle, void* encoder_handle,
                  const u8* buffer, size_t buffer_size) FL_NO_EXCEPT override;
    bool waitAllDone(void* channel_handle, u32 timeout_ms) FL_NO_EXCEPT override;
    bool isIsrHandoffComplete(void* channel_handle) FL_NO_EXCEPT override;
    void* createEncoder(const ChipsetTiming& timing,
                        u32 resolution_hz) FL_NO_EXCEPT override;
    void deleteEncoder(void* encoder_handle) FL_NO_EXCEPT override;
    bool resetEncoder(void* encoder_handle) FL_NO_EXCEPT override;
    bool registerTxCallback(void* channel_handle,
                            Rmt5TxDoneCallback callback,
                            void* user_ctx) FL_NO_EXCEPT override;
    void configureLogging() FL_NO_EXCEPT override;
    bool syncCache(void* buffer, size_t size) FL_NO_EXCEPT override;
    u8* allocateDmaBuffer(size_t size) FL_NO_EXCEPT override;
    void freeDmaBuffer(u8* buffer) FL_NO_EXCEPT override;
    FL_NO_INLINE u32 getPinRouting(int pin) FL_NO_EXCEPT override;
    bool isPinRoutingCurrent(int pin, u32 routing) FL_NO_EXCEPT override;
    PinRebindResult rebindTxPin(void* channel_handle, int pin) FL_NO_EXCEPT override;
    void holdPin(int pin, bool hold) FL_NO_EXCEPT override;

private:
#if !defined(CONFIG_FREERTOS_UNICORE)
    static bool seqReached(u32 current, u32 target) FL_NO_EXCEPT {
        return static_cast<i32>(current - target) >= 0;
    }
    static void advanceMonotonic(fl::atomic_u32& counter, u32 target) FL_NO_EXCEPT;
    static bool kickCoreQuiesce(int core) FL_NO_EXCEPT;
    TxCallbackContext* findCallbackContext(void* channel_handle) FL_NO_EXCEPT;
    bool quiesceTxIsr(void* channel_handle, i64 remaining_us) FL_NO_EXCEPT;
    static constexpr i64 kRebindQuiesceTimeoutUs = 100000;
#endif

    fl::array<TxCallbackContext, kTxCallbackSlots> mTxCallbacks;

    /// @brief Disable cache sync after ESP_ERR_INVALID_ARG error
    ///
    /// When esp_cache_msync() returns ESP_ERR_INVALID_ARG, further calls will
    /// likely fail too. We disable subsequent calls to avoid error spam while
    /// keeping memory barriers for ordering guarantees.
    bool mCacheSyncDisabled = false;
};

//=============================================================================
// Singleton Instance
//=============================================================================

Rmt5PeripheralESP& Rmt5PeripheralESP::instance() FL_NO_EXCEPT {
    return Singleton<Rmt5PeripheralESPImpl>::instance();
}

//=============================================================================
// Destructor (base class)
//=============================================================================

Rmt5PeripheralESP::~Rmt5PeripheralESP() {
    // Empty - implementation in Rmt5PeripheralESPImpl
}

//=============================================================================
// Constructor / Destructor (implementation)
//=============================================================================

Rmt5PeripheralESPImpl::Rmt5PeripheralESPImpl() FL_NO_EXCEPT {
}

Rmt5PeripheralESPImpl::~Rmt5PeripheralESPImpl() {
    // Channels and encoders are managed by ChannelEngineRMT
    // No global cleanup needed here
}

//=============================================================================
// Channel Lifecycle Methods
//=============================================================================

bool Rmt5PeripheralESPImpl::createTxChannel(const Rmt5ChannelConfig& config,
                                             void** out_handle) FL_NO_EXCEPT {
    if (out_handle == nullptr) {
        FL_WARN("Rmt5PeripheralESP: out_handle is nullptr");
        return false;
    }

    // Convert interface config to ESP-IDF config
    rmt_tx_channel_config_t esp_config = {};
    esp_config.gpio_num = static_cast<gpio_num_t>(config.gpio_num);
    esp_config.clk_src = RMT_CLK_SRC_DEFAULT;
    esp_config.resolution_hz = config.resolution_hz;
    esp_config.mem_block_symbols = config.mem_block_symbols;
    esp_config.trans_queue_depth = config.trans_queue_depth;
    esp_config.flags.invert_out = config.invert_out ? 1U : 0U;
    esp_config.flags.with_dma = config.with_dma ? 1U : 0U;
#if !ESP_IDF_VERSION_6_OR_HIGHER
    // GPIO configuration flags:
    // io_od_mode=0: Push-pull output (not open-drain)
    esp_config.flags.io_od_mode = 0;

    // io_loop_back: Internal loopback mode (routes TX output back to RX input internally)
    // Setting to 0 because we use physical jumper cable, not internal loopback.
    // With io_loop_back=1, ESP-IDF may reconfigure GPIO in ways that break subsequent TX.
    esp_config.flags.io_loop_back = 0;
#endif
// intr_priority first appears in rmt_tx_channel_config_t in IDF v5.1.2 (FastLED#5194).
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 2)
    esp_config.intr_priority = config.intr_priority;
#endif

    // NOTE: Removed gpio_reset_pin() call - ESP-IDF rmt_new_tx_channel() handles GPIO configuration
    // gpio_reset_pin() was interfering with GPIO matrix routing when both TX and RX are active

    // Delegate to ESP-IDF
    FL_LOG_RMT("RMT5_PERIPH: Creating TX channel on GPIO " << config.gpio_num);

    rmt_channel_handle_t channel;
    esp_err_t err = rmt_new_tx_channel(&esp_config, &channel);
    if (err != ESP_OK) {
        FL_WARN("[RMT5_PERIPH] Failed to create TX channel: " << esp_err_to_name(err) << " (err=" << (static_cast<int>(err)) << ")");
        return false;
    }

    FL_LOG_RMT("RMT5_PERIPH: TX channel created successfully on GPIO " << config.gpio_num);

    // NOTE: Previous workaround for ESP32-S3 TX+RX GPIO conflict has been removed.
    // The workaround was routing RMT_SIG_OUT0_IDX to the GPIO, but this was wrong:
    // ESP-IDF allocates a channel dynamically (could be 0, 1, 2, or 3), and
    // routing the wrong channel's signal breaks the correct routing.
    //
    // Diagnostic testing showed that the FIRST transmission works (gpio_high=4)
    // but subsequent transmissions fail (gpio_high=0) after the workaround code
    // re-routed the wrong signal to the GPIO.
    //
    // The root cause appears to be something else - need to investigate further.
    // Reference: GitHub ESP-IDF issues #11768, #15861

    *out_handle = static_cast<void*>(channel);
    return true;
}

bool Rmt5PeripheralESPImpl::deleteChannel(void* channel_handle) FL_NO_EXCEPT {
    if (channel_handle == nullptr) {
        FL_WARN("Rmt5PeripheralESP: channel_handle is nullptr");
        return false;
    }

    // Delegate to ESP-IDF
    rmt_channel_handle_t channel = static_cast<rmt_channel_handle_t>(channel_handle);
    esp_err_t err = rmt_del_channel(channel);
    if (err != ESP_OK) {
        FL_LOG_RMT("RMT5_PERIPH: Failed to delete channel: " << esp_err_to_name(err));
        return false;
    }

    // A failed SDK deletion may still deliver callbacks. Only release their
    // user data after rmt_del_channel() has successfully removed the channel.
    for (auto& ctx : mTxCallbacks) {
        if (ctx.channel_handle == channel_handle) {
            ctx.channel_handle = nullptr;
#if !defined(CONFIG_FREERTOS_UNICORE)
            ctx.isr_core.store(-1, fl::memory_order_relaxed);
#endif
            break;
        }
    }

    FL_LOG_RMT("RMT5_PERIPH: Channel deleted successfully");
    return true;
}

bool Rmt5PeripheralESPImpl::enableChannel(void* channel_handle) FL_NO_EXCEPT {
    if (channel_handle == nullptr) {
        FL_WARN("Rmt5PeripheralESP: channel_handle is nullptr");
        return false;
    }

    // Delegate to ESP-IDF
    rmt_channel_handle_t channel = static_cast<rmt_channel_handle_t>(channel_handle);

    esp_err_t err = rmt_enable(channel);
    if (err != ESP_OK) {
        FL_LOG_RMT("RMT5_PERIPH: Failed to enable channel: " << esp_err_to_name(err));
        return false;
    }

    FL_LOG_RMT("RMT5_PERIPH: TX channel enabled successfully");

    return true;
}

bool Rmt5PeripheralESPImpl::disableChannel(void* channel_handle) FL_NO_EXCEPT {
    if (channel_handle == nullptr) {
        FL_WARN("Rmt5PeripheralESP: channel_handle is nullptr");
        return false;
    }

#if !defined(CONFIG_FREERTOS_UNICORE)
    if (!quiesceTxIsr(channel_handle, 0)) {
        return false;
    }
#endif

    // Delegate to ESP-IDF
    rmt_channel_handle_t channel = static_cast<rmt_channel_handle_t>(channel_handle);
    esp_err_t err = rmt_disable(channel);
    if (err != ESP_OK) {
        FL_LOG_RMT("RMT5_PERIPH: Failed to disable channel: " << esp_err_to_name(err));
        return false;
    }

    FL_LOG_RMT("RMT5_PERIPH: Channel disabled successfully");
    return true;
}

//=============================================================================
// Transmission Methods
//=============================================================================

#if defined(FL_IS_ESP_32S3) && !defined(FASTLED_STUB_IMPL)
IRAM_ATTR
#endif
bool Rmt5PeripheralESPImpl::transmit(void* channel_handle, void* encoder_handle,
                                      const u8* buffer, size_t buffer_size) FL_NO_EXCEPT {
    if (channel_handle == nullptr || encoder_handle == nullptr || buffer == nullptr) {
#if FL_HAS_WARN
        emitRmt5TransmitNullParam();
#endif
        return false;
    }

#if !defined(CONFIG_FREERTOS_UNICORE)
    TxCallbackContext* tx_ctx = findCallbackContext(channel_handle);
    if (tx_ctx != nullptr) {
        const u32 done_seq = tx_ctx->tx_done_seq.load(fl::memory_order_acquire);
        if (!seqReached(tx_ctx->quiesce_ack.load(fl::memory_order_acquire), done_seq) &&
            !quiesceTxIsr(channel_handle, 0)) {
            return false;
        }
        tx_ctx->tx_seq.fetch_add(1u);
    }
#endif

    // Delegate to ESP-IDF
    rmt_channel_handle_t channel = static_cast<rmt_channel_handle_t>(channel_handle);
    rmt_encoder_handle_t encoder = static_cast<rmt_encoder_handle_t>(encoder_handle);

    // Configure transmission (no flags, standard mode)
    rmt_transmit_config_t tx_config = {};
    tx_config.loop_count = 0;  // No loop
    tx_config.flags.eot_level = 0;  // End-of-transmission level

    esp_err_t err = rmt_transmit(channel, encoder, buffer, buffer_size, &tx_config);
    if (err != ESP_OK) {
#if FL_HAS_WARN
        emitRmt5TransmitFailure(err);
#endif
#if !defined(CONFIG_FREERTOS_UNICORE)
        if (tx_ctx != nullptr) {
            tx_ctx->tx_seq.fetch_sub(1u);
        }
#endif
        return false;
    }

    return true;
}

bool Rmt5PeripheralESPImpl::isIsrHandoffComplete(void* channel_handle) FL_NO_EXCEPT {
#if defined(CONFIG_FREERTOS_UNICORE)
    (void)channel_handle;
    return true;
#else
    if (channel_handle == nullptr) {
        return false;
    }
    TxCallbackContext* tx_ctx = findCallbackContext(channel_handle);
    if (tx_ctx == nullptr) {
        return false;
    }
    const u32 done_target = tx_ctx->tx_seq.load(fl::memory_order_acquire);
    if (!seqReached(tx_ctx->cb_done_seq.load(fl::memory_order_acquire), done_target)) {
        return false;
    }
    const i32 core = tx_ctx->isr_core.load(fl::memory_order_acquire);
    if (core != static_cast<i32>(xPortGetCoreID())) {
        return false;
    }
    // Same-core tasks cannot preempt a Level-3 RMT ISR, so observing
    // cb_done_seq >= done_target on isr_core guarantees rmt_isr_handle_tx_done()
    // has already completed its post-callback queue hand-off and returned.
    advanceMonotonic(tx_ctx->tx_done_seq, done_target);
    advanceMonotonic(tx_ctx->quiesce_ack, done_target);
    return true;
#endif
}

bool Rmt5PeripheralESPImpl::waitAllDone(void* channel_handle, u32 timeout_ms) FL_NO_EXCEPT {
    if (channel_handle == nullptr) {
        FL_WARN("Rmt5PeripheralESP: channel_handle is nullptr");
        return false;
    }

    // Delegate to ESP-IDF
    rmt_channel_handle_t channel = static_cast<rmt_channel_handle_t>(channel_handle);

    // ESP-IDF converts milliseconds to ticks internally. Zero polls the queue.
    constexpr i32 max_timeout_ms = (fl::numeric_limits<i32>::max)();
    const i32 sdk_timeout_ms = timeout_ms > static_cast<u32>(max_timeout_ms)
        ? max_timeout_ms
        : static_cast<i32>(timeout_ms);

#if !defined(CONFIG_FREERTOS_UNICORE)
    const i64 deadline_us = (timeout_ms == 0)
        ? 0
        : (esp_timer_get_time() + static_cast<i64>(sdk_timeout_ms) * 1000LL);
#endif
    esp_err_t err = rmt_tx_wait_all_done(channel, sdk_timeout_ms);

    if (err != ESP_OK) {
        if (err == ESP_ERR_TIMEOUT) {
            FL_WARN("RMT5_PERIPH: TX wait TIMEOUT after " << timeout_ms << " ms");
        } else {
            FL_WARN("RMT5_PERIPH: TX wait FAILED: " << esp_err_to_name(err));
        }
        return false;
    }

#if !defined(CONFIG_FREERTOS_UNICORE)
    TxCallbackContext* tx_ctx = findCallbackContext(channel_handle);
    if (tx_ctx != nullptr) {
        u32 done_target = tx_ctx->tx_seq.load(fl::memory_order_acquire);
        const i64 wait_start_us = (timeout_ms == 0) ? 0 : esp_timer_get_time();
        while (!seqReached(tx_ctx->cb_done_seq.load(fl::memory_order_acquire), done_target)) {
            if (timeout_ms == 0) {
                return false;
            }
            const i64 now_us = esp_timer_get_time();
            if (now_us >= deadline_us) {
                return false;
            }
            const i64 left_us = deadline_us - now_us;
            if ((now_us - wait_start_us) >= 500 &&
                left_us >= static_cast<i64>(portTICK_PERIOD_MS) * 1000LL) {
                vTaskDelay(1);
            } else {
                fl::delayMicroseconds(left_us < 20 ? static_cast<u32>(left_us) : 20u);
            }
            done_target = tx_ctx->tx_seq.load(fl::memory_order_acquire);
        }
        const i32 core = tx_ctx->isr_core.load(fl::memory_order_acquire);
        if (core == static_cast<i32>(xPortGetCoreID())) {
            // Same-core tasks cannot preempt a Level-3 ISR, so the ISR has
            // returned without needing a cross-core barrier epoch or IPC.
            advanceMonotonic(tx_ctx->tx_done_seq, done_target);
            advanceMonotonic(tx_ctx->quiesce_ack, done_target);
            return true;
        }
        if (!seqReached(tx_ctx->tx_done_seq.load(fl::memory_order_acquire), done_target)) {
            if (core < 0 || static_cast<size_t>(core) >= kMaxQuiesceCores) {
                return false;
            }
            const u32 epoch = acquireCoreBarrierEpoch(static_cast<size_t>(core));
            tx_ctx->barrier_epoch[static_cast<size_t>(core)].store(epoch, fl::memory_order_release);
            advanceMonotonic(tx_ctx->tx_done_seq, done_target);
        }
    }
    // Synchronize with any in-flight rmt_isr_handle_tx_done() tail on another
    // core within the caller's remaining timeout (non-blocking when timeout_ms == 0).
    const i64 remaining_us = (timeout_ms == 0) ? 0 : (deadline_us - esp_timer_get_time());
    if (!quiesceTxIsr(channel_handle, remaining_us > 0 ? remaining_us : 0)) {
        return false;
    }
#endif

    return true;
}

//=============================================================================
// ISR Callback Registration
//=============================================================================

/// @brief ISR wrapper that adapts ESP-IDF callback to FastLED callback signature
///
/// This static function matches ESP-IDF's rmt_tx_done_callback_t signature and
/// forwards to the user's Rmt5TxDoneCallback. The adaptation is trivial since
/// both channel and event data are passed through as opaque pointers.
static bool IRAM_ATTR txDoneCallbackWrapper(
    rmt_channel_handle_t channel,
    const rmt_tx_done_event_data_t* edata,
    void* user_data) FL_NO_EXCEPT {
    TxCallbackContext* ctx = static_cast<TxCallbackContext*>(user_data);
    if (ctx == nullptr || ctx->callback == nullptr) {
        return false;
    }
#if !defined(CONFIG_FREERTOS_UNICORE)
    ctx->isr_core.store(static_cast<i32>(xPortGetCoreID()), fl::memory_order_release);
#endif
    // Forward to user callback with void* casts
    const bool res = ctx->callback(
        static_cast<void*>(channel),
        static_cast<const void*>(edata),
        ctx->user_ctx);
#if !defined(CONFIG_FREERTOS_UNICORE)
    ctx->cb_done_seq.fetch_add(1u);
#endif
    return res;
}

bool Rmt5PeripheralESPImpl::registerTxCallback(void* channel_handle,
                                                Rmt5TxDoneCallback callback,
                                                void* user_ctx) FL_NO_EXCEPT {
    if (channel_handle == nullptr || callback == nullptr) {
        FL_WARN("Rmt5PeripheralESP: Invalid parameter (nullptr)");
        return false;
    }

    TxCallbackContext* ctx = nullptr;
    for (auto& candidate : mTxCallbacks) {
        if (candidate.channel_handle == channel_handle) {
            ctx = &candidate;
            break;
        }
        if (candidate.channel_handle == nullptr) {
            ctx = &candidate;
        }
    }
    if (ctx == nullptr) {
        return false;
    }

    // Configure callbacks structure with our wrapper
    rmt_tx_event_callbacks_t cbs = {};
    cbs.on_trans_done = txDoneCallbackWrapper;

    // Delegate to ESP-IDF
    rmt_channel_handle_t channel = static_cast<rmt_channel_handle_t>(channel_handle);
    esp_err_t err = rmt_tx_register_event_callbacks(channel, &cbs, ctx);
    if (err != ESP_OK) {
        FL_LOG_RMT("RMT5_PERIPH: Failed to register callback: " << esp_err_to_name(err));
        return false;
    }

    // The engine registers before enabling newly created channels. Update the
    // installed context only after success, preserving it on SDK failure.
    ctx->channel_handle = channel_handle;
    ctx->callback = callback;
    ctx->user_ctx = user_ctx;
#if !defined(CONFIG_FREERTOS_UNICORE)
    ctx->isr_core.store(-1, fl::memory_order_release);
    const u32 cur_seq = ctx->tx_seq.load(fl::memory_order_relaxed);
    ctx->cb_done_seq.store(cur_seq, fl::memory_order_release);
    advanceMonotonic(ctx->tx_done_seq, cur_seq);
    advanceMonotonic(ctx->quiesce_ack, cur_seq);
#endif

    FL_LOG_RMT("RMT5_PERIPH: TX callback registered successfully");
    return true;
}

//=============================================================================
// Platform Configuration
//=============================================================================

void Rmt5PeripheralESPImpl::configureLogging() FL_NO_EXCEPT {
    // Suppress ESP-IDF RMT "no free channels" errors (expected during time-multiplexing)
    // Only show critical RMT errors (ESP_LOG_ERROR and above)
    esp_log_level_set("rmt", ESP_LOG_WARN);

    // Suppress cache coherency warnings (non-fatal, handled by memory barriers)
    // Cache sync errors are printed by ESP-IDF before FastLED can handle them
    esp_log_level_set("cache", ESP_LOG_NONE);

    FL_LOG_RMT("RMT5_PERIPH: Logging configured (RMT: WARN, cache: NONE)");
}

bool Rmt5PeripheralESPImpl::syncCache(void* buffer, size_t size) FL_NO_EXCEPT {
    if (buffer == nullptr || size == 0) {
        return true;  // No-op for null/empty buffers
    }

    // Memory barrier: Ensure all preceding writes complete before cache sync
    FL_MEMORY_BARRIER;

    // If cache sync was disabled due to previous failures, skip the call
    // but keep memory barriers for ordering guarantees.
    //
    // Fix for ESP32-S3 issue #2156: esp_cache_msync() consistently returns
    // ESP_ERR_INVALID_ARG even with properly aligned DMA buffers allocated
    // via heap_caps_aligned_alloc(64, ..., MALLOC_CAP_DMA).
    // Once we detect this condition, disable future calls to avoid error spam.
    if (mCacheSyncDisabled) {
        FL_MEMORY_BARRIER;
        return true;  // Memory barriers provide ordering, cache sync not needed
    }

    // Cache sync: Writeback cache to memory (Cache-to-Memory)
    // ESP_CACHE_MSYNC_FLAG_UNALIGNED: More permissive alignment checking
    // Some ESP-IDF versions have strict alignment requirements that cause
    // esp_cache_msync() to fail even with properly aligned DMA buffers.
    // The UNALIGNED flag allows the operation to proceed, relying on memory
    // barriers for ordering guarantees.
    esp_err_t err = esp_cache_msync(
        buffer,
        size,
        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);

    // Memory barrier: Ensure cache sync completes before DMA submission
    FL_MEMORY_BARRIER;

    // Handle cache sync failures
    if (err != ESP_OK) {
        if (err == ESP_ERR_INVALID_ARG) {
            // ESP_ERR_INVALID_ARG indicates the buffer doesn't meet cache sync
            // requirements. This is a persistent condition that won't improve on
            // retry. Disable future calls to avoid error spam on every show().
            //
            // Memory barriers still provide write ordering guarantees, which is
            // sufficient for correct operation. The esp_cache_msync() is an
            // optimization that may not be strictly required on all platforms.
            mCacheSyncDisabled = true;
            FL_DBG("RMT5_PERIPH: Cache sync disabled due to ESP_ERR_INVALID_ARG. "
                   "Memory barriers will ensure ordering.");
        } else {
            // Other errors are logged but non-fatal
            FL_LOG_RMT("RMT5_PERIPH: Cache sync returned error: " << esp_err_to_name(err) << " (non-fatal, memory barriers ensure ordering)");
        }
    }

    return (err == ESP_OK);
}

//=============================================================================
// DMA Memory Management
//=============================================================================

u8* Rmt5PeripheralESPImpl::allocateDmaBuffer(size_t size) FL_NO_EXCEPT {
    if (size == 0) {
        FL_WARN("Rmt5PeripheralESP: Cannot allocate zero-size buffer");
        return nullptr;
    }

    // Round up to 64-byte alignment (cache line size)
    const size_t alignment = 64;
    size_t aligned_size = (size + alignment - 1) & ~(alignment - 1);

    // Allocate DMA-capable memory with 64-byte alignment
    u8* buffer = static_cast<u8*>(
        heap_caps_aligned_alloc(alignment, aligned_size, MALLOC_CAP_DMA));

    if (buffer == nullptr) {
        FL_WARN("Rmt5PeripheralESP: Failed to allocate DMA buffer (" << aligned_size << " bytes)");
        return nullptr;
    }

    FL_LOG_RMT("RMT5_PERIPH: Allocated DMA buffer (" << aligned_size << " bytes)");
    return buffer;
}

void Rmt5PeripheralESPImpl::freeDmaBuffer(u8* buffer) FL_NO_EXCEPT {
    if (buffer == nullptr) {
        return;  // Safe no-op
    }

    heap_caps_free(buffer);
    FL_LOG_RMT("RMT5_PERIPH: Freed DMA buffer");
}

//=============================================================================
// Pin Routing (FastLED#4905)
//=============================================================================

// rmt_tx_switch_gpio() ships in IDF 5.5, bundled with Arduino-ESP32 3.3;
// older cores keep the previous behaviour.
#define FL_RMT5_CAN_REBIND_PIN (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 5, 0))

static inline u32 readOutputSignal(int pin) FL_NO_EXCEPT {
    return REG_GET_FIELD(GPIO_FUNC0_OUT_SEL_CFG_REG + pin * 4, GPIO_FUNC0_OUT_SEL);
}

static inline u32 readOutputEnable(int pin) FL_NO_EXCEPT {
    u32 enableRegister = GPIO_ENABLE_REG;
#if SOC_GPIO_PIN_COUNT > 32
    if (pin >= 32) {
        enableRegister = GPIO_ENABLE1_REG;
    }
#endif
    return (REG_READ(enableRegister) >> (pin & 31)) & 1u;
}

u32 Rmt5PeripheralESPImpl::getPinRouting(int pin) FL_NO_EXCEPT {
#if FL_RMT5_CAN_REBIND_PIN
    if (!GPIO_IS_VALID_GPIO(pin)) {
        return kPinRoutingUnknown;
    }
#if defined(FL_IS_ESP_32S31) || defined(FL_IS_ESP_32C5)
    const u32 function = IO_MUX.gpio[pin].mcu_sel;
#else
    const u32 muxRegister = GPIO_PIN_MUX_REG[pin];
    if (!muxRegister) {
        return kPinRoutingUnknown;
    }
    const u32 function = REG_GET_FIELD(muxRegister, MCU_SEL);
#endif
    // Keep the three-field token identical to the SPI peripheral's snapshot.
    return (readOutputSignal(pin) & 0xFFFFu) | (readOutputEnable(pin) << 16) |
           ((function & 0xFFu) << 20);
#else
    (void)pin;
    return kPinRoutingUnknown;
#endif
}

bool Rmt5PeripheralESPImpl::isPinRoutingCurrent(int pin, u32 routing) FL_NO_EXCEPT {
#if FL_RMT5_CAN_REBIND_PIN
    return Rmt5PeripheralESPImpl::getPinRouting(pin) == routing;
#else
    // There is no routing to compare. The pin is still the driver's if it is an
    // output for an RMT signal.
    (void)routing;
#if defined(RMT_SIG_PAD_OUT0_IDX)
    const u32 firstSignal = RMT_SIG_PAD_OUT0_IDX;  // ESP32-P4
#else
    const u32 firstSignal = RMT_SIG_OUT0_IDX;
#endif
    return GPIO_IS_VALID_GPIO(pin) && readOutputEnable(pin) != 0 &&
           readOutputSignal(pin) - firstSignal < kTxCallbackSlots;
#endif
}

#if !defined(CONFIG_FREERTOS_UNICORE)
void Rmt5PeripheralESPImpl::advanceMonotonic(fl::atomic_u32& counter, u32 target) FL_NO_EXCEPT {
    u32 current = counter.load(fl::memory_order_relaxed);
    while (!seqReached(current, target) &&
           !counter.compare_exchange_weak(current, target,
                                          fl::memory_order_release)) {}
}

bool Rmt5PeripheralESPImpl::kickCoreQuiesce(int core) FL_NO_EXCEPT {
    if (core < 0 || static_cast<size_t>(core) >= kMaxQuiesceCores) {
        return false;
    }
    CoreQuiesceSlot& slot = quiesceSlotForCore(static_cast<size_t>(core));
#if FL_RMT5_HAS_NONBLOCKING_IPC
    return esp_ipc_call_nonblocking(static_cast<u32>(core), isrQuiesceIpcCallback, &slot) == ESP_OK;
#else
    int state = slot.init_state.load(fl::memory_order_acquire);
    if (state == 0) {
        int expected = 0;
        if (slot.init_state.compare_exchange_weak(expected, 1, fl::memory_order_acq_rel)) {
            const UBaseType_t prio = (configMAX_PRIORITIES > 1)
                ? static_cast<UBaseType_t>(configMAX_PRIORITIES - 1)
                : static_cast<UBaseType_t>(1);
            TaskHandle_t handle = nullptr;
#if defined(configSUPPORT_STATIC_ALLOCATION) && configSUPPORT_STATIC_ALLOCATION
            handle = xTaskCreateStaticPinnedToCore(
                coreQuiesceWorkerTask, "rmt_quiesce",
                static_cast<u32>(sizeof(slot.stack) / sizeof(StackType_t)),
                &slot, prio, slot.stack, &slot.tcb, core);
#else
            if (xTaskCreatePinnedToCore(
                    coreQuiesceWorkerTask, "rmt_quiesce", 2048, &slot, prio, &handle, core) != pdPASS) {
                handle = nullptr;
            }
#endif
            if (handle == nullptr) {
                slot.init_state.store(0, fl::memory_order_release);
                return false;
            }
            slot.task = handle;
            slot.init_state.store(2, fl::memory_order_release);
            state = 2;
        } else {
            state = expected;
        }
    }
    if (state != 2 || slot.task == nullptr) {
        return false;
    }
    xTaskNotifyGive(slot.task);
    return true;
#endif
}

TxCallbackContext* Rmt5PeripheralESPImpl::findCallbackContext(void* channel_handle) FL_NO_EXCEPT {
    for (auto& candidate : mTxCallbacks) {
        if (candidate.channel_handle == channel_handle) {
            return &candidate;
        }
    }
    return nullptr;
}

bool Rmt5PeripheralESPImpl::quiesceTxIsr(void* channel_handle, i64 remaining_us) FL_NO_EXCEPT {
    TxCallbackContext* ctx = findCallbackContext(channel_handle);
    if (ctx == nullptr) {
        return true;
    }
    const u32 target = ctx->tx_seq.load(fl::memory_order_acquire);
    if (seqReached(ctx->quiesce_ack.load(fl::memory_order_acquire), target)) {
        return true;
    }
    // Ordering guarantee: only accept completion barriers allocated after
    // rmt_tx_wait_all_done() == ESP_OK. Reject early quiesce requests without
    // scheduling cross-core work.
    if (!seqReached(ctx->tx_done_seq.load(fl::memory_order_acquire), target)) {
        return false;
    }
    const i32 core = ctx->isr_core.load(fl::memory_order_acquire);
    if (core < 0 || static_cast<size_t>(core) >= kMaxQuiesceCores) {
        return false;
    }
    if (core == static_cast<i32>(xPortGetCoreID())) {
        // Same-core tasks cannot preempt a Level-3 ISR, so the ISR has returned.
        advanceMonotonic(ctx->quiesce_ack, target);
        return true;
    }
    if (xTaskGetSchedulerState() != taskSCHEDULER_RUNNING) {
        return false;
    }
    CoreQuiesceSlot& slot = quiesceSlotForCore(static_cast<size_t>(core));
    const u32 needed_epoch = ctx->barrier_epoch[static_cast<size_t>(core)].load(fl::memory_order_acquire);
    if (seqReached(slot.ack_epoch.load(fl::memory_order_acquire), needed_epoch)) {
        advanceMonotonic(ctx->quiesce_ack, target);
        return true;
    }
    (void)kickCoreQuiesce(core);
    if (seqReached(slot.ack_epoch.load(fl::memory_order_acquire), needed_epoch)) {
        advanceMonotonic(ctx->quiesce_ack, target);
        return true;
    }
    if (remaining_us <= 0) {
        return false;
    }
    const i64 start_us = esp_timer_get_time();
    const i64 deadline_us = start_us + remaining_us;
    while (!seqReached(slot.ack_epoch.load(fl::memory_order_acquire), needed_epoch)) {
        const i64 now_us = esp_timer_get_time();
        if (now_us >= deadline_us) {
            return false;
        }
        (void)kickCoreQuiesce(core);
        const i64 left_us = deadline_us - now_us;
        if ((now_us - start_us) >= 500 && left_us >= static_cast<i64>(portTICK_PERIOD_MS) * 1000LL) {
            vTaskDelay(1);
        } else {
            fl::delayMicroseconds(left_us < 20 ? static_cast<u32>(left_us) : 20u);
        }
    }
    advanceMonotonic(ctx->quiesce_ack, target);
    return true;
}
#endif

void Rmt5PeripheralESPImpl::holdPin(int pin, bool hold) FL_NO_EXCEPT {
    // The ROM functions: gpio_hold_en() and gpio_hold_dis() do the same but
    // add about 900 bytes of flash.
    if (hold) {
        rom_gpio_pad_hold(static_cast<u32>(pin));
    } else {
        rom_gpio_pad_unhold(static_cast<u32>(pin));
    }
}

IRMT5Peripheral::PinRebindResult Rmt5PeripheralESPImpl::rebindTxPin(void* channel_handle, int pin) FL_NO_EXCEPT {
#if FL_RMT5_CAN_REBIND_PIN
    if (channel_handle == nullptr || pin < 0) {
        return PinRebindResult::Failed;
    }
#if !defined(CONFIG_FREERTOS_UNICORE)
    if (!quiesceTxIsr(channel_handle, kRebindQuiesceTimeoutUs)) {
        return PinRebindResult::Failed;
    }
#endif
    rmt_channel_handle_t channel = static_cast<rmt_channel_handle_t>(channel_handle);
    // rmt_tx_switch_gpio() requires a disabled channel (RMT_FSM_INIT). Try
    // switching first so already-disabled channels do not trigger ESP-IDF's
    // ESP_LOGE ("channel not in enable or run state") inside rmt_disable().
    bool disabled = false;
    esp_err_t err = rmt_tx_switch_gpio(channel, static_cast<gpio_num_t>(pin), false);
    if (err == ESP_ERR_INVALID_STATE) {
        err = rmt_disable(channel);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            FL_WARN_ONCE("RMT5_PERIPH: rebind GPIO " << pin << ": rmt_disable failed: " << esp_err_to_name(err));
            return PinRebindResult::Failed;
        }
        disabled = (err == ESP_OK);
        err = rmt_tx_switch_gpio(channel, static_cast<gpio_num_t>(pin), false);
    }
    if (err != ESP_OK) {
        FL_WARN_ONCE("RMT5_PERIPH: rebind GPIO " << pin << " failed: " << esp_err_to_name(err));
        return disabled ? PinRebindResult::Disabled : PinRebindResult::Failed;
    }
    return PinRebindResult::Rebound;
#else
    (void)channel_handle;
    (void)pin;
    return PinRebindResult::Failed;
#endif
}

//=============================================================================
// Encoder Management
//=============================================================================
// Rmt5EncoderImpl - RMT5 encoder implementation
//=============================================================================

/**
 * RMT5 Encoder Implementation - Plain struct for converting pixel bytes to RMT symbols
 *
 * Architecture:
 * - Plain struct (no inheritance, no virtuals) for standard layout guarantee
 * - Uses ESP-IDF's official encoder pattern (rmt_encoder_t)
 * - Combines bytes_encoder (for pixel data) + copy_encoder (for reset pulse)
 * - State machine handles partial encoding when buffer fills
 * - Runs in ISR context - must be fast and ISR-safe
 * - rmt_encoder_t is first member to enable clean casting without offsetof
 *
 * Implementation based on ESP-IDF led_strip example:
 * https://github.com/espressif/esp-idf/tree/master/examples/peripherals/rmt/led_strip
 */
struct Rmt5EncoderImpl {
    // CRITICAL: rmt_encoder_t MUST be first member for clean casting
    // This allows: rmt_encoder_t* -> Rmt5EncoderImpl* via bit_cast
    rmt_encoder_t base;

    // Sub-encoders
    rmt_encoder_handle_t mBytesEncoder;
    rmt_encoder_handle_t mCopyEncoder;

    // Encoder state machine counter (0 = data, 1 = reset)
    int mState;

    // Reset pulse symbol (low signal for RESET microseconds)
    rmt_symbol_word_t mResetCode;

    // Factory method to create encoder instance
    static Rmt5EncoderImpl* create(const ChipsetTiming& timing, u32 resolution_hz) FL_NO_EXCEPT {
        Rmt5EncoderImpl* impl = new Rmt5EncoderImpl();  // ok bare allocation
        if (impl == nullptr) {
            FL_WARN("Rmt5EncoderImpl::create: Failed to allocate encoder");
            return nullptr;
        }
        if (impl->initialize(timing, resolution_hz) != ESP_OK) {
            delete impl;  // ok bare allocation
            return nullptr;
        }
        return impl;
    }

    // Get the underlying encoder handle for RMT transmission
    rmt_encoder_handle_t getHandle() FL_NO_EXCEPT { return &base; }

    // Destructor - cleans up sub-encoders
    ~Rmt5EncoderImpl() { cleanup(); }

    // Non-copyable
    Rmt5EncoderImpl(const Rmt5EncoderImpl&) = delete;
    Rmt5EncoderImpl& operator=(const Rmt5EncoderImpl&) = delete;

private:
    // Private constructor - use create() factory method
    Rmt5EncoderImpl() FL_NO_EXCEPT
        : mBytesEncoder(nullptr), mCopyEncoder(nullptr), mState(0) {
        base.encode = Rmt5EncoderImpl::encodeCallback;
        base.reset = Rmt5EncoderImpl::resetCallback;
        base.del = Rmt5EncoderImpl::delCallback;

        mResetCode.duration0 = 0;
        mResetCode.level0 = 0;
        mResetCode.duration1 = 0;
        mResetCode.level1 = 0;
    }

    // Private methods
    // encode() and reset() run in the refill interrupt. They are inlined into
    // the two IRAM_ATTR callbacks defined below this struct.
    FASTLED_FORCE_INLINE size_t encode(rmt_channel_handle_t channel,
                                       const void* primary_data, size_t data_size,
                                       rmt_encode_state_t* ret_state) FL_NO_EXCEPT {
        rmt_encode_state_t session_state = RMT_ENCODING_RESET;
        rmt_encode_state_t state = RMT_ENCODING_RESET;
        size_t encoded_symbols = 0;

        switch (mState) {
        case 0:
            encoded_symbols += mBytesEncoder->encode(mBytesEncoder, channel, primary_data,
                                                      data_size, &session_state);
            if (session_state & RMT_ENCODING_COMPLETE) {
                mState = 1;
            }
            if (session_state & RMT_ENCODING_MEM_FULL) {
                state = static_cast<rmt_encode_state_t>(state | RMT_ENCODING_MEM_FULL);
                goto out;
            }
            FL_FALLTHROUGH;

        case 1:
            encoded_symbols += mCopyEncoder->encode(mCopyEncoder, channel, &mResetCode,
                                                     sizeof(mResetCode), &session_state);
            if (session_state & RMT_ENCODING_COMPLETE) {
                mState = 0;
                state = static_cast<rmt_encode_state_t>(state | RMT_ENCODING_COMPLETE);
            }
            if (session_state & RMT_ENCODING_MEM_FULL) {
                state = static_cast<rmt_encode_state_t>(state | RMT_ENCODING_MEM_FULL);
                goto out;
            }
            break;

        default:
            state = RMT_ENCODING_RESET;
            break;
        }

    out:
        *ret_state = state;
        return encoded_symbols;
    }

    FASTLED_FORCE_INLINE esp_err_t reset() FL_NO_EXCEPT {
        mState = 0;
        if (mBytesEncoder) {
            mBytesEncoder->reset(mBytesEncoder);
        }
        if (mCopyEncoder) {
            mCopyEncoder->reset(mCopyEncoder);
        }
        return ESP_OK;
    }

    esp_err_t cleanup() FL_NO_EXCEPT {
        if (mBytesEncoder) {
            rmt_del_encoder(mBytesEncoder);
            mBytesEncoder = nullptr;
        }
        if (mCopyEncoder) {
            rmt_del_encoder(mCopyEncoder);
            mCopyEncoder = nullptr;
        }
        return ESP_OK;
    }

    esp_err_t initialize(const ChipsetTiming& timing, u32 resolution_hz) FL_NO_EXCEPT {
        const u64 ns_per_tick = 1000000000ULL / resolution_hz;
        const u64 half_ns_per_tick = ns_per_tick / 2;

        // WS2812 3-phase to 4-phase conversion:
        // Bit 0: T0H = T1 (high), T0L = T2 + T3 (low)
        // Bit 1: T1H = T1 + T2 (high), T1L = T3 (low)
        const u32 bit0HighTicks = static_cast<u32>((timing.T1 + half_ns_per_tick) / ns_per_tick);
        const u32 bit0LowTicks = static_cast<u32>((timing.T2 + timing.T3 + half_ns_per_tick) / ns_per_tick);
        const u32 bit1HighTicks = static_cast<u32>((timing.T1 + timing.T2 + half_ns_per_tick) / ns_per_tick);
        const u32 bit1LowTicks = static_cast<u32>((timing.T3 + half_ns_per_tick) / ns_per_tick);
        const u32 resetTicks = static_cast<u32>((timing.RESET * 1000ULL + half_ns_per_tick) / ns_per_tick);

        FL_DBG("[RMT5_ENCODER] Timing config: resolution=" << resolution_hz << "Hz, ns_per_tick=" << static_cast<u32>(ns_per_tick));
        FL_DBG("[RMT5_ENCODER] Bit0: high=" << bit0HighTicks << " ticks, low=" << bit0LowTicks << " ticks");
        FL_DBG("[RMT5_ENCODER] Bit1: high=" << bit1HighTicks << " ticks, low=" << bit1LowTicks << " ticks");
        FL_DBG("[RMT5_ENCODER] Reset: " << resetTicks << " ticks");

        rmt_bytes_encoder_config_t bytes_config = {};
        bytes_config.bit0.level0 = 1;
        bytes_config.bit0.duration0 = bit0HighTicks;
        bytes_config.bit0.level1 = 0;
        bytes_config.bit0.duration1 = bit0LowTicks;
        bytes_config.bit1.level0 = 1;
        bytes_config.bit1.duration0 = bit1HighTicks;
        bytes_config.bit1.level1 = 0;
        bytes_config.bit1.duration1 = bit1LowTicks;
        bytes_config.flags.msb_first = 1;  // WS2812B requires MSB-first transmission

        esp_err_t ret = rmt_new_bytes_encoder(&bytes_config, &mBytesEncoder);
        if (ret != ESP_OK) {
#if FL_HAS_WARN
            emitRmt5EncoderCreateFailure("bytes", ret);
#endif
            return ret;
        }

        rmt_copy_encoder_config_t copy_config = {};
        ret = rmt_new_copy_encoder(&copy_config, &mCopyEncoder);
        if (ret != ESP_OK) {
#if FL_HAS_WARN
            emitRmt5EncoderCreateFailure("copy", ret);
#endif
            return ret;
        }

        mResetCode.duration0 = resetTicks;
        mResetCode.level0 = 0;
        mResetCode.duration1 = 0;
        mResetCode.level1 = 0;

        FL_DBG("[RMT5_ENCODER] Encoder created successfully");
        return ESP_OK;
    }

    // Static callbacks for rmt_encoder_t interface.
    static size_t encodeCallback(rmt_encoder_t* encoder,
                                 rmt_channel_handle_t channel,
                                 const void* primary_data, size_t data_size,
                                 rmt_encode_state_t* ret_state) FL_NO_EXCEPT;
    static esp_err_t resetCallback(rmt_encoder_t* encoder) FL_NO_EXCEPT;

    static esp_err_t delCallback(rmt_encoder_t* encoder) FL_NO_EXCEPT {
        auto* impl = reinterpret_cast<Rmt5EncoderImpl*>(encoder); // ok reinterpret cast - first member
        delete impl;  // ok bare allocation
        return ESP_OK;
    }
};

// The refill interrupt calls these two, so they run from RAM: from flash, a
// cache miss can delay a refill (#5779). IRAM_ATTR, not FL_IRAM, which expands
// to nothing here. They are defined outside the struct on purpose. For an
// in-class (inline) function Xtensa GCC puts the constants in a flash section
// that code in RAM cannot reach, and the link fails ("literal placed after use").
size_t IRAM_ATTR Rmt5EncoderImpl::encodeCallback(
    rmt_encoder_t* encoder, rmt_channel_handle_t channel,
    const void* primary_data, size_t data_size,
    rmt_encode_state_t* ret_state) FL_NO_EXCEPT {
    auto* impl = reinterpret_cast<Rmt5EncoderImpl*>(encoder); // ok reinterpret cast - first member
    return impl->encode(channel, primary_data, data_size, ret_state);
}

esp_err_t IRAM_ATTR Rmt5EncoderImpl::resetCallback(rmt_encoder_t* encoder) FL_NO_EXCEPT {
    auto* impl = reinterpret_cast<Rmt5EncoderImpl*>(encoder); // ok reinterpret cast - first member
    return impl->reset();
}

//=============================================================================
// Encoder Management Implementation
//=============================================================================

void* Rmt5PeripheralESPImpl::createEncoder(const ChipsetTiming& timing,
                                            u32 resolution_hz) FL_NO_EXCEPT {
    Rmt5EncoderImpl* encoder = Rmt5EncoderImpl::create(timing, resolution_hz);
    if (encoder == nullptr) {
        FL_WARN("Rmt5PeripheralESP: Failed to create encoder");
        return nullptr;
    }

    FL_LOG_RMT("RMT5_PERIPH: Encoder created successfully");
    return static_cast<void*>(encoder->getHandle());
}

void Rmt5PeripheralESPImpl::deleteEncoder(void* encoder_handle) FL_NO_EXCEPT {
    if (encoder_handle == nullptr) {
        return;  // Safe no-op
    }

    // The encoder handle is actually an rmt_encoder_t*, which has a del callback
    // that will clean up the Rmt5EncoderImpl
    rmt_encoder_handle_t encoder = static_cast<rmt_encoder_handle_t>(encoder_handle);

    // Call the encoder's delete callback (which deletes the Rmt5EncoderImpl)
    if (encoder->del != nullptr) {
        encoder->del(encoder);
    }

    FL_LOG_RMT("RMT5_PERIPH: Encoder deleted successfully");
}

bool Rmt5PeripheralESPImpl::resetEncoder(void* encoder_handle) FL_NO_EXCEPT {
    if (encoder_handle == nullptr) {
        FL_WARN("Rmt5PeripheralESP: Invalid encoder handle (nullptr)");
        return false;
    }

    // The encoder handle is actually an rmt_encoder_t*, which has a reset callback
    rmt_encoder_handle_t encoder = static_cast<rmt_encoder_handle_t>(encoder_handle);

    // Call the encoder's reset callback
    if (encoder->reset == nullptr) {
        FL_WARN("Rmt5PeripheralESP: Encoder has no reset callback");
        return false;
    }

    esp_err_t err = encoder->reset(encoder);
    if (err != ESP_OK) {
        FL_LOG_RMT("RMT5_PERIPH: Failed to reset encoder: " << esp_err_to_name(err));
        return false;
    }

    FL_LOG_RMT("RMT5_PERIPH: Encoder reset successfully");
    return true;
}

} // namespace detail
} // namespace fl

#endif // FASTLED_RMT5
#endif // FL_IS_ESP32
