"""Test the real ESP RMT5 adapter against a minimal host SDK."""

import shutil
import sys
from pathlib import Path

import pytest
from running_process import RunningProcess


ROOT = Path(__file__).resolve().parents[2]
SOURCE = ROOT / "src/platforms/esp/32/drivers/rmt/rmt_5/rmt5_peripheral_esp.cpp.hpp"

# These declarations replace SDK dependencies, not the production implementation.
SDK = r"""
#pragma once
#include <climits>
#include <csetjmp>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstdio>
#include <new>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>
#if TEST_IDF_MAJOR < 6
#define SOC_RMT_GROUPS 1
#define SOC_RMT_TX_CANDIDATES_PER_GROUP 4
#endif
#define FL_IS_ESP32 1
#define FASTLED_RMT5 1
#define FL_NO_EXCEPT noexcept
#define FL_IRAM
#define IRAM_ATTR
#define FASTLED_FORCE_INLINE inline
#define FL_HAS_WARN 0
#define FL_WARN(...) ((void)0)
#define FL_LOG_RMT(...) ((void)0)
#define FL_DBG(...) ((void)0)
#define FL_WARN_ONCE(...) ((void)0)
#define FL_EXTERN_C_BEGIN
#define FL_EXTERN_C_END
#define FL_MEMORY_BARRIER ((void)0)
#define FL_FALLTHROUGH [[fallthrough]]
#define FL_NO_INLINE __attribute__((noinline))
#define SOC_GPIO_PIN_COUNT 40
#define RMT_SIG_OUT0_IDX 81
#define GPIO_IS_VALID_GPIO(pin) ((pin) >= 0 && (pin) < SOC_GPIO_PIN_COUNT)
#define GPIO_FUNC0_OUT_SEL_CFG_REG 0u
#define GPIO_FUNC0_OUT_SEL_M 0x1FFu
#define GPIO_FUNC0_OUT_SEL_S 0
#define GPIO_ENABLE_REG 0x100u
#define GPIO_ENABLE1_REG 0x104u
#define MCU_SEL_M 0x7000u
#define MCU_SEL_S 12
inline uint32_t gpio_registers[256]{};
inline const auto GPIO_PIN_MUX_REG=[] {
    std::array<uint32_t,SOC_GPIO_PIN_COUNT> regs{};
    for (unsigned i=0; i<regs.size(); ++i) regs[i]=0x200u+i*4;
    return regs;
}();
#define REG_READ(reg) (gpio_registers[(reg)/4])
#define REG_GET_FIELD(reg, field) ((REG_READ(reg) & field##_M) >> field##_S)
#define ESP_IDF_VERSION_VAL(a,b,c) ((a)*10000+(b)*100+(c))
#define ESP_IDF_VERSION ESP_IDF_VERSION_VAL(TEST_IDF_MAJOR,1,0)
#define ESP_IDF_VERSION_6_OR_HIGHER (TEST_IDF_MAJOR >= 6)
using esp_err_t = int;
constexpr int ESP_FAIL=-1, ESP_OK=0, ESP_ERR_INVALID_ARG=1, ESP_ERR_TIMEOUT=2, ESP_ERR_INVALID_STATE=3;
constexpr int ESP_LOG_NONE=0, ESP_LOG_WARN=0, RMT_CLK_SRC_DEFAULT=0, MALLOC_CAP_DMA=0;
constexpr int ESP_CACHE_MSYNC_FLAG_DIR_C2M=1, ESP_CACHE_MSYNC_FLAG_UNALIGNED=2;
using TickType_t = unsigned;
using BaseType_t = int;
using UBaseType_t = unsigned;
using StackType_t = uint8_t;
struct StaticTask_t {};
using TaskFunction_t = void (*)(void*);
using TaskHandle_t = void*;
constexpr TickType_t portMAX_DELAY=~0u;
constexpr BaseType_t pdTRUE=1, pdPASS=1;
constexpr unsigned portTICK_PERIOD_MS=10u, configMAX_PRIORITIES=25u;
constexpr int taskSCHEDULER_RUNNING=2;
#define SOC_CPU_CORES_NUM 2
#define configSUPPORT_STATIC_ALLOCATION 1
#define pdMS_TO_TICKS(x) ((x) / 10u)
using esp_ipc_func_t = void (*)(void*);
inline std::atomic<int> fake_current_core{0};
inline std::atomic<int> fake_scheduler_state{taskSCHEDULER_RUNNING};
inline std::atomic<int64_t> fake_time_us{0};
inline int64_t esp_timer_get_time() { return fake_time_us.load(std::memory_order_relaxed); }
inline int xPortGetCoreID() { return fake_current_core.load(std::memory_order_relaxed); }
inline int xTaskGetSchedulerState() { return fake_scheduler_state.load(std::memory_order_relaxed); }
inline void vTaskDelay(TickType_t ticks) {
    fake_time_us.fetch_add(static_cast<int64_t>(ticks) * portTICK_PERIOD_MS * 1000LL,
                           std::memory_order_relaxed);
}
inline std::atomic<int> fake_ipc_calls{0};
inline std::atomic<int> fake_ipc_busy_failures{0};
inline std::atomic<bool> fake_ipc_defer{false};
inline std::atomic<int> fake_last_ipc_core{-1};
inline esp_ipc_func_t fake_pending_ipc_fn=nullptr;
inline void* fake_pending_ipc_arg=nullptr;
inline esp_err_t esp_ipc_call_nonblocking(uint32_t core, esp_ipc_func_t fn, void* arg) {
    fake_last_ipc_core.store(static_cast<int>(core), std::memory_order_relaxed);
    fake_ipc_calls.fetch_add(1, std::memory_order_relaxed);
    int busy = fake_ipc_busy_failures.load(std::memory_order_relaxed);
    while (busy > 0 && !fake_ipc_busy_failures.compare_exchange_weak(busy, busy - 1)) {}
    if (busy > 0) return ESP_FAIL;
    if (fake_ipc_defer.load(std::memory_order_acquire)) {
        fake_pending_ipc_fn = fn;
        fake_pending_ipc_arg = arg;
        return ESP_OK;
    }
    fn(arg);
    return ESP_OK;
}
struct FakeWorker {
    std::mutex m;
    std::condition_variable cv;
    std::jmp_buf exit_jmp{};
    int notifies = 0;
    bool busy = false;
    bool stop = false;
    bool active = false;
    std::thread th;
};
inline FakeWorker fake_workers[SOC_CPU_CORES_NUM];
inline thread_local FakeWorker* tls_worker = nullptr;
inline std::atomic<int> fake_worker_kicks{0};
inline std::atomic<bool> fake_worker_defer{false};
inline TaskHandle_t xTaskCreateStaticPinnedToCore(
    TaskFunction_t fn, const char*, uint32_t, void* arg, UBaseType_t,
    StackType_t*, StaticTask_t*, BaseType_t core) {
    if (core < 0 || core >= SOC_CPU_CORES_NUM) return nullptr;
    FakeWorker& w = fake_workers[core];
    std::lock_guard<std::mutex> lk(w.m);
    w.notifies = 0;
    w.busy = false;
    w.stop = false;
    w.active = true;
    w.th = std::thread([&w, fn, arg]() {
        tls_worker = &w;
        if (setjmp(w.exit_jmp) == 0) {
            fn(arg);
        }
    });
    return &w;
}
inline BaseType_t xTaskNotifyGive(TaskHandle_t handle) {
    fake_worker_kicks.fetch_add(1, std::memory_order_relaxed);
    auto* w = static_cast<FakeWorker*>(handle);
    {
        std::lock_guard<std::mutex> lk(w->m);
        ++w->notifies;
    }
    w->cv.notify_one();
    return pdPASS;
}
inline uint32_t ulTaskNotifyTake(BaseType_t, TickType_t) {
    FakeWorker* w = tls_worker;
    uint32_t count = 0;
    bool should_stop = false;
    {
        std::unique_lock<std::mutex> lk(w->m);
        if (w->busy) {
            w->busy = false;
            w->cv.notify_all();
        }
        w->cv.wait(lk, [&]() {
            return w->stop || (w->notifies > 0 && !fake_worker_defer.load(std::memory_order_acquire));
        });
        if (w->stop) {
            should_stop = true;
        } else {
            count = static_cast<uint32_t>(w->notifies);
            w->notifies = 0;
            w->busy = true;
        }
    }
    if (should_stop) std::longjmp(w->exit_jmp, 1);
    return count;
}
inline void release_fake_workers() {
    fake_worker_defer.store(false, std::memory_order_release);
    for (auto& w : fake_workers) {
        std::unique_lock<std::mutex> lk(w.m);
        if (!w.active) continue;
        w.cv.notify_all();
        w.cv.wait(lk, [&]() { return w.notifies == 0 && !w.busy; });
    }
}
struct FakeWorkerCleanup {
    ~FakeWorkerCleanup() {
        fake_worker_defer.store(false, std::memory_order_release);
        for (auto& w : fake_workers) {
            std::thread to_join;
            {
                std::lock_guard<std::mutex> lk(w.m);
                if (!w.active) continue;
                w.stop = true;
                to_join = std::move(w.th);
                w.active = false;
            }
            w.cv.notify_all();
            if (to_join.joinable()) to_join.join();
        }
    }
};
using gpio_num_t = int;
struct gpio_io_config_t { unsigned sig_out=0, oe=0, fun_sel=0; };
inline esp_err_t gpio_hold_en(gpio_num_t) { return ESP_OK; }
inline esp_err_t gpio_hold_dis(gpio_num_t) { return ESP_OK; }
inline esp_err_t gpio_get_io_config(gpio_num_t, gpio_io_config_t*) { return ESP_ERR_INVALID_ARG; }
struct rmt_channel_t;
using rmt_channel_handle_t = rmt_channel_t*;
struct rmt_tx_done_event_data_t {};
using rmt_tx_done_callback_t = bool (*)(rmt_channel_handle_t,
    const rmt_tx_done_event_data_t*, void*);
struct rmt_tx_event_callbacks_t { rmt_tx_done_callback_t on_trans_done; };
struct rmt_channel_t { rmt_tx_event_callbacks_t callbacks{}; void* context=nullptr; };
struct rmt_tx_channel_config_t {
    int gpio_num, clk_src, intr_priority; unsigned resolution_hz;
    size_t mem_block_symbols, trans_queue_depth;
    struct { unsigned invert_out, with_dma, io_od_mode, io_loop_back; } flags;
};
struct rmt_transmit_config_t { int loop_count; struct { int eot_level; } flags; };
struct rmt_symbol_word_t { unsigned duration0, level0, duration1, level1; };
using rmt_encode_state_t = unsigned;
constexpr unsigned RMT_ENCODING_RESET=0, RMT_ENCODING_COMPLETE=1, RMT_ENCODING_MEM_FULL=2;
struct rmt_encoder_t {
    size_t (*encode)(rmt_encoder_t*, rmt_channel_handle_t, const void*, size_t, rmt_encode_state_t*);
    esp_err_t (*reset)(rmt_encoder_t*);
    esp_err_t (*del)(rmt_encoder_t*);
};
using rmt_encoder_handle_t = rmt_encoder_t*;
struct rmt_bytes_encoder_config_t {
    rmt_symbol_word_t bit0, bit1; struct { int msb_first; } flags;
};
struct rmt_copy_encoder_config_t {};
static bool fail_register=false, fail_delete=false;
static std::atomic<size_t> live_allocations{0};
void* operator new(size_t size) {
    void* result=std::malloc(size);
    if (!result) std::abort();
    live_allocations.fetch_add(1, std::memory_order_relaxed);
    return result;
}
void operator delete(void* value) noexcept {
    if (value) { live_allocations.fetch_sub(1, std::memory_order_relaxed); std::free(value); }
}
void operator delete(void* value, size_t) noexcept { ::operator delete(value); }
inline esp_err_t rmt_new_tx_channel(const rmt_tx_channel_config_t*, rmt_channel_handle_t* out) {
    *out=new rmt_channel_t; return ESP_OK;
}
inline esp_err_t rmt_del_channel(rmt_channel_handle_t channel) {
    if (fail_delete) return ESP_ERR_INVALID_ARG;
    delete channel; return ESP_OK;
}
inline esp_err_t rmt_tx_register_event_callbacks(rmt_channel_handle_t channel,
    const rmt_tx_event_callbacks_t* callbacks, void* context) {
    if (fail_register) return ESP_ERR_INVALID_ARG;
    channel->callbacks=*callbacks; channel->context=context; return ESP_OK;
}
inline esp_err_t rmt_enable(rmt_channel_handle_t) { return ESP_OK; }
inline esp_err_t rmt_disable(rmt_channel_handle_t) { return ESP_OK; }
inline esp_err_t rmt_tx_switch_gpio(rmt_channel_handle_t, gpio_num_t, bool) { return ESP_OK; }
inline esp_err_t rmt_transmit(rmt_channel_handle_t, rmt_encoder_handle_t,
    const void*, size_t, const rmt_transmit_config_t*) { return ESP_OK; }
inline int last_wait_timeout_ms = -1;
inline esp_err_t fake_wait_result = ESP_OK;
inline esp_err_t rmt_tx_wait_all_done(rmt_channel_handle_t, int timeout_ms) {
    last_wait_timeout_ms = timeout_ms;
    return fake_wait_result;
}
inline esp_err_t rmt_new_bytes_encoder(const rmt_bytes_encoder_config_t*, rmt_encoder_handle_t*) {
    return ESP_ERR_INVALID_ARG;
}
inline esp_err_t rmt_new_copy_encoder(const rmt_copy_encoder_config_t*, rmt_encoder_handle_t*) {
    return ESP_ERR_INVALID_ARG;
}
inline esp_err_t rmt_del_encoder(rmt_encoder_handle_t) { return ESP_OK; }
inline esp_err_t esp_cache_msync(void*, size_t, int) { return ESP_OK; }
inline void esp_log_level_set(const char*, int) {}
inline void* heap_caps_aligned_alloc(size_t, size_t size, int) { return std::malloc(size); }
inline void heap_caps_free(void* ptr) { std::free(ptr); }
namespace fl {
using std::array;
constexpr auto memory_order_relaxed = std::memory_order_relaxed;
constexpr auto memory_order_acquire = std::memory_order_acquire;
constexpr auto memory_order_release = std::memory_order_release;
constexpr auto memory_order_acq_rel = std::memory_order_acq_rel;
using u8=uint8_t; using u32=uint32_t; using u64=uint64_t;
using i32=int32_t; using i64=int64_t;
using atomic_int = std::atomic<int>;
using atomic_i32 = std::atomic<i32>;
using atomic_u32 = std::atomic<u32>;
inline void delayMicroseconds(unsigned us) {
    fake_time_us.fetch_add(us, std::memory_order_relaxed);
}
struct ChipsetTiming { u32 T1, T2, T3, RESET; };
template<class T> struct Singleton { static T& instance() { static T value; return value; } };
namespace detail {
using Rmt5TxDoneCallback=bool (*)(void*, const void*, void*);
struct Rmt5ChannelConfig {
    int gpio_num=1; u32 resolution_hz=10000000;
    size_t mem_block_symbols=64, trans_queue_depth=1;
    bool invert_out=false, with_dma=false; int intr_priority=0;
};
class IRMT5Peripheral {
public:
    enum class PinRebindResult : u8 { Failed, Disabled, Rebound };
};
class Rmt5PeripheralESP : public IRMT5Peripheral {
public:
    static Rmt5PeripheralESP& instance() noexcept;
    virtual ~Rmt5PeripheralESP();
    static constexpr u32 kPinRoutingUnknown=~0u;
    virtual bool createTxChannel(const Rmt5ChannelConfig&, void**) noexcept=0;
    virtual bool deleteChannel(void*) noexcept=0;
    virtual bool enableChannel(void*) noexcept=0;
    virtual bool disableChannel(void*) noexcept=0;
    virtual bool transmit(void*, void*, const u8*, size_t) noexcept=0;
    virtual bool waitAllDone(void*, u32) noexcept=0;
    virtual bool isIsrHandoffComplete(void*) noexcept=0;
    virtual void* createEncoder(const ChipsetTiming&, u32) noexcept=0;
    virtual void deleteEncoder(void*) noexcept=0;
    virtual bool resetEncoder(void*) noexcept=0;
    virtual bool registerTxCallback(void*, Rmt5TxDoneCallback, void*) noexcept=0;
    virtual void configureLogging() noexcept=0;
    virtual bool syncCache(void*, size_t) noexcept=0;
    virtual u8* allocateDmaBuffer(size_t) noexcept=0;
    virtual void freeDmaBuffer(u8*) noexcept=0;
    virtual u32 getPinRouting(int) noexcept=0;
    virtual bool isPinRoutingCurrent(int, u32) noexcept=0;
    virtual PinRebindResult rebindTxPin(void*, int) noexcept=0;
    virtual void holdPin(int, bool) noexcept=0;
};
}
}
"""

