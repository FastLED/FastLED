/*
  FastLED — Stub/WASM ISR Implementation
  ---------------------------------------
  Host-based implementation of the cross-platform ISR API using POSIX threads.
  Used for testing, host simulation, WASM, and platforms without hardware timers.

  License: MIT (FastLED)
*/

#pragma once

// IWYU pragma: private
#include "platforms/wasm/is_wasm.h"

// Only compile this implementation for stub/host/WASM platform builds
#if defined(STUB_PLATFORM) || defined(FASTLED_STUB_IMPL) || defined(FL_IS_WASM)

#include "fl/stl/isr/handler.h"
#include "fl/stl/unique_ptr.h"
#include "fl/stl/move.h"
#include "fl/stl/atomic.h"
#include "fl/stl/vector.h"
#include "fl/stl/mutex.h"
#include "fl/stl/condition_variable.h"
#include "fl/stl/limits.h"
#include "fl/stl/singleton.h"

#include "fl/stl/thread.h"
#include "fl/stl/chrono.h"
#include <chrono>  // IWYU pragma: keep — std::chrono::microseconds for std::condition_variable::wait_for

// Simple logging for stub/WASM platforms (avoid FL_WARN/FL_DBG due to exception issues)
#include "fl/stl/stdio.h"
#include "fl/stl/noexcept.h"
#if defined(FL_IS_WASM)
    #define STUB_LOG(msg) fl::printf("[fl::isr::wasm] %s\n", static_cast<const char*>(msg))
#else
    #define STUB_LOG(msg) fl::printf("[fl::isr::stub] %s\n", static_cast<const char*>(msg))
#endif

namespace fl {
namespace isr {

// =============================================================================
// Stub Handle Storage
// =============================================================================

struct stub_isr_handle_data {
    fl::atomic<bool> mIsEnabled;               // Current enable state
    isr_handler_t mUserHandler;                // User handler function
    void* mUserData;                           // User context
    u32 mFrequencyHz;                     // Timer frequency
    u64 mNextTickUs;                      // Next scheduled tick (microseconds since epoch)
    bool mIsOneShot;                           // One-shot vs auto-reload
    bool mIsTimer;                             // true = timer, false = external
    u32 mHandleId;                        // Unique ID for this handler

    stub_isr_handle_data()
        : mIsEnabled(true)
        , mUserHandler(nullptr)
        , mUserData(nullptr)
        , mFrequencyHz(0)
        , mNextTickUs(0)
        , mIsOneShot(false)
        , mIsTimer(false)
        , mHandleId(0)
    {}
};

// Platform ID for stub/WASM
#if defined(FL_IS_WASM)
    constexpr u8 STUB_PLATFORM_ID = 200;  // WASM platform
#else
    constexpr u8 STUB_PLATFORM_ID = 0;    // Stub platform
#endif

// =============================================================================
// Global Interrupt State
// =============================================================================

// Track interrupt enable state for stub platform (starts enabled)
struct GlobalInterruptState {
    fl::atomic<bool> mEnabled;
    GlobalInterruptState() FL_NO_EXCEPT : mEnabled(true) {}
};

inline fl::atomic<bool>& getGlobalInterruptState() FL_NO_EXCEPT {
    // Process-wide registry: one instance across DLLs (#4641).
    return fl::SingletonShared<GlobalInterruptState>::instance().mEnabled;
}

// =============================================================================
// Global Timer Thread Manager
// =============================================================================

class TimerThreadManager {
public:
    static TimerThreadManager& instance() FL_NO_EXCEPT {
        // Process-wide registry: one instance across DLLs (#4641).
        return fl::SingletonShared<TimerThreadManager>::instance();
    }

    // Test synchronization support - allows tests to wait for ISR execution
    // Returns a condition variable that is notified after each ISR handler execution
    fl::condition_variable& get_test_sync_cv() FL_NO_EXCEPT {
        return mTestSyncCV;
    }

    fl::mutex& get_test_sync_mutex() FL_NO_EXCEPT {
        return mTestSyncMutex;
    }

    // Notify waiting tests that an ISR has executed
    void notify_test_waiters() FL_NO_EXCEPT {
        mTestSyncCV.notify_all();
    }

