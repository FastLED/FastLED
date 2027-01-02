// IWYU pragma: private

/// @file fl/net/wifi_portal/wifi_portal.cpp.hpp
/// @brief fl::net::WifiPortal wrapper delegating to fl::platforms::IWifiPortal,
///        plus the no-op NullWifiPortal fallback on non-Wi-Fi platforms.

#include "fl/net/wifi_portal/wifi_portal.h"
#include "fl/stl/move.h"
#include "fl/stl/noexcept.h"
#include "platforms/wifi_portal.h"

namespace fl {

namespace platforms {

IWifiPortal::~IWifiPortal() FL_DTOR_NOEXCEPT = default;

#ifndef FL_WIFI_PORTAL_HAS_PLATFORM_IMPL

class NullWifiPortal : public IWifiPortal {
  public:
    NullWifiPortal() FL_NO_EXCEPT = default;
    ~NullWifiPortal() FL_DTOR_NOEXCEPT override = default;

    bool begin(const fl::net::wifi_portal::Options&) FL_NO_EXCEPT override {
        return false;
    }
    void stop() FL_NO_EXCEPT override {}
    void poll() FL_NO_EXCEPT override {}

    bool isActive() const FL_NO_EXCEPT override { return false; }
    bool isPortalActive() const FL_NO_EXCEPT override { return false; }
    bool isWifiConnected() const FL_NO_EXCEPT override { return false; }
    fl::net::wifi_portal::Status status() const FL_NO_EXCEPT override {
        return fl::net::wifi_portal::Status::IDLE;
    }
    fl::net::wifi_portal::Snapshot snapshot() const FL_NO_EXCEPT override {
        return fl::net::wifi_portal::Snapshot{};
    }
    bool addNetwork(const char*, const char*, u8) FL_NO_EXCEPT override { return false; }
    bool removeNetwork(const char*) FL_NO_EXCEPT override { return false; }
    bool pinNetwork(const char*, bool) FL_NO_EXCEPT override { return false; }
    void reportLinkHealth(bool) FL_NO_EXCEPT override {}
    bool forceReconnect(bool) FL_NO_EXCEPT override { return false; }
    size_t copySavedNetworks(fl::span<fl::net::wifi_portal::SavedNetworkInfo>) const FL_NO_EXCEPT override {
        return 0u;
    }
    size_t copyPeers(fl::span<fl::net::wifi_portal::PeerInfo>) const FL_NO_EXCEPT override {
        return 0u;
    }
    bool triggerPeerShare() FL_NO_EXCEPT override { return false; }
    void setRoamingInhibited(bool) FL_NO_EXCEPT override {}
    bool setFleetToken(const char*) FL_NO_EXCEPT override { return false; }
    bool clearFleetToken() FL_NO_EXCEPT override { return false; }
    bool hasFleetKey() const FL_NO_EXCEPT override { return false; }
    bool copySetupPassword(fl::span<char> out) const FL_NO_EXCEPT override {
        if (!out.empty()) out[0] = '\0';
        return false;
    }
    bool sendPeerMessage(const char*, const char*) FL_NO_EXCEPT override { return false; }
    bool hasPeerSession(const char*) const FL_NO_EXCEPT override { return false; }
    u16 estimatedSwarmSize() const FL_NO_EXCEPT override { return 0u; }
    bool broadcastBulletin(fl::net::wifi_portal::BulletinOp, u16, u32) FL_NO_EXCEPT override {
        return false;
    }

