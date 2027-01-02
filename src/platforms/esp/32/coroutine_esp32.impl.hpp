#pragma once

// IWYU pragma: private

/// @file coroutine_esp32.impl.hpp
/// @brief ESP32 coroutine infrastructure — declarations and implementations
///
/// Contains FreeRTOS-based coroutine runtime, task coroutine class,
/// factory function, and exitCurrent.

#include "platforms/esp/is_esp.h"
#include "platforms/esp/esp_version.h"

#ifdef FL_IS_ESP32

// IWYU pragma: begin_keep
#include "platforms/coroutine_runtime.h"
#include "platforms/coroutine.h"
#include "platforms/esp/32/feature_flags/enabled.h"
#include "fl/stl/string.h"
#include "fl/stl/functional.h"
#include "fl/stl/atomic.h"
#include "fl/stl/unique_ptr.h"
#include "fl/stl/singleton.h"
#include "fl/log/log.h"
// IWYU pragma: end_keep

FL_EXTERN_C_BEGIN
// IWYU pragma: begin_keep
#include "freertos/FreeRTOS.h"
// IWYU pragma: end_keep
// IWYU pragma: begin_keep
#include "freertos/task.h"
// IWYU pragma: end_keep
// IWYU pragma: begin_keep
#include "fl/stl/noexcept.h"
// IWYU pragma: end_keep
// IWYU pragma: begin_keep
#include "soc/soc_caps.h"
// IWYU pragma: end_keep
FL_EXTERN_C_END

namespace fl {
namespace platforms {

//=============================================================================
// Coroutine Runtime — yields to FreeRTOS scheduler
//=============================================================================

class CoroutineRuntimeEsp32 : public ICoroutineRuntime {
public:
    void pumpCoroutines(fl::u32 us) FL_NO_EXCEPT override {
        // Convert microseconds to ticks. On a 1 kHz tick rate 1 tick ≈ 1 ms;
        // on 100 Hz it's 10 ms.
        const fl::u32 tick_period_us = 1000000u / configTICK_RATE_HZ;
        fl::u32 ticks = us / tick_period_us;

        if (us == 0) {
            // Caller explicitly asked for no delay — just yield among
            // equal/higher priority tasks.
            taskYIELD();
            return;
        }

        // Caller asked for a non-zero wait. Round UP to at least 1 tick so
        // that lower-priority tasks (e.g. lwIP/WiFi) actually get CPU time.
        // Otherwise, on default ESP-IDF tick rates (100 Hz, tick_period_us
        // = 10 000) a sub-tick request such as pumpCoroutines(1000) would
        // truncate to ticks == 0 and degenerate into taskYIELD(), which
        // does NOT yield to lower-priority tasks. That regression was the
        // root cause of websocket starvation on ESP32-S3 I2S wait loops
        // (see https://github.com/FastLED/FastLED/issues/2254, Issue 1).
        if (ticks == 0) {
            ticks = 1;
        }
        vTaskDelay(ticks);
    }

};

//=============================================================================
// Task Coroutine — direct FreeRTOS tasks
//=============================================================================

/// @brief ESP32 task coroutine using direct FreeRTOS tasks
class TaskCoroutineESP32 : public ICoroutineTask {
public:
    static TaskCoroutinePtr create(fl::string name,
                                    TaskFunction function,
                                    size_t stack_size = 4096,
                                    u8 priority = 5,
                                    int core_id = -1) FL_NO_EXCEPT;

    ~TaskCoroutineESP32() override;

    void stop() FL_NO_EXCEPT override;
    bool isRunning() const FL_NO_EXCEPT override;

private:
    TaskCoroutineESP32() = default;

    static void task_entry(void* param) FL_NO_EXCEPT;