HARNESS = r"""
#define REQUIRE(condition) do { if (!(condition)) { \
    std::fprintf(stderr, "line %d: %s (live allocations: %zu)\n", \
        __LINE__, #condition, live_allocations.load()); return 1; } } while (false)
struct CallbackState { int calls=0; void* channel=nullptr; const void* event=nullptr; };
bool onDone(void* channel, const void* event, void* context) {
    auto& state=*static_cast<CallbackState*>(context);
    ++state.calls; state.channel=channel; state.event=event; return true;
}
bool fire(void* handle, const rmt_tx_done_event_data_t& event) {
    auto* channel=static_cast<rmt_channel_handle_t>(handle);
    return channel->callbacks.on_trans_done(channel, &event, channel->context);
}
int main(int argc, char**) {
    FakeWorkerCleanup worker_cleanup;
    fl::detail::Rmt5PeripheralESPImpl peripheral;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5,5,0)
    gpio_registers[7]=0x1AB;
    gpio_registers[GPIO_ENABLE_REG/4]=1u<<7;
    gpio_registers[GPIO_PIN_MUX_REG[7]/4]=3u<<MCU_SEL_S;
    const auto routing=peripheral.getPinRouting(7);
    REQUIRE(routing==0x003101ABu);
    REQUIRE(peripheral.isPinRoutingCurrent(7,routing));
    gpio_registers[GPIO_ENABLE_REG/4]=0;
    REQUIRE(!peripheral.isPinRoutingCurrent(7,routing));
    gpio_registers[GPIO_ENABLE_REG/4]=1u<<7;
    gpio_registers[GPIO_PIN_MUX_REG[7]/4]=4u<<MCU_SEL_S;
    REQUIRE(!peripheral.isPinRoutingCurrent(7,routing));
    gpio_registers[GPIO_PIN_MUX_REG[7]/4]=3u<<MCU_SEL_S;
    gpio_registers[7]^=1;
    REQUIRE(!peripheral.isPinRoutingCurrent(7,routing));
    gpio_registers[35]=5;
    gpio_registers[GPIO_ENABLE1_REG/4]=1u<<3;
    REQUIRE(peripheral.getPinRouting(35)==0x10005u);
#else
    // Too old to move a channel, so the routing is not reported. A pin still
    // counts as the driver's only while it is an output for an RMT signal.
    const auto unknown=peripheral.getPinRouting(7);
    REQUIRE(unknown==~0u);
    gpio_registers[GPIO_ENABLE_REG/4]=1u<<7;
    for (unsigned signal : {80u, 81u, 84u, 85u, 256u}) {
        gpio_registers[7]=signal;
        REQUIRE(peripheral.isPinRoutingCurrent(7,unknown)==(signal==81 || signal==84));
    }
    gpio_registers[7]=81;
    gpio_registers[GPIO_ENABLE_REG/4]=0;
    REQUIRE(!peripheral.isPinRoutingCurrent(7,unknown));
    REQUIRE(!peripheral.isPinRoutingCurrent(-1,unknown));
#endif
    REQUIRE(peripheral.getPinRouting(-1)==~0u);
    REQUIRE(peripheral.getPinRouting(SOC_GPIO_PIN_COUNT)==~0u);
    fl::detail::Rmt5ChannelConfig config;
    CallbackState first, second;
    rmt_tx_done_event_data_t event;
    const size_t initial=live_allocations;
    void* handle=nullptr;
    REQUIRE(peripheral.createTxChannel(config, &handle));
    if (argc==6) {
        REQUIRE(peripheral.waitAllDone(handle, 100));
        REQUIRE(last_wait_timeout_ms==100);
        REQUIRE(peripheral.waitAllDone(handle, 0));
        REQUIRE(last_wait_timeout_ms==0);
        REQUIRE(peripheral.waitAllDone(handle, UINT32_MAX));
        REQUIRE(last_wait_timeout_ms==INT_MAX);
        REQUIRE(peripheral.deleteChannel(handle));
        return 0;
    }
    if (argc==7) {
        // Cross-core quiesce ordering, bounded timeout, and both IPC paths.
        rmt_encoder_t dummy_enc{};
        const fl::u8 payload[1] = {0x55};
        // Register callback on core 1 while the ISR will run on core 0.
        fake_current_core.store(1);
        REQUIRE(peripheral.registerTxCallback(handle, onDone, &first));

        // Submit a transmission; SDK completion has NOT been observed yet.
        REQUIRE(peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));

        // Early quiesce requests before waitAllDone() must be rejected without
        // advancing quiesce state or scheduling cross-core work.
        REQUIRE(!peripheral.disableChannel(handle));
        REQUIRE(peripheral.rebindTxPin(handle, 5) ==
                fl::detail::IRMT5Peripheral::PinRebindResult::Failed);
        REQUIRE(fake_ipc_calls.load() == 0);
        REQUIRE(fake_worker_kicks.load() == 0);

        // Failed rmt_tx_wait_all_done() must also not trigger quiesce work.
        fake_wait_result = ESP_ERR_TIMEOUT;
        REQUIRE(!peripheral.waitAllDone(handle, 5));
        REQUIRE(fake_ipc_calls.load() == 0);
        REQUIRE(fake_worker_kicks.load() == 0);

        // SDK completion posted on core 1 BEFORE txDoneCallbackWrapper runs on core 0:
        // waitAllDone() must not accept a barrier against the registration core.
        fake_wait_result = ESP_OK;
        REQUIRE(!peripheral.waitAllDone(handle, 0));
        REQUIRE(fake_ipc_calls.load() == 0);
        REQUIRE(fake_worker_kicks.load() == 0);

        // Now the ISR callback runs on core 0 and reports isr_core = 0.
        fake_current_core.store(0);
        REQUIRE(fire(handle, event));
        fake_current_core.store(1);

        // SDK wait succeeds, but cross-core task execution is deferred.
        fake_ipc_defer.store(true);
        fake_ipc_busy_failures.store(1);
        fake_worker_defer.store(true);

        // Zero-timeout poll must be strictly non-blocking (no time advance).
        const int64_t t_poll = fake_time_us.load();
        REQUIRE(!peripheral.waitAllDone(handle, 0));
        REQUIRE(fake_time_us.load() == t_poll);
#if FL_RMT5_HAS_NONBLOCKING_IPC
        REQUIRE(fake_ipc_calls.load() >= 1);
        REQUIRE(fake_last_ipc_core.load() == 0);
#else
        REQUIRE(fake_worker_kicks.load() >= 1);
#endif

        // Positive timeout must return false once the remaining deadline expires.
        const int64_t t_before = fake_time_us.load();
        REQUIRE(!peripheral.waitAllDone(handle, 5));
        const int64_t elapsed = fake_time_us.load() - t_before;
        REQUIRE(elapsed == 5000);
        REQUIRE(!peripheral.disableChannel(handle));
        REQUIRE(!peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));

        // Complete the deferred cross-core barrier on core 0.
#if FL_RMT5_HAS_NONBLOCKING_IPC
        REQUIRE(fake_pending_ipc_fn != nullptr);
        fake_ipc_defer.store(false);
        fake_pending_ipc_fn(fake_pending_ipc_arg);
        fake_pending_ipc_fn = nullptr;
        fake_pending_ipc_arg = nullptr;
#else
        release_fake_workers();
#endif

        // Now zero-timeout poll, disable, rebind (IDF >= 5.5), and next TX succeed.
        REQUIRE(peripheral.waitAllDone(handle, 0));
        REQUIRE(peripheral.disableChannel(handle));
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5,5,0)
        REQUIRE(peripheral.rebindTxPin(handle, 5) ==
                fl::detail::IRMT5Peripheral::PinRebindResult::Rebound);
#endif
        // Two pipelined submissions on an enabled channel both succeed and are
        // both covered by waitAllDone().
        REQUIRE(peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));
        REQUIRE(peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));
        fake_current_core.store(0);
        REQUIRE(fire(handle, event));
        fake_current_core.store(1);
        REQUIRE(!peripheral.waitAllDone(handle, 0));
        fake_current_core.store(0);
        REQUIRE(fire(handle, event));
        fake_current_core.store(1);
#if !FL_RMT5_HAS_NONBLOCKING_IPC
        (void)peripheral.waitAllDone(handle, 0);
        release_fake_workers();
#endif
        REQUIRE(peripheral.waitAllDone(handle, 5));
        REQUIRE(peripheral.deleteChannel(handle));
        return 0;
    }
    if (argc==8) {
        // Same-core ISR handoff fast path (#5356): when the ISR ran on the
        // same core as poll() and covered all submitted TXs, isIsrHandoffComplete()
        // returns true and advances tx_done_seq/quiesce_ack without rmt_tx_wait_all_done
        // or cross-core IPC. Pipelined incomplete TXs and cross-core ISRs still return false.
        rmt_encoder_t dummy_enc{};
        const fl::u8 payload[1] = {0x55};
        fake_current_core.store(1);
        REQUIRE(peripheral.registerTxCallback(handle, onDone, &first));

        // Submit 1 TX on core 1; before callback fires, handoff is not complete.
        REQUIRE(peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));
        REQUIRE(!peripheral.isIsrHandoffComplete(handle));

        // Callback runs on same core (1): isIsrHandoffComplete() succeeds with
        // 0 rmt_tx_wait_all_done calls, 0 IPC calls, and 0 worker kicks.
        last_wait_timeout_ms = -1;
        REQUIRE(fire(handle, event));
        REQUIRE(peripheral.isIsrHandoffComplete(handle));
        REQUIRE(last_wait_timeout_ms == -1);
        REQUIRE(fake_ipc_calls.load() == 0);
        REQUIRE(fake_worker_kicks.load() == 0);

        // Subsequent disable, rebind (IDF >= 5.5), and transmit all see quiesced state.
        REQUIRE(peripheral.disableChannel(handle));
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5,5,0)
        REQUIRE(peripheral.rebindTxPin(handle, 5) ==
                fl::detail::IRMT5Peripheral::PinRebindResult::Rebound);
#endif
        // Pipelined TXs: 2 submits, 1 callback -> still incomplete until 2nd fires.
        REQUIRE(peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));
        REQUIRE(peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));
        REQUIRE(fire(handle, event));
        REQUIRE(!peripheral.isIsrHandoffComplete(handle));
        REQUIRE(fire(handle, event));
        REQUIRE(peripheral.isIsrHandoffComplete(handle));

        // Cross-core ISR (core 0) polled from core 1 must return false so caller
        // falls back to waitAllDone() + cross-core quiesce.
        REQUIRE(peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));
        fake_current_core.store(0);
        REQUIRE(fire(handle, event));
        fake_current_core.store(1);
        REQUIRE(!peripheral.isIsrHandoffComplete(handle));

        // Same-core waitAllDone() must not burn a hardcoded delay or schedule IPC.
#if !FL_RMT5_HAS_NONBLOCKING_IPC
        (void)peripheral.waitAllDone(handle, 0);
        release_fake_workers();
#endif
        REQUIRE(peripheral.waitAllDone(handle, 5));
        REQUIRE(peripheral.transmit(handle, &dummy_enc, payload, sizeof(payload)));
        REQUIRE(fire(handle, event));
        const int64_t t_before_wait = fake_time_us.load();
        const int ipc_before = fake_ipc_calls.load();
        REQUIRE(peripheral.waitAllDone(handle, 100));
        REQUIRE(fake_time_us.load() == t_before_wait);
        REQUIRE(fake_ipc_calls.load() == ipc_before);

        REQUIRE(peripheral.deleteChannel(handle));
        return 0;
    }
    REQUIRE(peripheral.registerTxCallback(handle, onDone, &first));
    REQUIRE(fire(handle, event));
    REQUIRE(first.calls==1 && first.channel==handle && first.event==&event);
    if (argc==2) {
        // Failed SDK registration must keep the previously installed context alive.
        fail_register=true;
        REQUIRE(!peripheral.registerTxCallback(handle, onDone, &second));
        fail_register=false;
        REQUIRE(fire(handle, event));
        REQUIRE(first.calls==2 && second.calls==0);
    } else if (argc==3) {
        const size_t registered=live_allocations;
        for (int i=0; i<100; ++i) {
            REQUIRE(peripheral.registerTxCallback(handle, onDone, &second));
            REQUIRE(fire(handle, event));
        }
        REQUIRE(first.calls==1 && second.calls==100);
        REQUIRE(live_allocations==registered);
    } else if (argc==4) {
        const size_t registered=live_allocations;
        fail_delete=true;
        REQUIRE(!peripheral.deleteChannel(handle));
        REQUIRE(live_allocations==registered);
        REQUIRE(fire(handle, event));
        REQUIRE(first.calls==2);
        fail_delete=false;
    }
    if (argc==5) {
        void* others[3]{};
        CallbackState states[3];
        for (int i=0; i<3; ++i) {
            REQUIRE(peripheral.createTxChannel(config, &others[i]));
            REQUIRE(peripheral.registerTxCallback(others[i], onDone, &states[i]));
        }
        // Replacement must work even when every hardware callback slot is in use.
        REQUIRE(peripheral.registerTxCallback(handle, onDone, &second));
        REQUIRE(fire(handle, event));
        REQUIRE(second.calls==1);
        // Release channels out of order while the remaining callbacks stay live.
        REQUIRE(peripheral.deleteChannel(others[0]));
        REQUIRE(fire(others[1], event));
        REQUIRE(fire(others[2], event));
        REQUIRE(peripheral.deleteChannel(handle));
        REQUIRE(fire(others[1], event));
        REQUIRE(fire(others[2], event));
        REQUIRE(peripheral.deleteChannel(others[1]));
        REQUIRE(fire(others[2], event));
        REQUIRE(peripheral.deleteChannel(others[2]));
        REQUIRE(states[1].calls==2 && states[2].calls==3);
        REQUIRE(peripheral.createTxChannel(config, &handle));
        REQUIRE(peripheral.registerTxCallback(handle, onDone, &first));
    }
    REQUIRE(peripheral.deleteChannel(handle));
    REQUIRE(live_allocations==initial);
    for (int i=0; i<1000; ++i) {
        config.gpio_num=1+(i%2);
        REQUIRE(peripheral.createTxChannel(config, &handle));
        REQUIRE(peripheral.registerTxCallback(handle, onDone, &first));
        REQUIRE(fire(handle, event));
        REQUIRE(peripheral.deleteChannel(handle));
        REQUIRE(live_allocations==initial);
    }
    return 0;
}
"""


