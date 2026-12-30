// IWYU pragma: private
#pragma once

/// @file platforms/esp/32/ota_slot_lock.h
/// @brief Process-wide exclusive ownership guard for ESP32 OTA slot writes.
///
/// Shared between ESP32 Link (platforms/esp/32/link/) and ESP32 OTA
/// (platforms/esp/32/ota/) so concurrent OTA writers cannot corrupt the
/// inactive OTA partition or race between verification and reboot.

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {
namespace esp32_ota_slot {

/// @brief Try to claim exclusive ownership of the inactive OTA slot.
/// @return true if acquired; false if another OTA writer holds the slot
///         or a committed OTA reboot is already armed.
bool tryAcquire() FL_NO_EXCEPT;

/// @brief Monotonic generation incremented on every successful tryAcquire().
/// Used by pre-erase callers to verify no other OTA writer touched the
/// inactive partition between pre-erase completion and esp_ota_resume().
u32 acquisitionGeneration() FL_NO_EXCEPT;

/// @brief Release exclusive ownership after an aborted or failed OTA attempt.
/// @note Does nothing if markRebootArmed() has already been called.
void release() FL_NO_EXCEPT;

/// @brief Permanently transition ownership into the armed-reboot state once
///        esp_ota_set_boot_partition() succeeds. Prevents any concurrent
///        writer or replacement worker from modifying OTA partitions or
///        pending NVS metadata before esp_restart() executes.
void markRebootArmed() FL_NO_EXCEPT;

/// @brief True once an OTA writer has selected the next boot partition and
///        armed a reboot.
bool isRebootArmed() FL_NO_EXCEPT;

/// @brief True while any OTA writer owns the slot or has armed a reboot.
bool isBusy() FL_NO_EXCEPT;

/// @brief RAII guard that acquires exclusive OTA slot ownership and releases
///        it automatically on early return unless markRebootArmed() is called.
class ScopedSlotLock {
public:
    ScopedSlotLock() FL_NO_EXCEPT;
    explicit ScopedSlotLock(bool acquire_now) FL_NO_EXCEPT;
    ~ScopedSlotLock() FL_NO_EXCEPT;

    ScopedSlotLock(const ScopedSlotLock&) = delete;
    ScopedSlotLock& operator=(const ScopedSlotLock&) = delete;

    bool tryAcquire() FL_NO_EXCEPT;
    bool acquired() const FL_NO_EXCEPT;
    void markRebootArmed() FL_NO_EXCEPT;

private:
    bool mAcquired;
    bool mArmed;
};

}  // namespace esp32_ota_slot
}  // namespace platforms
}  // namespace fl