    fl::string mName;
    TaskFunction mFunction;
    TaskHandle_t mTask = nullptr;
    fl::atomic<bool> mCompleted{false};
    fl::atomic<bool> mShouldStop{false};
};

//=============================================================================
// Coroutine Runtime singleton
//=============================================================================

ICoroutineRuntime& ICoroutineRuntime::instance() FL_NO_EXCEPT {
    return fl::Singleton<CoroutineRuntimeEsp32>::instance();
}

//=============================================================================
// FreeRTOS task entry — runs user function, marks completed
//=============================================================================

void TaskCoroutineESP32::task_entry(void* param) FL_NO_EXCEPT {
    auto* self = static_cast<TaskCoroutineESP32*>(param);
    if (self->mFunction) {
        self->mFunction();
    }
    self->mCompleted.store(true);
    // Block forever — task will be deleted by the destructor or stop()
    while (true) {
        vTaskDelay(portMAX_DELAY);
    }
}

//=============================================================================
// TaskCoroutineESP32 Implementation
//=============================================================================

static constexpr size_t kMinStackSize = 2048;

TaskCoroutinePtr TaskCoroutineESP32::create(
        fl::string name,
        TaskFunction function,
        size_t stack_size,
        u8 priority,
        int core_id) FL_NO_EXCEPT {
    if (stack_size < kMinStackSize) {
        stack_size = kMinStackSize;
    }

    // Resolve requested core_id against platform capabilities. An out-of-range
    // or negative value is silently downgraded to tskNO_AFFINITY — the caller's
    // task still runs, just without affinity. This matches the existing
    // behaviour where every caller was implicitly tskNO_AFFINITY.
    BaseType_t affinity = tskNO_AFFINITY;
    if (core_id >= 0 && core_id < FL_CPU_CORES) {
        affinity = static_cast<BaseType_t>(core_id);
    }

    TaskCoroutinePtr task(new TaskCoroutineESP32());  // ok bare allocation
    auto* impl = static_cast<TaskCoroutineESP32*>(task.get());
    impl->mName = fl::move(name);
    impl->mFunction = fl::move(function);

    // FreeRTOS may finish deleting a task later, from the idle task of the core
    // it last ran on. Let it own the stack and TCB (both in internal RAM), so
    // stop() cannot free them too early.
    if (xTaskCreatePinnedToCore(task_entry, impl->mName.c_str(), stack_size,
                                impl, tskIDLE_PRIORITY + priority,
                                &impl->mTask, affinity) != pdPASS) {
        impl->mTask = nullptr;
    }

    if (!impl->mTask) {
        FL_WARN("TaskCoroutineESP32: Failed to create FreeRTOS task for '" << impl->mName << "'");
        task.reset();
        return nullptr;
    }

    return task;
}

TaskCoroutineESP32::~TaskCoroutineESP32() {
    stop();
}

void TaskCoroutineESP32::stop() FL_NO_EXCEPT {
    if (!mTask) return;
    mShouldStop.store(true);
    if (mTask != xTaskGetCurrentTaskHandle()) {
        // It may be executing on the other core right now. Get it off the CPU
        // before its stack and this object are freed.
        vTaskSuspend(mTask);
        while (eTaskGetState(mTask) == eRunning) {
            vTaskDelay(1);
        }
    }
    vTaskDelete(mTask);
    mTask = nullptr;
    mCompleted.store(true);
}

bool TaskCoroutineESP32::isRunning() const FL_NO_EXCEPT {
    return !mCompleted.load();
}

//=============================================================================
// Factory function — wired into platforms/coroutine.impl.cpp.hpp dispatch
//=============================================================================

TaskCoroutinePtr createTaskCoroutine(fl::string name,
                                      ICoroutineTask::TaskFunction function,
                                      size_t stack_size,
                                      u8 priority,
                                      int core_id) FL_NO_EXCEPT {
    return TaskCoroutineESP32::create(fl::move(name), fl::move(function),
                                      stack_size, priority, core_id);
}

//=============================================================================
// Static exitCurrent — park the current FreeRTOS task
//=============================================================================

void ICoroutineTask::exitCurrent() FL_NO_EXCEPT {
    // Stay deletable: stop() still holds this task's handle, and would use
    // freed memory if the task deleted itself here.
    while (true) {
        vTaskDelay(portMAX_DELAY);
    }
}

} // namespace platforms
} // namespace fl

#endif // FL_IS_ESP32