    void add_handler(stub_isr_handle_data* handler) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);

        // Assign unique ID
        handler->mHandleId = mNextHandleId++;

        // Calculate initial tick time
        auto now = get_time_us();
        u64 period_us = handler->mFrequencyHz > 0 ? (1000000ULL / handler->mFrequencyHz) : 0;
        handler->mNextTickUs = now + period_us;

        mHandlers.push_back(handler);

        // Start timer thread if not already running
        if (!mTimerThread) {
            mShouldStop = false;
            // Resolve the process-lifetime atomic here: the shared singleton
            // registry isn't synchronized with registrations on the caller.
            auto& interrupt_state = getGlobalInterruptState();
            mTimerThread = fl::make_unique<fl::thread>([this, &interrupt_state]() {
                timer_thread_func(interrupt_state);
            });
        } else {
            // Wake up the timer thread to process the new handler
            mCondVar.notify_one();
        }
    }

    void reschedule_handler(stub_isr_handle_data* handler) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        u64 now = get_time_us();
        u64 period_us = handler->mFrequencyHz > 0 ? (1000000ULL / handler->mFrequencyHz) : 0;
        handler->mNextTickUs = now + period_us;
        // Wake up the timer thread to process the rescheduled handler
        mCondVar.notify_one();
    }

    void remove_handler(stub_isr_handle_data* handler) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);

        // Remove from vector
        for (size_t i = 0; i < mHandlers.size(); ++i) {
            if (mHandlers[i] == handler) {
                mHandlers.erase(mHandlers.begin() + i);
                break;
            }
        }

        // Stop thread if no more handlers
        if (mHandlers.empty() && mTimerThread) {
            mShouldStop = true;
            mCondVar.notify_one();  // Wake the thread so it can exit
            lock.unlock();  // Unlock before joining
            if (mTimerThread->joinable()) {
                mTimerThread->join();
            }
            mTimerThread.reset();
        }
    }

    /// Stop and join the timer thread and drop every registered handler.
    ///
    /// The manager is a never-destroyed singleton, so without this the timer
    /// thread outlives the test: the test runner dlclose()s the test .so while
    /// the thread is parked in timer_thread_func() and still holds handler
    /// pointers into that .so (e.g. the software-PWM ISR). Its next wakeup then
    /// executes unmapped code and SIGSEGVs after the test has passed. Call this
    /// before unloading the code that owns the handlers. Handle storage stays
    /// owned by the caller; a later attach starts a fresh thread.
    void shutdown() FL_NO_EXCEPT {
        fl::unique_ptr<fl::thread> thread;
        {
            fl::unique_lock<fl::mutex> lock(mMutex);
            mHandlers.clear();
            if (!mTimerThread) {
                return;
            }
            mShouldStop = true;
            mCondVar.notify_one();  // Wake the thread so it can exit
            thread = fl::move(mTimerThread);
        }
        if (thread->joinable()) {
            thread->join();
        }
    }

    bool is_thread_running() FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);
        return mTimerThread != nullptr;
    }

    ~TimerThreadManager() { shutdown(); }