@pytest.fixture(
    scope="module",
    params=[(5, True), (5, False), (6, True)],
    ids=["idf5-ipc", "idf5-fallback", "idf6-ipc"],
)
def callback_binary(
    tmp_path_factory: pytest.TempPathFactory, request: pytest.FixtureRequest
) -> Path:
    idf_major, has_nonblocking_ipc = request.param
    compiler = shutil.which("clang++") or shutil.which("g++")
    if compiler is None:
        pytest.skip("host C++ compiler unavailable")
    directory = tmp_path_factory.mktemp("rmt5-callbacks")
    (directory / "sdk.h").write_text(SDK, encoding="utf-8")
    # Every production include is satisfied by the fake SDK except newly added
    # FastLED headers, which resolve through the real source include directory.
    headers = [
        "platforms/is_platform.h",
        "platforms/esp/32/feature_flags/enabled.h",
        "platforms/esp/esp_version.h",
        "platforms/esp/32/drivers/rmt/rmt_5/rmt5_peripheral_esp.h",
        "platforms/memory_barrier.h",
        "fl/chipsets/led_timing.h",
        "fl/system/delay.h",
        "fl/log/log.h",
        "fl/stl/bit_cast.h",
        "fl/stl/compiler_control.h",
        "fl/stl/noexcept.h",
        "fl/stl/array.h",
        "fl/stl/atomic.h",
        "driver/gpio.h",
        "driver/rmt_tx.h",
        "esp_cache.h",
        "esp_heap_caps.h",
        "esp_log.h",
        "esp_timer.h",
        "freertos/FreeRTOS.h",
        "freertos/task.h",
        "esp_rom_gpio.h",
        "soc/gpio_sig_map.h",
        "soc/soc_caps.h",
        "soc/gpio_reg.h",
        "soc/gpio_periph.h",
        "soc/io_mux_reg.h",
        "platforms/esp/esp_cache_compat.h",
    ]
    if has_nonblocking_ipc:
        headers.append("esp_private/esp_ipc.h")
    for name in headers:
        path = directory / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('#include "sdk.h"\n', encoding="utf-8")
    hal = directory / "hal/rmt_ll.h"
    hal.parent.mkdir(parents=True, exist_ok=True)
    hal.write_text(
        "#define RMT_LL_INST_NUM 1\n#define RMT_LL_TX_CANDIDATES_PER_INST 4\n",
        encoding="utf-8",
    )
    source = directory / "main.cpp"
    source.write_text(f'#include "{SOURCE}"\n' + HARNESS, encoding="utf-8")
    binary = directory / "callbacks.exe"
    cmd = [
        compiler,
        "-std=c++17",
        "-O0",
        f"-DTEST_IDF_MAJOR={idf_major}",
        "-I",
        str(directory),
        "-I",
        str(ROOT / "src"),
        str(source),
        "-o",
        str(binary),
    ]
    if sys.platform != "win32":
        cmd.append("-pthread")
    result = RunningProcess.run(
        cmd,
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        check=False,
        timeout=60,
    )
    assert result.returncode == 0, result.stdout
    return binary


@pytest.mark.parametrize(
    "scenario",
    [
        "recreate",
        "register-failure",
        "replace",
        "delete-failure",
        "multiple-channels",
        "wait-timeout",
        "cross-core-quiesce",
        "same-core-handoff",
    ],
)
def test_rmt5_peripheral(callback_binary: Path, scenario: str) -> None:
    count = [
        "recreate",
        "register-failure",
        "replace",
        "delete-failure",
        "multiple-channels",
        "wait-timeout",
        "cross-core-quiesce",
        "same-core-handoff",
    ].index(scenario)
    result = RunningProcess.run(
        [str(callback_binary), *(["scenario"] * count)],
        capture_output=True,
        encoding="utf-8",
        errors="replace",
        check=False,
        timeout=30,
    )
    assert result.returncode == 0, f"{scenario}: {result.stdout}"
