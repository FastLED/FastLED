// ok no namespace fl
#pragma once

/// @file test_malloc_budget.h
/// @brief Scoped forced allocation failure, on top of
/// fl::libc_impl::set_malloc_hook().

#include "fl/stl/malloc.h"
#include "fl/stl/noexcept.h"

namespace fl_test {

/// While alive, lets `allowed` allocations through and refuses the rest.
/// Allocations of at most `freeBytes` always succeed and are not counted.
class MallocBudget {
  public:
    explicit MallocBudget(int allowed = 0, size_t freeBytes = 0) FL_NO_EXCEPT {
        state() = State{allowed, freeBytes, false};
        fl::libc_impl::set_malloc_hook(&MallocBudget::allow);
    }
    ~MallocBudget() FL_NO_EXCEPT { fl::libc_impl::set_malloc_hook(nullptr); }
    MallocBudget(const MallocBudget &) = delete;
    MallocBudget &operator=(const MallocBudget &) = delete;

    /// True if an allocation was refused.
    bool refused() const FL_NO_EXCEPT { return state().refused; }

  private:
    struct State {
        int remaining;
        size_t freeBytes;
        bool refused;
    };
    static State &state() FL_NO_EXCEPT {
        static State s = {0, 0, false};
        return s;
    }
    static bool allow(size_t size) FL_NO_EXCEPT {
        State &s = state();
        if (size <= s.freeBytes) return true;
        if (s.remaining > 0) {
            --s.remaining;
            return true;
        }
        s.refused = true;
        return false;
    }
};

/// Calls `write(key)` for successive keys with every allocation refused.
/// Returns the first key that was refused, or -1 if none of 512 was.
template <class Write>
int firstRefusedKey(Write write, int first = 0) FL_NO_EXCEPT {
    for (int key = first; key < first + 512; ++key) {
        bool accepted;
        {
            MallocBudget deny;
            accepted = write(key);
        }
        if (!accepted) return key;
    }
    return -1;
}

} // namespace fl_test
