#pragma once

// IWYU pragma: private

/// @file platforms/arm/nrf52/coroutine_nrf52.impl.hpp
/// @brief Nordic nRF52 FreeRTOS coroutine backend (#5917).
///
/// Adafruit / Seeed nRF52 cores run FreeRTOS (with `xTaskCreate`, `vTaskDelay`,
/// `vTaskDelete`). When FreeRTOS headers are present, back `fl::task::coroutine`
/// with real FreeRTOS tasks; on non-FreeRTOS cores (e.g. Mbed), fall back to
/// the null coroutine implementation so compilation stays clean.

#include "platforms/arm/nrf52/is_nrf52.h"
#include "fl/stl/has_include.h"

#if defined(FL_IS_NRF52)

#if FL_HAS_INCLUDE("FreeRTOS.h")

// IWYU pragma: begin_keep
#include "platforms/coroutine_runtime.h"
#include "platforms/coroutine.h"
#include "fl/stl/string.h"
#include "fl/stl/functional.h"
#include "fl/stl/atomic.h"
#include "fl/stl/singleton.h"
#include "fl/log/log.h"
#include "fl/stl/noexcept.h"
// IWYU pragma: end_keep

FL_EXTERN_C_BEGIN
// IWYU pragma: begin_keep
#include <FreeRTOS.h>
#include <task.h>
// IWYU pragma: end_keep
FL_EXTERN_C_END

namespace fl {
namespace platforms {

class CoroutineRuntimeNrf52 : public ICoroutineRuntime {
public:
    void pumpCoroutines(fl::u32 us) FL_NO_EXCEPT override {
        if (us == 0) {
            taskYIELD();
            return;
        }
        const fl::u32 tick_period_us = 1000000u / configTICK_RATE_HZ;
        fl::u32 ticks = (tick_period_us > 0) ? (us / tick_period_us) : 1u;
        if (ticks == 0) {
            ticks = 1u;
        }
        vTaskDelay(ticks);
    }
};

class TaskCoroutineNrf52 : public ICoroutineTask {
public:
    static TaskCoroutinePtr create(fl::string name,
                                   TaskFunction function,
                                   size_t stack_size = 4096,
                                   u8 priority = 1,
                                   int core_id = -1) FL_NO_EXCEPT {
        (void)core_id;  // nRF52 is single-core Cortex-M4F

        // Standard FreeRTOS xTaskCreate takes stack depth in StackType_t words
        // (4 bytes/word on Cortex-M4), unlike ESP-IDF's byte-sized variant.
        size_t stack_words = (stack_size + sizeof(StackType_t) - 1) / sizeof(StackType_t);
        constexpr size_t kMinStackWords = 512;   // 2 KB minimum
        constexpr size_t kMaxStackWords = 2048;  // 8 KB max on 232 KB SRAM
        if (stack_words < kMinStackWords) {
            stack_words = kMinStackWords;
        } else if (stack_words > kMaxStackWords) {
            FL_WARN("TaskCoroutineNrf52: Requested stack (" << stack_size
                    << " bytes) exceeds nRF52 limit (" << (kMaxStackWords * sizeof(StackType_t))
                    << " bytes)");
            return nullptr;
        }

        // Clamp priority below TinyUSB CDC task (priority 3 on Adafruit/Seeed)
        // and within configMAX_PRIORITIES so coroutines never starve USB RPC.
        UBaseType_t max_prio = (configMAX_PRIORITIES > 2) ? (configMAX_PRIORITIES - 2) : 1;
        UBaseType_t prio = (priority < 1) ? 1 : static_cast<UBaseType_t>(priority);
        if (prio > max_prio) {
            prio = max_prio;
        }

        TaskCoroutinePtr task(new TaskCoroutineNrf52());  // ok bare allocation
        auto* impl = static_cast<TaskCoroutineNrf52*>(task.get());
        impl->mName = fl::move(name);
        impl->mFunction = fl::move(function);

        if (!registerActive(impl)) {
            FL_WARN("TaskCoroutineNrf52: Active task tracking table full");
            task.reset();
            return nullptr;
        }

        BaseType_t rc = xTaskCreate(
            task_entry,
            impl->mName.c_str(),
            static_cast<configSTACK_DEPTH_TYPE>(stack_words),
            impl,
            tskIDLE_PRIORITY + prio,
            &impl->mTask);
        if (rc != pdPASS || !impl->mTask) {
            FL_WARN("TaskCoroutineNrf52: Failed to create FreeRTOS task '" << impl->mName << "'");
            taskENTER_CRITICAL();
            impl->mTask = nullptr;
            unregisterActiveLocked(impl);
            taskEXIT_CRITICAL();
            task.reset();
            return nullptr;
        }
        return task;
    }

