#include "fl/task/scheduler.h"
#include "fl/stl/singleton.h"
#include "fl/stl/chrono.h"
#include "fl/log/log.h"
#include "fl/stl/compiler_control.h"  // IWYU pragma: keep - FL_UNUSED
#include "fl/stl/noexcept.h"

namespace fl {
namespace task {

Scheduler::Scheduler() FL_NO_EXCEPT
    : mTasks(), mBeforeFrameSnapshot(), mAfterFrameSnapshot(), mNextTaskId(1) {}

Scheduler::~Scheduler() FL_NO_EXCEPT {
    if (mFrameListenerRegistered) {
        EngineEvents::setFrameTaskListener(nullptr);
    }
}

void Scheduler::onBeginFrame() FL_NO_EXCEPT {
    update_before_frame_tasks();
}

void Scheduler::onEndFrame() FL_NO_EXCEPT { update_after_frame_tasks(); }

// Scheduler implementation
Scheduler& Scheduler::instance() FL_NO_EXCEPT {
    return fl::Singleton<Scheduler>::instance();
}

int Scheduler::add_task(Handle t) FL_NO_EXCEPT {
    if (t.is_valid()) {
        for (const Handle& existing : mTasks) {
            if (existing.mImpl == t.mImpl) {
                return existing._id();
            }
        }
        int task_id = mNextTaskId.fetch_add(1);
        t._set_id(task_id);
        const bool is_frame_task = t._type() == TaskType::kBeforeFrame ||
                                   t._type() == TaskType::kAfterFrame;
        const size_t previous_size = mTasks.size();
        mTasks.push_back(fl::move(t));
        if (mTasks.size() == previous_size) return 0;
        if (is_frame_task && !mFrameListenerRegistered) {
            // The dedicated final listener works even where the general
            // EngineEvents listener list is disabled for memory reasons.
            EngineEvents::setFrameTaskListener(this);
            mFrameListenerRegistered = true;
        }
        return task_id;
    }
    return 0; // Invalid task
}

void Scheduler::clear_all_tasks() FL_NO_EXCEPT {
    mTasks.clear();
    mNextTaskId.store(1);
    ++mClearGeneration;
    if (mFrameListenerRegistered) {
        EngineEvents::setFrameTaskListener(nullptr);
        mFrameListenerRegistered = false;
    }
}

void Scheduler::update() FL_NO_EXCEPT {
    u32 current_time = fl::millis();

    // Use index-based iteration to avoid iterator invalidation issues
    for (fl::size i = 0; i < mTasks.size();) {
        Handle& t = mTasks[i];

        if (!t.is_valid() || t._is_canceled()) {
            // erase() returns bool in fl::vector, not iterator
            mTasks.erase(mTasks.begin() + i);
            // Don't increment i since we just removed an element
        } else {
            // Check if task is ready to run (frame tasks will return false here)
            if (!t._ready_to_run(current_time)) {
                ++i;
                continue;
            }

            // The callback may add tasks, which can reallocate mTasks and
            // leave `t` dangling, or clear them all. Own the task meanwhile.
            Handle running = t;
            const u32 clear_generation = mClearGeneration;

            // Update last run time for recurring tasks
            running._set_last_run_time(current_time);

            // Execute the task
            if (running._has_then()) {
                running._execute_then();
            } else {
                warn_no_then(running._id(), running._trace_label());
            }

            if (mClearGeneration != clear_generation) {
                break; // The list this index belonged to is gone
            }

            // Remove one-shot tasks, keep recurring ones
            const TaskType type = running._type();
            if (type == TaskType::kEveryMs || type == TaskType::kAtFramerate) {
                ++i;
            } else if (i < mTasks.size() && mTasks[i].mImpl == running.mImpl) {
                // Don't increment i since we just removed an element
                mTasks.erase(mTasks.begin() + i);
            }
        }
    }
    update_frame_listener_registration();
}

void Scheduler::update_before_frame_tasks() FL_NO_EXCEPT {
    if (mUpdatingBeforeFrameTasks) {
        return;
    }
    mUpdatingBeforeFrameTasks = true;
    update_tasks_of_type(TaskType::kBeforeFrame);
    mUpdatingBeforeFrameTasks = false;
}

void Scheduler::update_after_frame_tasks() FL_NO_EXCEPT {
    if (mUpdatingAfterFrameTasks) {
        return;
    }
    mUpdatingAfterFrameTasks = true;
    update_tasks_of_type(TaskType::kAfterFrame);
    mUpdatingAfterFrameTasks = false;
}

void Scheduler::update_tasks_of_type(TaskType task_type) FL_NO_EXCEPT {
    u32 current_time = fl::millis();

    remove_inactive_tasks();

    // Stable handles isolate dispatch from callbacks that mutate mTasks.
    // Separate reusable buffers preserve before/after nesting without a heap
    // allocation on every frame after each buffer reaches its high-water mark.
    fl::vector<Handle>& snapshot = task_type == TaskType::kBeforeFrame
                                       ? mBeforeFrameSnapshot
                                       : mAfterFrameSnapshot;
    snapshot.clear();
    for (const Handle& task : mTasks) {
        if (task._type() == task_type &&
            task._ready_to_run_frame_task(current_time)) {
            snapshot.push_back(task);
        }
    }

    const u32 clear_generation = mClearGeneration;
    for (Handle& task : snapshot) {
        if (mClearGeneration != clear_generation) {
            break;
        }
        if (!task.is_valid() || task._is_canceled()) {
            continue;
        }

        task._set_last_run_time(current_time);
        if (task._has_then()) {
            task._execute_then();
        } else {
            warn_no_then(task._id(), task._trace_label());
        }
    }
    snapshot.clear();
    remove_inactive_tasks();
    update_frame_listener_registration();
}

void Scheduler::remove_inactive_tasks() FL_NO_EXCEPT {
    for (fl::size i = 0; i < mTasks.size();) {
        if (!mTasks[i].is_valid() || mTasks[i]._is_canceled()) {
            mTasks.erase(mTasks.begin() + i);
        } else {
            ++i;
        }
    }
}

void Scheduler::update_frame_listener_registration() FL_NO_EXCEPT {
    if (!mFrameListenerRegistered) {
        return;
    }
    for (const Handle& task : mTasks) {
        const TaskType type = task._type();
        const bool is_frame_task = type == TaskType::kBeforeFrame ||
                                   type == TaskType::kAfterFrame;
        if (task.is_valid() && !task._is_canceled() && is_frame_task) {
            return;
        }
    }
    EngineEvents::setFrameTaskListener(nullptr);
    mFrameListenerRegistered = false;
}

void Scheduler::warn_no_then(int task_id, const fl::string& trace_label) FL_NO_EXCEPT {
    FL_UNUSED(task_id);  // only consumed by FL_WARN, a no-op on small platforms
    if (!trace_label.empty()) {
        FL_WARN("[fl::task] Warning: no then() callback set for Task#" << task_id << " launched at " << trace_label);
    } else {
        FL_WARN("[fl::task] Warning: no then() callback set for Task#" << task_id);
    }
}

void Scheduler::warn_no_catch(int task_id, const fl::string& trace_label, const Error& error) FL_NO_EXCEPT {
    FL_UNUSED(task_id);  // only consumed by FL_WARN, a no-op on small platforms
    FL_UNUSED(error);
    if (!trace_label.empty()) {
        FL_WARN("[fl::task] Warning: no catch_() callback set for Task#" << task_id << " launched at " << trace_label << ". Error: " << error.message);
    } else {
        FL_WARN("[fl/task] Warning: no catch_() callback set for Task#" << task_id << ". Error: " << error.message);
    }
}

} // namespace task
} // namespace fl
