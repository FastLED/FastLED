// IWYU pragma: private

/// @file wifi_esp32.cpp.hpp
/// @brief ESP-IDF implementation of the fl::net::wifi connection API
///        (FastLED#3576 Phase 6). Stubs for other platforms live in
///        fl/net/wifi.cpp.hpp.
///
/// STA joins are asynchronous: connectSta() kicks the driver and
/// returns; WIFI_EVENT / IP_EVENT handlers advance the Status machine
/// (CONNECTING → CONNECTED on GOT_IP; a bounded retry loop on
/// disconnect, then FAILED). SoftAP can coexist (APSTA).

#include "fl/net/wifi.h"
#include "platforms/esp/is_esp.h"

#if FL_WIFI_AVAILABLE && defined(FL_IS_ESP32)

#include "fl/log/log.h"
#include "fl/stl/cstring.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/mutex.h"
#include "fl/stl/singleton.h"
#include "platforms/esp/32/net/netif_ip.h"
#include "platforms/esp/32/net/wifi_sta_config.hpp"
#include "platforms/esp/32/net/wifi_sta_join.h"

FL_EXTERN_C_BEGIN
// IWYU pragma: begin_keep
#include <esp_event.h>
#include <esp_netif.h>
#include <esp_wifi.h>
// IWYU pragma: end_keep
FL_EXTERN_C_END

namespace fl {
namespace net {
namespace wifi {

namespace {

// The event loop compares bases by address, so keep the literal in one place.
esp_event_base_t wifiLifecycleEvent() FL_NO_EXCEPT {
    return "FASTLED_WIFI_LIFECYCLE_EVENT";
}

struct WifiState {
    // Lock order: callers take mOperationMutex then briefly mMutex; the event
    // task takes only mMutex. Callers release mMutex before every SDK call.
    fl::mutex mOperationMutex;
    fl::mutex mMutex;
    fl::platforms::WifiStaJoin mJoin;
    // Caller-only driver flags and interfaces are guarded by mOperationMutex.
    esp_netif_t *sta_netif = nullptr;
    esp_netif_t *ap_netif = nullptr;
    // Station mode intent survives relinquishing the join's retry ownership.
    bool sta_requested = false;
    bool handlers_registered = false;
};

WifiState& wifiState() FL_NO_EXCEPT {
    return fl::Singleton<WifiState>::instance();
}

void wifiEventHandler(void *, esp_event_base_t base, i32 id, void *data) FL_NO_EXCEPT {
    WifiState& state = wifiState();
    fl::unique_lock<fl::mutex> lock(state.mMutex);
    if (base == wifiLifecycleEvent()) {
        if (state.mJoin.barrier(*static_cast<const unsigned *>(data)) &&
            esp_wifi_connect() != ESP_OK) {
            state.mJoin.failed();
        }
    } else if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            state.mJoin.started();
        } else if (id == WIFI_EVENT_STA_STOP) {
            state.mJoin.stopped();
        } else if (id == WIFI_EVENT_STA_CONNECTED) {
            state.mJoin.associated();
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            if (state.mJoin.disconnected() && esp_wifi_connect() != ESP_OK) {
                state.mJoin.failed();
            }
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        state.mJoin.gotIp();
    }
}

// This orders already queued events, not events the closed driver may post later.
// Enqueue-before-return is not a documented esp_wifi_start/stop API guarantee.
bool postLifecycleBarrier(unsigned generation) FL_NO_EXCEPT {
    // The SDK forces a nonblocking send when invoked by the event-loop task.
    // Other callers may wait briefly for a full queue without holding mMutex.
    const bool posted = esp_event_post(wifiLifecycleEvent(), 0, &generation,
                                       sizeof(generation), pdMS_TO_TICKS(100)) == ESP_OK;
    if (!posted) {
        WifiState& state = wifiState();
        fl::unique_lock<fl::mutex> lock(state.mMutex);
        state.mJoin.barrierPostFailed(generation);
    }
    return posted;
}

/// One-time driver + netif + event plumbing. Idempotent.
bool ensureDriver() FL_NO_EXCEPT {
    WifiState& state = wifiState();
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        FL_WARN("wifi: esp_netif_init failed: " << esp_err_to_name(err));
        return false;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        FL_WARN("wifi: event loop create failed: " << esp_err_to_name(err));
        return false;
    }
    if (!state.handlers_registered) {
        if (esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                &wifiEventHandler, nullptr,
                                                nullptr) != ESP_OK ||
            esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                &wifiEventHandler, nullptr,
                                                nullptr) != ESP_OK ||
            esp_event_handler_instance_register(wifiLifecycleEvent(), 0,
                                                &wifiEventHandler, nullptr,
                                                nullptr) != ESP_OK) {
            FL_WARN("wifi: event handler registration failed");
            return false;
        }
        state.handlers_registered = true;
    }
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        FL_WARN("wifi: esp_wifi_init failed: " << esp_err_to_name(err));
        return false;
    }
    return true;
}