    void onStatus(fl::net::WifiPortal::StatusCallback) FL_NO_EXCEPT override {}
    void onCredentialsSaved(fl::net::WifiPortal::CredentialsSavedCallback) FL_NO_EXCEPT override {}
    void onPeerMessage(fl::net::WifiPortal::PeerMessageCallback) FL_NO_EXCEPT override {}
    void onPeerSession(fl::net::WifiPortal::PeerSessionCallback) FL_NO_EXCEPT override {}
    void onBulletinMessage(fl::net::WifiPortal::BulletinCallback) FL_NO_EXCEPT override {}
};

fl::shared_ptr<IWifiPortal> platform_create_wifi_portal() FL_NO_EXCEPT {
    return fl::make_shared<NullWifiPortal>();
}

fl::shared_ptr<IWifiPortal> IWifiPortal::create() FL_NO_EXCEPT {
    return platform_create_wifi_portal();
}

#endif  // !FL_WIFI_PORTAL_HAS_PLATFORM_IMPL

}  // namespace platforms

namespace net {

WifiPortal::WifiPortal() FL_NO_EXCEPT : mImpl(nullptr) {}

WifiPortal::~WifiPortal() FL_NO_EXCEPT = default;

bool WifiPortal::begin(const wifi_portal::Options& options) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->begin(options) : false;
}

void WifiPortal::stop() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->stop();
    }
}

void WifiPortal::poll() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->poll();
    }
}

bool WifiPortal::isActive() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->isActive() : false;
}

bool WifiPortal::isPortalActive() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->isPortalActive() : false;
}

bool WifiPortal::isWifiConnected() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->isWifiConnected() : false;
}

wifi_portal::Status WifiPortal::status() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->status() : wifi_portal::Status::IDLE;
}

wifi_portal::Snapshot WifiPortal::snapshot() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->snapshot() : wifi_portal::Snapshot{};
}

bool WifiPortal::addNetwork(const char* ssid, const char* pass, u8 priority) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->addNetwork(ssid, pass, priority) : false;
}

bool WifiPortal::removeNetwork(const char* ssid) FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->removeNetwork(ssid) : false;
}

bool WifiPortal::pinNetwork(const char* ssid, bool pinned) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->pinNetwork(ssid, pinned) : false;
}

void WifiPortal::reportLinkHealth(bool healthy) FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->reportLinkHealth(healthy);
    }
}

bool WifiPortal::forceReconnect(bool full_radio_cycle) FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->forceReconnect(full_radio_cycle) : false;
}

size_t WifiPortal::copySavedNetworks(fl::span<wifi_portal::SavedNetworkInfo> out) const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->copySavedNetworks(out) : 0u;
}

size_t WifiPortal::copyPeers(fl::span<wifi_portal::PeerInfo> out) const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->copyPeers(out) : 0u;
}

bool WifiPortal::triggerPeerShare() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->triggerPeerShare() : false;
}

void WifiPortal::setRoamingInhibited(bool inhibited) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->setRoamingInhibited(inhibited);
    }
}

bool WifiPortal::setFleetToken(const char* token) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->setFleetToken(token) : false;
}

bool WifiPortal::clearFleetToken() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->clearFleetToken() : false;
}

bool WifiPortal::hasFleetKey() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->hasFleetKey() : false;
}

bool WifiPortal::copySetupPassword(fl::span<char> out) const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) return impl->copySetupPassword(out);
    if (!out.empty()) out[0] = '\0';
    return false;
}

bool WifiPortal::sendPeerMessage(const char* peer_name, const char* payload) FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->sendPeerMessage(peer_name, payload) : false;
}

bool WifiPortal::hasPeerSession(const char* peer_name) const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->hasPeerSession(peer_name) : false;
}

u16 WifiPortal::estimatedSwarmSize() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->estimatedSwarmSize() : 0u;
}

bool WifiPortal::broadcastBulletin(wifi_portal::BulletinOp op, u16 arg, u32 ttl_ms) FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    return impl ? impl->broadcastBulletin(op, arg, ttl_ms) : false;
}

void WifiPortal::onStatus(StatusCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->onStatus(fl::move(cb));
    }
}

void WifiPortal::onCredentialsSaved(CredentialsSavedCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->onCredentialsSaved(fl::move(cb));
    }
}

void WifiPortal::onPeerMessage(PeerMessageCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->onPeerMessage(fl::move(cb));
    }
}

void WifiPortal::onPeerSession(PeerSessionCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->onPeerSession(fl::move(cb));
    }
}

void WifiPortal::onBulletinMessage(BulletinCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IWifiPortal::create();
    }
    fl::shared_ptr<platforms::IWifiPortal> impl = mImpl;
    if (impl) {
        impl->onBulletinMessage(fl::move(cb));
    }
}

}  // namespace net
}  // namespace fl
