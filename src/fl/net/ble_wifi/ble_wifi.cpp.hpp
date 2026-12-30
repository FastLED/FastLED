// IWYU pragma: private

/// @file fl/net/ble_wifi/ble_wifi.cpp.hpp
/// @brief fl::net::BleWifi wrapper delegating to fl::platforms::IBleWifi,
///        plus the no-op NullBleWifi fallback on platforms without NimBLE Wi-Fi.

#include "fl/net/ble_wifi/ble_wifi.h"
#include "fl/stl/move.h"
#include "fl/stl/noexcept.h"
#include "platforms/ble_wifi.h"

namespace fl {

namespace platforms {

IBleWifi::~IBleWifi() FL_DTOR_NOEXCEPT = default;

#ifndef FL_BLE_WIFI_HAS_PLATFORM_IMPL

class NullBleWifi : public IBleWifi {
  public:
    NullBleWifi() FL_NO_EXCEPT = default;
    ~NullBleWifi() FL_DTOR_NOEXCEPT override = default;

    bool begin(const fl::net::ble_wifi::Options&) FL_NO_EXCEPT override {
        return false;
    }
    void stop() FL_NO_EXCEPT override {}
    void poll() FL_NO_EXCEPT override {}

    bool isActive() const FL_NO_EXCEPT override { return false; }
    bool isBleConnected() const FL_NO_EXCEPT override { return false; }
    bool isWifiConnected() const FL_NO_EXCEPT override { return false; }
    fl::net::ble_wifi::Status status() const FL_NO_EXCEPT override {
        return fl::net::ble_wifi::Status::IDLE;
    }
    fl::net::ble_wifi::Snapshot snapshot() const FL_NO_EXCEPT override {
        return fl::net::ble_wifi::Snapshot{};
    }

    void onStatus(fl::net::BleWifi::StatusCallback) FL_NO_EXCEPT override {}
    void onCredentialsSaved(fl::net::BleWifi::CredentialsSavedCallback) FL_NO_EXCEPT override {}
};

fl::shared_ptr<IBleWifi> platform_create_ble_wifi() FL_NO_EXCEPT {
    return fl::make_shared<NullBleWifi>();
}

fl::shared_ptr<IBleWifi> IBleWifi::create() FL_NO_EXCEPT {
    return platform_create_ble_wifi();
}

#endif  // !FL_BLE_WIFI_HAS_PLATFORM_IMPL

}  // namespace platforms

namespace net {

BleWifi::BleWifi() FL_NO_EXCEPT : mImpl(nullptr) {}

BleWifi::~BleWifi() FL_NO_EXCEPT = default;

bool BleWifi::begin(const ble_wifi::Options& options) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IBleWifi::create();
    }
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    return impl ? impl->begin(options) : false;
}

void BleWifi::stop() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    if (impl) {
        impl->stop();
    }
}

void BleWifi::poll() FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    if (impl) {
        impl->poll();
    }
}

bool BleWifi::isActive() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    return impl ? impl->isActive() : false;
}

bool BleWifi::isBleConnected() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    return impl ? impl->isBleConnected() : false;
}

bool BleWifi::isWifiConnected() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    return impl ? impl->isWifiConnected() : false;
}

ble_wifi::Status BleWifi::status() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    return impl ? impl->status() : ble_wifi::Status::IDLE;
}

ble_wifi::Snapshot BleWifi::snapshot() const FL_NO_EXCEPT {
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    return impl ? impl->snapshot() : ble_wifi::Snapshot{};
}

void BleWifi::onStatus(StatusCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IBleWifi::create();
    }
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    if (impl) {
        impl->onStatus(fl::move(cb));
    }
}

void BleWifi::onCredentialsSaved(CredentialsSavedCallback cb) FL_NO_EXCEPT {
    if (!mImpl) {
        mImpl = platforms::IBleWifi::create();
    }
    fl::shared_ptr<platforms::IBleWifi> impl = mImpl;
    if (impl) {
        impl->onCredentialsSaved(fl::move(cb));
    }
}

}  // namespace net
}  // namespace fl