private:
    friend class fl::SingletonShared<TimerThreadManager>;
    TimerThreadManager() : mShouldStop(false), mNextHandleId(1) {}
    TimerThreadManager(const TimerThreadManager&) = delete;
    TimerThreadManager& operator=(const TimerThreadManager&) = delete;

    static u64 get_time_us() FL_NO_EXCEPT {
        auto tp = fl::chrono::steady_clock::now();
        return static_cast<u64>(tp.time_since_epoch().count());
    }

    void timer_thread_func(const fl::atomic<bool>& interrupt_state) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock(mMutex);

        while (!mShouldStop) {
            u64 now = get_time_us();
            u64 next_wake = fl::numeric_limits<u64>::max();  // Initialize to max value
            bool has_enabled_handlers = false;

            // Check global interrupt state
            bool interrupts_enabled = interrupt_state.load();

            // Execute all handlers that are due
            for (auto* handler : mHandlers) {
                // Use acquire memory order to ensure we see the latest mIsEnabled value
                // This prevents race conditions when handlers are disabled/detached from other threads
                if (!handler->mIsEnabled.load(fl::memory_order_acquire) || !handler->mIsTimer) {
                    continue;
                }

                has_enabled_handlers = true;

                // Check if this handler should fire
                // Only fire if global interrupts are enabled
                if (interrupts_enabled && now >= handler->mNextTickUs) {
                    // Execute handler
                    if (handler->mUserHandler) {
                        handler->mUserHandler(handler->mUserData);
                    }

                    // Notify any waiting tests that an ISR has executed
                    mTestSyncCV.notify_all();

                    // Schedule next tick or disable if one-shot
                    if (handler->mIsOneShot) {
                        handler->mIsEnabled.store(false, fl::memory_order_release);
                    } else {
                        u64 period_us = 1000000ULL / handler->mFrequencyHz;
                        // TIMING FIX: Maintain original schedule to prevent drift under heavy load
                        // Instead of: handler->mNextTickUs = now + period_us;
                        // We increment from the last scheduled time to avoid cumulative drift
                        handler->mNextTickUs += period_us;

                        // Safety: If we've fallen too far behind (>10 periods), resync to current time
                        // This prevents runaway catch-up in extreme cases
                        if (now > handler->mNextTickUs + (period_us * 10)) {
                            handler->mNextTickUs = now + period_us;
                        }
                    }
                }

                // Track earliest next tick for sleep duration
                if (handler->mIsEnabled.load(fl::memory_order_acquire) && handler->mNextTickUs < next_wake) {
                    next_wake = handler->mNextTickUs;
                }
            }

            // Sleep until next handler should fire (or until notified)
            if (has_enabled_handlers && next_wake > now) {
                // Wait for exact duration until next handler fires
                // Will wake immediately if notify_one() is called (handler added/removed/rescheduled)
                u64 sleep_us = next_wake - now;
                mCondVar.wait_for(lock, std::chrono::microseconds(sleep_us));  // okay std namespace (std::condition_variable requires std::chrono)
            } else if (!has_enabled_handlers) {
                // No enabled handlers - wait indefinitely until notified (handler added/rescheduled)
                mCondVar.wait(lock);
            }
        }
    }

    fl::mutex mMutex;
    fl::condition_variable mCondVar;
    fl::vector<stub_isr_handle_data*> mHandlers;
    fl::unique_ptr<fl::thread> mTimerThread;
    fl::atomic<bool> mShouldStop;
    u32 mNextHandleId;

    // Test synchronization support
    fl::mutex mTestSyncMutex;
    fl::condition_variable mTestSyncCV;
};

// =============================================================================
// Stub ISR Implementation (Free Functions)
// =============================================================================

/// Stop the host timer thread before unloading code that registered handlers
/// (see TimerThreadManager::shutdown()). The test harness calls this from its
/// end-of-run cleanup, before the runner dlclose()s the test library.
inline void stub_shutdown_timer_thread() FL_NO_EXCEPT {
    TimerThreadManager::instance().shutdown();
}

inline int stub_attach_timer_handler(const isr_config_t& config, isr_handle_t* out_handle) FL_NO_EXCEPT {
        if (!config.handler) {
            STUB_LOG("attachTimerHandler: handler is null");
            return -1;  // Invalid parameter
        }

        if (config.frequency_hz == 0) {
            STUB_LOG("attachTimerHandler: frequency_hz is 0");
            return -2;  // Invalid frequency
        }

        // Allocate handle data
        auto handle_owner = fl::make_unique<stub_isr_handle_data>();
        auto* handle_data = handle_owner.get();
        if (!handle_data) {
            STUB_LOG("attachTimerHandler: failed to allocate handle data");
            return -3;  // Out of memory
        }

        handle_data->mIsTimer = true;
        handle_data->mUserHandler = config.handler;
        handle_data->mUserData = config.user_data;
        handle_data->mFrequencyHz = config.frequency_hz;
        handle_data->mIsOneShot = (config.flags & ISR_FLAG_ONE_SHOT) != 0;

        // Add to global timer thread manager (unless manual tick mode)
        if (!(config.flags & ISR_FLAG_MANUAL_TICK)) {
            TimerThreadManager::instance().add_handler(handle_data);
        }

        // Release ownership - pointer is now managed by the C API (TimerThreadManager + out_handle)
        handle_owner.release();

        // Populate output handle
        if (out_handle) {
            out_handle->platform_handle = handle_data;
            out_handle->handler = config.handler;
            out_handle->user_data = config.user_data;
            out_handle->platform_id = STUB_PLATFORM_ID;
        }

        return 0;  // Success
}

