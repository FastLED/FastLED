// IWYU pragma: private

/// @file platforms/esp/32/ota_slot_lock.cpp.hpp
/// @brief Lock-free, zero-static-constructor ESP32 OTA slot ownership guard.

#include "platforms/esp/32/ota_slot_lock.h"
#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {
namespace esp32_ota_slot {

namespace {

constexpr u32 kSlotFree = 0u;
constexpr u32 kSlotOwned = 1u;
constexpr u32 kSlotRebootArmed = 2u;

// Function-local zero-initialized BSS state: zero static constructor,
// thread-safe from reset (no lazy init race), and dead-stripped by
// --gc-sections (0 bytes) when neither Link nor OTA is used.
u32& slotState() FL_NO_EXCEPT {
    static u32 sOtaSlotState = kSlotFree;
    return sOtaSlotState;
}

u32& slotGeneration() FL_NO_EXCEPT {
    static u32 sOtaSlotGeneration = 0u;
    return sOtaSlotGeneration;
}

}  // namespace

bool tryAcquire() FL_NO_EXCEPT {
    u32 expected = kSlotFree;
    if (__atomic_compare_exchange_n(
            &slotState(), &expected, kSlotOwned, false,
            __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        __atomic_add_fetch(&slotGeneration(), 1u, __ATOMIC_RELEASE);
        return true;
    }
    return false;
}

u32 acquisitionGeneration() FL_NO_EXCEPT {
    return __atomic_load_n(&slotGeneration(), __ATOMIC_ACQUIRE);
}

void release() FL_NO_EXCEPT {
    u32 expected = kSlotOwned;
    __atomic_compare_exchange_n(
        &slotState(), &expected, kSlotFree, false,
        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED);
}

void markRebootArmed() FL_NO_EXCEPT {
    u32 expected = kSlotOwned;
    __atomic_compare_exchange_n(
        &slotState(), &expected, kSlotRebootArmed, false,
        __ATOMIC_RELEASE, __ATOMIC_RELAXED);
}

bool isRebootArmed() FL_NO_EXCEPT {
    return __atomic_load_n(&slotState(), __ATOMIC_ACQUIRE) == kSlotRebootArmed;
}

bool isBusy() FL_NO_EXCEPT {
    return __atomic_load_n(&slotState(), __ATOMIC_ACQUIRE) != kSlotFree;
}

ScopedSlotLock::ScopedSlotLock() FL_NO_EXCEPT
    : mAcquired(esp32_ota_slot::tryAcquire()), mArmed(false) {}

ScopedSlotLock::ScopedSlotLock(bool acquire_now) FL_NO_EXCEPT
    : mAcquired(acquire_now ? esp32_ota_slot::tryAcquire() : false), mArmed(false) {}

ScopedSlotLock::~ScopedSlotLock() FL_NO_EXCEPT {
    if (mAcquired && !mArmed) {
        release();
    }
}

bool ScopedSlotLock::tryAcquire() FL_NO_EXCEPT {
    if (mAcquired) {
        return true;
    }
    mAcquired = esp32_ota_slot::tryAcquire();
    return mAcquired;
}

bool ScopedSlotLock::acquired() const FL_NO_EXCEPT {
    return mAcquired;
}

void ScopedSlotLock::markRebootArmed() FL_NO_EXCEPT {
    if (mAcquired && !mArmed) {
        esp32_ota_slot::markRebootArmed();
        mArmed = true;
    }
}

}  // namespace esp32_ota_slot
}  // namespace platforms
}  // namespace fl

#endif  // FL_IS_ESP32
