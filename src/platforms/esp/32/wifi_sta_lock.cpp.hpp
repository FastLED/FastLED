// IWYU pragma: private

/// @file platforms/esp/32/wifi_sta_lock.cpp.hpp
/// @brief ESP32 WifiPortal <-> Link bridge.

#include "platforms/esp/32/wifi_sta_lock.h"
#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

// IWYU pragma: begin_keep
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
// IWYU pragma: end_keep

#include "fl/net/wifi_portal/radio_share.h"

namespace fl {
namespace platforms {
namespace esp32_wifi_sta {

namespace {

// Trivial POD state initialized statically in .data/.bss (zero static
// constructors, dead-stripped by --gc-sections when unused).
// packed_health packs `(seq31 << 1) | (healthy ? 1u : 0u)` in one 32-bit word
// so concurrent producer/consumer reads never tear seq vs healthy.
struct BridgeState {
    u32 packed_health;
    u32 fleet_generation;
};

BridgeState& bridge() FL_NO_EXCEPT {
    static BridgeState sState = {1u, 0u};
    return sState;
}

// Made on first use. Never destroyed: a worker may still hold the lock.
fl::net::wifi_portal::RadioShare& radio() FL_NO_EXCEPT {
    static auto* sShare = new fl::net::wifi_portal::RadioShare();  // ok bare allocation
    return *sShare;
}

constexpr u32 kLinkRadioPauseMs = 10u;
constexpr u32 kLinkRadioTries = 300u;  // About 3 s. A full radio reset takes less.

void linkRadioPause() FL_NO_EXCEPT { vTaskDelay(pdMS_TO_TICKS(kLinkRadioPauseMs) + 1); }

}  // namespace

void notifyFleetKeyChanged() FL_NO_EXCEPT {
    __atomic_add_fetch(&bridge().fleet_generation, 1u, __ATOMIC_RELEASE);
}

u32 fleetKeyGeneration() FL_NO_EXCEPT {
    return __atomic_load_n(&bridge().fleet_generation, __ATOMIC_ACQUIRE);
}

PortalRadioLock::PortalRadioLock() FL_NO_EXCEPT { radio().mutex().lock(); }
PortalRadioLock::~PortalRadioLock() FL_NO_EXCEPT { radio().mutex().unlock(); }

LinkRadioLock::LinkRadioLock() FL_NO_EXCEPT
    : mLocked(radio().lockForLink(kLinkRadioTries, &linkRadioPause)) {}

LinkRadioLock::~LinkRadioLock() FL_NO_EXCEPT {
    if (mLocked) radio().mutex().unlock();
}

void setPortalActive(bool active) FL_NO_EXCEPT { radio().setPortalActive(active); }
bool isPortalActive() FL_NO_EXCEPT { return radio().portalActive(); }
void setPortalStaOwned(bool owned) FL_NO_EXCEPT { radio().setPortalOwnsSta(owned); }
bool isPortalStaOwned() FL_NO_EXCEPT { return radio().portalOwnsSta(); }

bool linkStarted() FL_NO_EXCEPT { return radio().addLink(kLinkRadioTries, &linkRadioPause); }
void linkStopped() FL_NO_EXCEPT { radio().removeLink(); }
bool isLinkActive() FL_NO_EXCEPT { return radio().hasLink(); }

void recordLinkPollHealth(bool healthy) FL_NO_EXCEPT {
    u32* packed = &bridge().packed_health;
    u32 cur = __atomic_load_n(packed, __ATOMIC_RELAXED);
    for (;;) {
        const u32 next_seq = ((cur >> 1) + 1u) & 0x7FFFFFFFu;
        const u32 desired = (next_seq << 1) | (healthy ? 1u : 0u);
        if (__atomic_compare_exchange_n(packed, &cur, desired, true,
                                        __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
            return;
        }
    }
}

u32 currentLinkPollHealthSeq() FL_NO_EXCEPT {
    return __atomic_load_n(&bridge().packed_health, __ATOMIC_ACQUIRE) >> 1;
}

bool consumeLinkPollHealth(u32& last_seen_seq, bool& out_healthy) FL_NO_EXCEPT {
    const u32 packed = __atomic_load_n(&bridge().packed_health, __ATOMIC_ACQUIRE);
    const u32 seq = packed >> 1;
    if (seq == last_seen_seq) {
        return false;
    }
    last_seen_seq = seq;
    out_healthy = (packed & 1u) != 0u;
    return true;
}

}  // namespace esp32_wifi_sta
}  // namespace platforms
}  // namespace fl

#endif  // FL_IS_ESP32