inline int stub_attach_external_handler(u8 pin, const isr_config_t& config, isr_handle_t* out_handle) FL_NO_EXCEPT {
        (void)pin;  // Unused in stub implementation
        if (!config.handler) {
            STUB_LOG("attachExternalHandler: handler is null");
            return -1;  // Invalid parameter
        }

        // Allocate handle data
        auto handle_owner = fl::make_unique<stub_isr_handle_data>();
        auto* handle_data = handle_owner.get();
        if (!handle_data) {
            STUB_LOG("attachExternalHandler: failed to allocate handle data");
            return -3;  // Out of memory
        }

        handle_data->mIsTimer = false;
        handle_data->mUserHandler = config.handler;
        handle_data->mUserData = config.user_data;

        //STUB_LOG("GPIO interrupt attached on pin " << static_cast<int>(pin));

        // Release ownership - pointer is now managed by the C API (out_handle)
        handle_owner.release();

        // Populate output handle
        if (out_handle) {
            out_handle->platform_handle = handle_data;
            out_handle->handler = config.handler;
            out_handle->user_data = config.user_data;
            out_handle->platform_id = STUB_PLATFORM_ID;
        }

        return 0;  // Success
}

inline int stub_detach_handler(isr_handle_t& handle) FL_NO_EXCEPT {
        if (!handle.is_valid() || handle.platform_id != STUB_PLATFORM_ID) {
            STUB_LOG("detachHandler: invalid handle");
            return -1;  // Invalid handle
        }

        stub_isr_handle_data* handle_data = static_cast<stub_isr_handle_data*>(handle.platform_handle);
        if (!handle_data) {
            STUB_LOG("detachHandler: null handle data");
            return -1;  // Invalid handle
        }

        // Remove from global timer thread manager if it's a timer
        if (handle_data->mIsTimer) {
            TimerThreadManager::instance().remove_handler(handle_data);
        }

        delete handle_data;  // ok bare allocation (C API teardown)
        handle.platform_handle = nullptr;
        handle.platform_id = 0;

        //STUB_LOG("Handler detached");
        return 0;  // Success
}

inline int stub_enable_handler(isr_handle_t& handle) FL_NO_EXCEPT {
        if (!handle.is_valid() || handle.platform_id != STUB_PLATFORM_ID) {
            STUB_LOG("enableHandler: invalid handle");
            return -1;  // Invalid handle
        }

        stub_isr_handle_data* handle_data = static_cast<stub_isr_handle_data*>(handle.platform_handle);
        if (!handle_data) {
            STUB_LOG("enableHandler: null handle data");
            return -1;  // Invalid handle
        }

        // Use release memory order to ensure the enable is visible to the timer thread
        handle_data->mIsEnabled.store(true, fl::memory_order_release);

        // Reschedule the handler to start from current time
        if (handle_data->mIsTimer) {
            TimerThreadManager::instance().reschedule_handler(handle_data);
        }

        STUB_LOG("Handler enabled");
        return 0;  // Success
}

inline int stub_disable_handler(isr_handle_t& handle) FL_NO_EXCEPT {
        if (!handle.is_valid() || handle.platform_id != STUB_PLATFORM_ID) {
            STUB_LOG("disableHandler: invalid handle");
            return -1;  // Invalid handle
        }

        stub_isr_handle_data* handle_data = static_cast<stub_isr_handle_data*>(handle.platform_handle);
        if (!handle_data) {
            STUB_LOG("disableHandler: null handle data");
            return -1;  // Invalid handle
        }

        // Use release memory order to ensure the disable is visible to the timer thread
        handle_data->mIsEnabled.store(false, fl::memory_order_release);
        //STUB_LOG("Handler disabled");
        return 0;  // Success
}