    ~TaskCoroutineNrf52() override {
        stop();
    }

    void stop() FL_NO_EXCEPT override {
        TaskHandle_t handle = nullptr;
        taskENTER_CRITICAL();
        handle = mTask;
        mTask = nullptr;
        mShouldStop.store(true);
        mCompleted.store(true);
        unregisterActiveLocked(this);
        taskEXIT_CRITICAL();
        if (handle) {
            vTaskDelete(handle);
        }
    }

    bool isRunning() const FL_NO_EXCEPT override {
        return !mCompleted.load();
    }

    static void markCurrentTaskExiting() FL_NO_EXCEPT {
        TaskHandle_t current = xTaskGetCurrentTaskHandle();
        taskENTER_CRITICAL();
        for (size_t i = 0; i < kMaxTrackedTasks; ++i) {
            TaskCoroutineNrf52* inst = sActiveTasks[i];
            if (inst && inst->mTask == current) {
                inst->mTask = nullptr;
                inst->mCompleted.store(true);
                sActiveTasks[i] = nullptr;
                break;
            }
        }
        taskEXIT_CRITICAL();
    }

private:
    static constexpr size_t kMaxTrackedTasks = 16;
    static TaskCoroutineNrf52* sActiveTasks[kMaxTrackedTasks];

    static bool registerActive(TaskCoroutineNrf52* inst) FL_NO_EXCEPT {
        bool ok = false;
        taskENTER_CRITICAL();
        for (size_t i = 0; i < kMaxTrackedTasks; ++i) {
            if (sActiveTasks[i] == nullptr) {
                sActiveTasks[i] = inst;
                ok = true;
                break;
            }
        }
        taskEXIT_CRITICAL();
        return ok;
    }

    static void unregisterActiveLocked(TaskCoroutineNrf52* inst) FL_NO_EXCEPT {
        for (size_t i = 0; i < kMaxTrackedTasks; ++i) {
            if (sActiveTasks[i] == inst) {
                sActiveTasks[i] = nullptr;
                break;
            }
        }
    }

    TaskCoroutineNrf52() = default;

    static void task_entry(void* param) FL_NO_EXCEPT {
        auto* self = static_cast<TaskCoroutineNrf52*>(param);
        if (self->mFunction) {
            self->mFunction();
        }
        self->mCompleted.store(true);
        // Wait for destructor/stop() to delete this task cleanly.
        while (true) {
            vTaskDelay(portMAX_DELAY);
        }
    }

    fl::string mName;
    TaskFunction mFunction;
    TaskHandle_t mTask = nullptr;
    fl::atomic<bool> mCompleted{false};
    fl::atomic<bool> mShouldStop{false};
};

TaskCoroutineNrf52* TaskCoroutineNrf52::sActiveTasks[TaskCoroutineNrf52::kMaxTrackedTasks] = {};

ICoroutineRuntime& ICoroutineRuntime::instance() FL_NO_EXCEPT {
    return fl::Singleton<CoroutineRuntimeNrf52>::instance();
}

TaskCoroutinePtr createTaskCoroutine(fl::string name,
                                     ICoroutineTask::TaskFunction function,
                                     size_t stack_size,
                                     u8 priority,
                                     int core_id) FL_NO_EXCEPT {
    return TaskCoroutineNrf52::create(fl::move(name), fl::move(function),
                                      stack_size, priority, core_id);
}

void ICoroutineTask::exitCurrent() FL_NO_EXCEPT {
    TaskCoroutineNrf52::markCurrentTaskExiting();
    vTaskDelete(nullptr);
    while (true) {}
}

}  // namespace platforms
}  // namespace fl

#endif  // FL_HAS_INCLUDE(<FreeRTOS.h>)

#endif  // FL_IS_NRF52
