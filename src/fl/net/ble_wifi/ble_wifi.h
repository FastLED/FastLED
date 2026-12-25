#pragma once

/// @file fl/net/ble_wifi/ble_wifi.h
/// @brief Permissive BLE GATT Wi-Fi provisioning service for FastLED sketches.
///
/// Mirrors fl::net::Link and fl::net::WorldClock:
///   - Platform-specific NimBLE + ESP-IDF Wi-Fi logic lives in an isolated
///     translation unit (fl/build/platforms.esp.32.ble_wifi+.cpp) so sketches
///     that do not reference fl::net::BleWifi pay 0 bytes flash/RAM.
///   - Anti-brick transaction safety: candidate Wi-Fi credentials are tested
///     in WIFI_STORAGE_RAM first and committed to NVS flash only after an IP
///     address is acquired; failure or timeout automatically restores the
///     previous working Wi-Fi configuration.

#include "fl/stl/function.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {
class IBleWifi;
}  // namespace platforms
}  // namespace fl

namespace fl {
namespace net {
namespace ble_wifi {

/// Lifecycle state of the BLE Wi-Fi provisioner.
enum class Status : u8 {
    IDLE = 0,
    ADVERTISING = 1,
    CONNECTED_BLE = 2,
    SCANNING = 3,
    TESTING_WIFI = 4,
    WIFI_CONNECTED = 5,
    ROLLED_BACK = 6,
    ERROR = 7,
};

/// Thread-safe value snapshot exposed to sketches and serialized to BLE STATUS.
struct Snapshot {
    Status mStatus = Status::IDLE;
    bool mBleConnected = false;
    bool mWifiConnected = false;
    bool mTestingCredentials = false;
    bool mRolledBack = false;
    bool mScanning = false;
    i8 mRssi = 0;
    char mSsid[33] = {};
    char mIp[16] = {};
    char mLastError[48] = {};
};

/// Configuration options for fl::net::BleWifi.
struct Options {
    /// BLE GAP advertising name (nullptr or "" -> auto "FastLED-XXXX" from MAC).
    const char* device_name = nullptr;
    /// Maximum time to wait for DHCP IP when testing new Wi-Fi credentials.
    u32 connect_timeout_ms = 15000u;
    /// Automatically advertise on begin() and resume advertising on BLE disconnect.
    bool auto_advertise = true;
    /// Permissive open GATT (no PIN / pairing / bonding). Set false when locking down later.
    bool permissive = true;
    /// Test new credentials in RAM before committing to NVS flash; restore previous on failure.
    bool rollback_on_failure = true;
};

}  // namespace ble_wifi

/// High-level permissive BLE GATT Wi-Fi provisioning service.
///
/// Designed to coexist with fl::net::Link and fl::net::WorldClock:
///   - Start fl::net::Link::beginWiFi(nullptr, nullptr) FIRST so saved NVS
///     Wi-Fi + OTA always boot independently.
///   - Call begin() to start BLE advertising and attach non-invasively to the
///     existing Wi-Fi STA interface.
///   - Call poll() from loop() to execute queued BLE commands (scan, test,
///     commit, rollback) and invoke callbacks on the main loop thread.
class BleWifi {
  public:
    BleWifi() FL_NO_EXCEPT;
    ~BleWifi() FL_NO_EXCEPT;

    /// Start the BLE Wi-Fi provisioning service.
    bool begin(const ble_wifi::Options& options = ble_wifi::Options()) FL_NO_EXCEPT;

    /// Stop BLE advertising/GATT and unregister Wi-Fi event listeners.
    void stop() FL_NO_EXCEPT;

    /// Drive pending BLE commands, credential test timeouts, and callbacks.
    void poll() FL_NO_EXCEPT;

    bool isActive() const FL_NO_EXCEPT;
    bool isBleConnected() const FL_NO_EXCEPT;
    bool isWifiConnected() const FL_NO_EXCEPT;
    ble_wifi::Status status() const FL_NO_EXCEPT;
    ble_wifi::Snapshot snapshot() const FL_NO_EXCEPT;

    using StatusCallback = fl::function<void(const ble_wifi::Snapshot&)>;
    using CredentialsSavedCallback = fl::function<void(const char* ssid)>;

    void onStatus(StatusCallback cb) FL_NO_EXCEPT;
    void onCredentialsSaved(CredentialsSavedCallback cb) FL_NO_EXCEPT;

  private:
    fl::shared_ptr<fl::platforms::IBleWifi> mImpl;
};

}  // namespace net
}  // namespace fl