inline bool stub_is_handler_enabled(const isr_handle_t& handle) FL_NO_EXCEPT {
        if (!handle.is_valid() || handle.platform_id != STUB_PLATFORM_ID) {
            return false;
        }

        stub_isr_handle_data* handle_data = static_cast<stub_isr_handle_data*>(handle.platform_handle);
        if (!handle_data) {
            return false;
        }

        // Use acquire memory order to ensure we see the latest value
        return handle_data->mIsEnabled.load(fl::memory_order_acquire);
}

inline const char* stub_get_error_string(int error_code) FL_NO_EXCEPT {
        switch (error_code) {
            case 0: return "Success";
            case -1: return "Invalid parameter";
            case -2: return "Invalid frequency";
            case -3: return "Out of memory";
            case -4: return "Thread creation failed";
            default: return "Unknown error";
        }
}

inline const char* stub_get_platform_name() FL_NO_EXCEPT {
#if defined(FL_IS_WASM)
    return "WASM";
#else
    return "Stub";
#endif
}

inline u32 stub_get_max_timer_frequency() FL_NO_EXCEPT {
    return 0;  // Unlimited in host-based simulation
}

inline u32 stub_get_min_timer_frequency() FL_NO_EXCEPT {
    return 1;  // 1 Hz
}

inline u8 stub_get_max_priority() FL_NO_EXCEPT {
    return 1;  // No priority in host-based platforms
}

inline bool stub_requires_assembly_handler(u8 priority) FL_NO_EXCEPT {
    (void)priority;
    return false;  // Host-based platforms never require assembly
}

} // namespace isr

// fl::isr::platform namespace wrappers (call fl::isr:: functions)
namespace isr {
namespace platforms {

inline int attach_timer_handler(const isr_config_t& config, isr_handle_t* handle) FL_NO_EXCEPT {
    return stub_attach_timer_handler(config, handle);
}

inline int attach_external_handler(u8 pin, const isr_config_t& config, isr_handle_t* handle) FL_NO_EXCEPT {
    return stub_attach_external_handler(pin, config, handle);
}

inline int detach_handler(isr_handle_t& handle) FL_NO_EXCEPT {
    return stub_detach_handler(handle);
}

inline int enable_handler(isr_handle_t& handle) FL_NO_EXCEPT {
    return stub_enable_handler(handle);
}

inline int disable_handler(isr_handle_t& handle) FL_NO_EXCEPT {
    return stub_disable_handler(handle);
}

inline bool is_handler_enabled(const isr_handle_t& handle) FL_NO_EXCEPT {
    return stub_is_handler_enabled(handle);
}

inline const char* get_error_string(int error_code) FL_NO_EXCEPT {
    return stub_get_error_string(error_code);
}

inline const char* get_platform_name() FL_NO_EXCEPT {
    return stub_get_platform_name();
}

inline u32 get_max_timer_frequency() FL_NO_EXCEPT {
    return stub_get_max_timer_frequency();
}

inline u32 get_min_timer_frequency() FL_NO_EXCEPT {
    return stub_get_min_timer_frequency();
}

inline u8 get_max_priority() FL_NO_EXCEPT {
    return stub_get_max_priority();
}

inline bool requires_assembly_handler(u8 priority) FL_NO_EXCEPT {
    return stub_requires_assembly_handler(priority);
}

} // namespace platforms
} // namespace isr

// =============================================================================
// Global Interrupt Control (noInterrupts/interrupts)
// =============================================================================

/// Disable interrupts on stub/host platform (simulated)
inline void interruptsDisable() FL_NO_EXCEPT {
    isr::getGlobalInterruptState() = false;
}

/// Enable interrupts on stub/host platform (simulated)
inline void interruptsEnable() FL_NO_EXCEPT {
    isr::getGlobalInterruptState() = true;
}

/// Query if interrupts are currently enabled
inline bool interruptsEnabled() FL_NO_EXCEPT {
    return isr::getGlobalInterruptState().load();
}

/// Query if interrupts are currently disabled
inline bool interruptsDisabled() FL_NO_EXCEPT {
    return !isr::getGlobalInterruptState().load();
}

// Snake_case aliases
inline bool interrupts_enabled() { return interruptsEnabled(); }
inline bool interrupts_disabled() { return interruptsDisabled(); }

} // namespace fl

#endif // STUB_PLATFORM || FASTLED_STUB_IMPL || FL_IS_WASM
