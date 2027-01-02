// IWYU pragma: private
#pragma once

/// @file platforms/esp/32/wifi_sta_lock.h
/// @brief Lock-free, zero-static-constructor coordination bridge between ESP32
///        WifiPortal and Link.
///
/// Solves two real-world multi-service wedge modes on ESP32:
///   1) STA-connect war: while WifiPortal owns STA (active captive portal,
///      RAM credential test, radio cycle, or peer-sharing AP hop), Link skips
///      its periodic `esp_wifi_connect()` so it never kicks phones off Setup AP
///      or aborts sibling healing.
///   2) Automatic zombie-L3 health telemetry: Link's background worker posts
///      broker/SNTP transport outcomes via a single packed atomic `(seq<<1)|ok`
///      so WifiPortal's LinkHealthWatchdog detects zombie Wi-Fi automatically.

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {
namespace esp32_wifi_sta {

// Link publishes only committed fleet-key changes.
void notifyFleetKeyChanged() FL_NO_EXCEPT;
u32 fleetKeyGeneration() FL_NO_EXCEPT;
void setPortalActive(bool active) FL_NO_EXCEPT;
bool isPortalActive() FL_NO_EXCEPT;

void setPortalStaOwned(bool owned) FL_NO_EXCEPT;
bool isPortalStaOwned() FL_NO_EXCEPT;

// Link uses the Wi-Fi driver from start to worker exit. Balanced calls.
void linkStarted() FL_NO_EXCEPT;
void linkStopped() FL_NO_EXCEPT;
bool isLinkActive() FL_NO_EXCEPT;

void recordLinkPollHealth(bool healthy) FL_NO_EXCEPT;
u32 currentLinkPollHealthSeq() FL_NO_EXCEPT;
bool consumeLinkPollHealth(u32& last_seen_seq, bool& out_healthy) FL_NO_EXCEPT;

}  // namespace esp32_wifi_sta
}  // namespace platforms
}  // namespace fl