bool applyMode(bool apActive) FL_NO_EXCEPT {
    WifiState& state = wifiState();
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (state.sta_requested && apActive) {
        mode = WIFI_MODE_APSTA;
    } else if (state.sta_requested) {
        mode = WIFI_MODE_STA;
    } else if (apActive) {
        mode = WIFI_MODE_AP;
    }
    esp_err_t err = esp_wifi_set_mode(mode);
    if (err != ESP_OK) {
        FL_WARN("wifi: set_mode failed: " << esp_err_to_name(err));
        return false;
    }
    return true;
}

fl::string netifIp(const char *if_key) FL_NO_EXCEPT {
    const fl::platforms::NetifIp state = fl::platforms::readNetifIp(if_key);
    if (state.ip.addr == 0) {
        return fl::string();
    }
    char buf[16];
    esp_ip4addr_ntoa(&state.ip, buf, sizeof(buf));
    return fl::string(buf);
}

} // anonymous namespace

bool connectSta(const char *ssid, const char *password) FL_NO_EXCEPT {
    WifiState& state = wifiState();
    fl::unique_lock<fl::mutex> operation(state.mOperationMutex);
    if (ssid == nullptr || *ssid == '\0') {
        return false;
    }
    if (!ensureDriver()) {
        return false;
    }
    if (state.sta_netif == nullptr) {
        state.sta_netif = esp_netif_create_default_wifi_sta();
        if (state.sta_netif == nullptr) {
            FL_WARN("wifi: STA netif creation failed");
            return false;
        }
    }

    struct Config {
        wifi_config_t mValue = {};
        void clear() FL_NO_EXCEPT {
            volatile u8 *bytes = reinterpret_cast<volatile u8 *>(&mValue); // ok reinterpret cast - scrub credential bytes
            for (size_t i = 0; i < sizeof(mValue); ++i) {
                bytes[i] = 0;
            }
        }
        ~Config() FL_NO_EXCEPT { clear(); }
    } config, previous;
    wifi_config_t &cfg = config.mValue;
    fl::platforms::preferStrongestWifiAp(cfg.sta);
    fl::strncpy(reinterpret_cast<char *>(cfg.sta.ssid), ssid, // ok reinterpret cast - IDF field is uint8_t[]
                sizeof(cfg.sta.ssid) - 1);
    if (password != nullptr) {
        fl::strncpy(reinterpret_cast<char *>(cfg.sta.password), password, // ok reinterpret cast - IDF field is uint8_t[]
                    sizeof(cfg.sta.password) - 1);
    }

    const bool havePrevious = esp_wifi_get_config(WIFI_IF_STA, &previous.mValue) == ESP_OK;
    const char *oldSsid = reinterpret_cast<const char *>(previous.mValue.sta.ssid); // ok reinterpret cast - SDK byte string
    const char *oldPassword = reinterpret_cast<const char *>(previous.mValue.sta.password); // ok reinterpret cast - SDK byte string
    const char *newSsid = reinterpret_cast<const char *>(cfg.sta.ssid); // ok reinterpret cast - SDK byte string
    const char *newPassword = reinterpret_cast<const char *>(cfg.sta.password); // ok reinterpret cast - SDK byte string
    const bool same = havePrevious &&
        fl::strncmp(newSsid, oldSsid, sizeof(cfg.sta.ssid)) == 0 &&
        fl::strncmp(newPassword, oldPassword, sizeof(cfg.sta.password)) == 0;
    previous.clear();
    unsigned generation;
    {
        fl::unique_lock<fl::mutex> lock(state.mMutex);
        if (state.mJoin.keepConnection(same)) {
            state.sta_requested = true;
            return true;
        }
        generation = state.mJoin.begin();
    }
    state.sta_requested = true;
    // Disconnect events are optional when idle or still joining. STOP/START
    // gives every replacement a netif teardown and one ordered join trigger.
    i8 power = 0;
    wifi_mode_t oldMode = WIFI_MODE_NULL;
    (void)esp_wifi_get_mode(&oldMode);
    const bool wasRunning = esp_wifi_get_max_tx_power(&power) == ESP_OK;
    const bool hadAp = wasRunning && (oldMode == WIFI_MODE_AP || oldMode == WIFI_MODE_APSTA);
    bool keepAp;
    {
        fl::unique_lock<fl::mutex> lock(state.mMutex);
        state.mJoin.setApUp(state.mJoin.mApUp || hadAp);
        keepAp = state.mJoin.mApUp;
    }
    // stop() is idempotent for an initialized, stopped driver (ESP_OK).
    const esp_err_t stopError = esp_wifi_stop();
    const auto failJoin = [&]() FL_NO_EXCEPT {
        {
            fl::unique_lock<fl::mutex> lock(state.mMutex);
            state.mJoin.failed(true);
        }
        state.sta_requested = false;
        if (keepAp) {
            (void)esp_wifi_set_mode(WIFI_MODE_AP);
            const bool apStarted = esp_wifi_start() == ESP_OK;
            fl::unique_lock<fl::mutex> lock(state.mMutex);
            state.mJoin.setApUp(apStarted);
        }
        (void)postLifecycleBarrier(generation);
        return false;
    };
    if (stopError != ESP_OK && stopError != ESP_ERR_WIFI_NOT_STARTED) {
        return failJoin();
    }
    if (!applyMode(keepAp)) {
        return failJoin();
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    config.clear();
    if (err != ESP_OK) {
        FL_WARN("wifi: STA set_config failed: " << esp_err_to_name(err));
        return failJoin();
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        FL_WARN("wifi: start failed: " << esp_err_to_name(err));
        return failJoin();
    }
    fl::platforms::applyWifiStationPowerDefault();
    if (!postLifecycleBarrier(generation)) {
        return failJoin();
    }
    return true;
}

bool startAp(const char *ssid, const char *password, u8 channel) FL_NO_EXCEPT {
    WifiState& state = wifiState();
    fl::unique_lock<fl::mutex> operation(state.mOperationMutex);
    if (ssid == nullptr || *ssid == '\0') {
        return false;
    }
    if (!ensureDriver()) {
        return false;
    }
    if (state.ap_netif == nullptr) {
        state.ap_netif = esp_netif_create_default_wifi_ap();
        if (state.ap_netif == nullptr) {
            FL_WARN("wifi: AP netif creation failed");
            return false;
        }
    }

    wifi_config_t cfg;
    fl::memset(&cfg, 0, sizeof(cfg));
    fl::strncpy(reinterpret_cast<char *>(cfg.ap.ssid), ssid, // ok reinterpret cast - IDF field is uint8_t[]
                sizeof(cfg.ap.ssid) - 1);
    cfg.ap.ssid_len = static_cast<u8>(fl::strlen(ssid));
    cfg.ap.channel = (channel >= 1 && channel <= 13) ? channel : 1;
    cfg.ap.max_connection = 4;
    if (password != nullptr && fl::strlen(password) >= 8) {
        fl::strncpy(reinterpret_cast<char *>(cfg.ap.password), password, // ok reinterpret cast - IDF field is uint8_t[]
                    sizeof(cfg.ap.password) - 1);
        cfg.ap.authmode = WIFI_AUTH_WPA2_PSK;
    } else {
        cfg.ap.authmode = WIFI_AUTH_OPEN;
    }

    if (!applyMode(true)) {
        return false;
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    if (err != ESP_OK) {
        FL_WARN("wifi: AP set_config failed: " << esp_err_to_name(err));
        return false;
    }
    err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        FL_WARN("wifi: start failed: " << esp_err_to_name(err));
        return false;
    }
    fl::unique_lock<fl::mutex> lock(state.mMutex);
    state.mJoin.setApUp(true);
    return true;
}

void stop() FL_NO_EXCEPT {
    WifiState& state = wifiState();
    fl::unique_lock<fl::mutex> operation(state.mOperationMutex);
    unsigned generation;
    {
        fl::unique_lock<fl::mutex> lock(state.mMutex);
        generation = state.mJoin.stop();
    }
    state.sta_requested = false;
    (void)esp_wifi_stop();
    (void)applyMode(false);
    // Release the interfaces too, as Arduino's WiFi.mode(WIFI_OFF) does. The RMT
    // driver takes a registered Wi-Fi interface as "Wi-Fi active", so keeping
    // them would hold strips on the reduced channel count for good (#5712).
    // Before ESP-IDF 5.2 freeing one can race a reader on another task, so they
    // stay registered there. Destroying a null interface does nothing.
#if FL_NETIF_DESTROY_IS_SERIALIZED
    esp_netif_destroy_default_wifi(state.sta_netif);
    esp_netif_destroy_default_wifi(state.ap_netif);
    state.sta_netif = nullptr;
    state.ap_netif = nullptr;
#endif
    if (state.handlers_registered) {
        (void)postLifecycleBarrier(generation);
    } else {
        // Nobody would receive the marker, and no old events can reach us.
        fl::unique_lock<fl::mutex> lock(state.mMutex);
        state.mJoin.barrierPostFailed(generation);
    }
}

Status status() FL_NO_EXCEPT {
    WifiState& state = wifiState();
    fl::unique_lock<fl::mutex> lock(state.mMutex);
    return state.mJoin.mStatus;
}

bool isConnected() FL_NO_EXCEPT {
    return status() == Status::CONNECTED;
}

fl::string ipAddress() FL_NO_EXCEPT {
    return netifIp("WIFI_STA_DEF");
}

fl::string apIpAddress() FL_NO_EXCEPT {
    return netifIp("WIFI_AP_DEF");
}

} // namespace wifi
} // namespace net
} // namespace fl

#endif // FL_WIFI_AVAILABLE && FL_IS_ESP32
