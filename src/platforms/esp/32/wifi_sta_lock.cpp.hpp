// IWYU pragma: private

/// @file platforms/esp/32/wifi_sta_lock.cpp.hpp
/// @brief Lock-free, zero-static-constructor ESP32 WifiPortal <-> Link bridge.

#include "platforms/esp/32/wifi_sta_lock.h"
#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

namespace fl {
namespace platforms {
namespace esp32_wifi_sta {

namespace {

// Trivial POD state initialized statically in .data/.bss (zero static
// constructors, dead-stripped by --gc-sections when unused).
// packed_health packs `(seq31 << 1) | (healthy ? 1u : 0u)` in one 32-bit word
// so concurrent producer/consumer reads never tear seq vs healthy.
struct BridgeState {
    u32 portal_active;
    u32 portal_sta_owned;
    u32 packed_health;
    u32 fleet_generation;
    u32 links;
};

BridgeState& bridge() FL_NO_EXCEPT {
    static BridgeState sState = {0u, 0u, 1u, 0u, 0u};
    return sState;
}

}  // namespace

void notifyFleetKeyChanged() FL_NO_EXCEPT {
    __atomic_add_fetch(&bridge().fleet_generation, 1u, __ATOMIC_RELEASE);
}

u32 fleetKeyGeneration() FL_NO_EXCEPT {
    return __atomic_load_n(&bridge().fleet_generation, __ATOMIC_ACQUIRE);
}

void setPortalActive(bool active) FL_NO_EXCEPT {
    BridgeState& b = bridge();
    __atomic_store_n(&b.portal_active, active ? 1u : 0u, __ATOMIC_RELEASE);
    if (!active) {
        __atomic_store_n(&b.portal_sta_owned, 0u, __ATOMIC_RELEASE);
    }
}

bool isPortalActive() FL_NO_EXCEPT {
    return __atomic_load_n(&bridge().portal_active, __ATOMIC_ACQUIRE) != 0u;
}

void setPortalStaOwned(bool owned) FL_NO_EXCEPT {
    __atomic_store_n(&bridge().portal_sta_owned, owned ? 1u : 0u, __ATOMIC_RELEASE);
}

bool isPortalStaOwned() FL_NO_EXCEPT {
    return __atomic_load_n(&bridge().portal_sta_owned, __ATOMIC_ACQUIRE) != 0u;
}

void linkStarted() FL_NO_EXCEPT {
    __atomic_add_fetch(&bridge().links, 1u, __ATOMIC_ACQ_REL);
}

void linkStopped() FL_NO_EXCEPT {
    __atomic_sub_fetch(&bridge().links, 1u, __ATOMIC_ACQ_REL);
}

bool isLinkActive() FL_NO_EXCEPT {
    return __atomic_load_n(&bridge().links, __ATOMIC_ACQUIRE) != 0u;
}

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
