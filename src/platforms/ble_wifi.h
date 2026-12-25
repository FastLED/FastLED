/// @file platforms/ble_wifi.h
/// @brief Platform interface for fl::net::BleWifi (permissive BLE GATT Wi-Fi
///        provisioning with RAM-test and automatic rollback).
///
/// Mirrors platforms/world_clock.h: platform implementations override
/// IBleWifi::create() in an isolated translation unit
/// (fl/build/platforms.esp.32.ble_wifi+.cpp) so sketches that never use
/// fl::net::BleWifi pay 0 bytes flash/RAM.

#pragma once

#include "fl/net/ble_wifi/ble_wifi.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/has_include.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"

// IWYU pragma: begin_keep
#include "platforms/esp/esp_version.h"
#include "platforms/esp/is_esp.h"
#if defined(FL_IS_ESP32) && FL_HAS_INCLUDE("sdkconfig.h")
#include "sdkconfig.h"
#endif
// IWYU pragma: end_keep

// Single source of truth for whether the native ESP32 NimBLE Wi-Fi
// provisioning backend is compiled in its dedicated TU
// (fl/build/platforms.esp.32.ble_wifi+.cpp).
#if defined(FL_IS_ESP32) && ESP_IDF_VERSION_5_OR_HIGHER && \
    defined(CONFIG_BT_ENABLED) && CONFIG_BT_ENABLED && \
    defined(CONFIG_BT_NIMBLE_ENABLED) && CONFIG_BT_NIMBLE_ENABLED && \
    !defined(FL_IS_ESP_32H2) && !defined(FL_IS_ESP_32P4) && \
    FL_HAS_INCLUDE("nimble/nimble_port.h") && \
    FL_HAS_INCLUDE("esp_wifi.h")
#define FL_BLE_WIFI_HAS_PLATFORM_IMPL
#endif

namespace fl {
namespace platforms {

/// Platform interface for fl::net::BleWifi implementations.
class IBleWifi {
  public:
    virtual ~IBleWifi() FL_DTOR_NOEXCEPT;

    static fl::shared_ptr<IBleWifi> create() FL_NO_EXCEPT;

    virtual bool begin(const fl::net::ble_wifi::Options& options) FL_NO_EXCEPT = 0;
    virtual void stop() FL_NO_EXCEPT = 0;
    virtual void poll() FL_NO_EXCEPT = 0;

    virtual bool isActive() const FL_NO_EXCEPT = 0;
    virtual bool isBleConnected() const FL_NO_EXCEPT = 0;
    virtual bool isWifiConnected() const FL_NO_EXCEPT = 0;
    virtual fl::net::ble_wifi::Status status() const FL_NO_EXCEPT = 0;
    virtual fl::net::ble_wifi::Snapshot snapshot() const FL_NO_EXCEPT = 0;

    virtual void onStatus(fl::net::BleWifi::StatusCallback cb) FL_NO_EXCEPT = 0;
    virtual void onCredentialsSaved(fl::net::BleWifi::CredentialsSavedCallback cb) FL_NO_EXCEPT = 0;
};

fl::shared_ptr<IBleWifi> platform_create_ble_wifi() FL_NO_EXCEPT;

}  // namespace platforms
}  // namespace fl
