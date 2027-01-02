/// @file platforms/wifi_portal.h
/// @brief Platform interface for fl::net::WifiPortal (auto-AP captive portal
///        Wi-Fi recovery, multi-Wi-Fi credential table, and permissive sibling
///        fleet credential sharing).

#pragma once

#include "fl/net/wifi_portal/wifi_portal.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/has_include.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"

// IWYU pragma: begin_keep
#include "platforms/esp/esp_version.h"
#include "platforms/esp/is_esp.h"
// IWYU pragma: end_keep

// Single source of truth for whether the native ESP32 Wi-Fi portal backend is
// compiled in its dedicated TU (fl/build/platforms.esp.32.wifi_portal+.cpp).
// Requires Wi-Fi (excludes Wi-Fi-less ESP32-H2 / ESP32-P4), zero Bluetooth!
#if defined(FL_IS_ESP32) && ESP_IDF_VERSION_5_OR_HIGHER && \
    !defined(FL_IS_ESP_32H2) && !defined(FL_IS_ESP_32P4) && \
    FL_HAS_INCLUDE("esp_wifi.h") && \
    FL_HAS_INCLUDE("lwip/sockets.h")
#define FL_WIFI_PORTAL_HAS_PLATFORM_IMPL
#endif

namespace fl {
namespace platforms {

/// Platform interface for fl::net::WifiPortal implementations.
class IWifiPortal {
  public:
    virtual ~IWifiPortal() FL_DTOR_NOEXCEPT;

    static fl::shared_ptr<IWifiPortal> create() FL_NO_EXCEPT;

    virtual bool begin(const fl::net::wifi_portal::Options& options) FL_NO_EXCEPT = 0;
    virtual void stop() FL_NO_EXCEPT = 0;
    virtual void poll() FL_NO_EXCEPT = 0;

    virtual bool isActive() const FL_NO_EXCEPT = 0;
    virtual bool isPortalActive() const FL_NO_EXCEPT = 0;
    virtual bool isWifiConnected() const FL_NO_EXCEPT = 0;
    virtual fl::net::wifi_portal::Status status() const FL_NO_EXCEPT = 0;
    virtual fl::net::wifi_portal::Snapshot snapshot() const FL_NO_EXCEPT = 0;

    virtual bool addNetwork(const char* ssid, const char* pass, u8 priority) FL_NO_EXCEPT = 0;
    virtual bool removeNetwork(const char* ssid) FL_NO_EXCEPT = 0;
    virtual bool pinNetwork(const char* ssid, bool pinned) FL_NO_EXCEPT = 0;
    virtual void reportLinkHealth(bool healthy) FL_NO_EXCEPT = 0;
    virtual bool forceReconnect(bool full_radio_cycle) FL_NO_EXCEPT = 0;
    virtual size_t copySavedNetworks(
        fl::span<fl::net::wifi_portal::SavedNetworkInfo> out) const FL_NO_EXCEPT = 0;
    virtual size_t copyPeers(
        fl::span<fl::net::wifi_portal::PeerInfo> out) const FL_NO_EXCEPT = 0;
    virtual bool triggerPeerShare() FL_NO_EXCEPT = 0;
    virtual void setRoamingInhibited(bool inhibited) FL_NO_EXCEPT = 0;
    virtual bool setFleetToken(const char* token) FL_NO_EXCEPT = 0;
    virtual bool clearFleetToken() FL_NO_EXCEPT = 0;
    virtual bool hasFleetKey() const FL_NO_EXCEPT = 0;
    virtual bool copySetupPassword(fl::span<char> out) const FL_NO_EXCEPT = 0;

    virtual bool sendPeerMessage(const char* peer_name, const char* payload) FL_NO_EXCEPT = 0;
    virtual bool hasPeerSession(const char* peer_name) const FL_NO_EXCEPT = 0;
    virtual u16 estimatedSwarmSize() const FL_NO_EXCEPT = 0;
    virtual bool broadcastBulletin(fl::net::wifi_portal::BulletinOp op, u16 arg,
                                   u32 ttl_ms) FL_NO_EXCEPT = 0;

    virtual void onStatus(fl::net::WifiPortal::StatusCallback cb) FL_NO_EXCEPT = 0;
    virtual void onCredentialsSaved(fl::net::WifiPortal::CredentialsSavedCallback cb) FL_NO_EXCEPT = 0;
    virtual void onPeerMessage(fl::net::WifiPortal::PeerMessageCallback cb) FL_NO_EXCEPT = 0;
    virtual void onPeerSession(fl::net::WifiPortal::PeerSessionCallback cb) FL_NO_EXCEPT = 0;
    virtual void onBulletinMessage(fl::net::WifiPortal::BulletinCallback cb) FL_NO_EXCEPT = 0;
};

fl::shared_ptr<IWifiPortal> platform_create_wifi_portal() FL_NO_EXCEPT;

}  // namespace platforms
}  // namespace fl
