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
#include "fl/stl/singleton.h"
#include "platforms/esp/32/net/netif_ip.h"
#include "platforms/esp/32/net/wifi_sta_config.hpp"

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

// Bounded auto-reconnect before declaring FAILED. Enough to ride out a
// slow AP boot on the dual-device bench without wedging the caller.
constexpr int kMaxStaRetries = 6;

struct WifiState {
    Status status = Status::IDLE;
    esp_netif_t *sta_netif = nullptr;
    esp_netif_t *ap_netif = nullptr;
    bool driver_started = false;
    bool ap_active = false;
    bool sta_requested = false;
    bool handlers_registered = false;
    int retries = 0;
};

WifiState& wifiState() FL_NO_EXCEPT {
    return fl::Singleton<WifiState>::instance();
}

void wifiEventHandler(void *, esp_event_base_t base, i32 id, void *) FL_NO_EXCEPT {
    WifiState& state = wifiState();
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            esp_wifi_connect();
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            if (state.sta_requested && state.retries < kMaxStaRetries) {
                ++state.retries;
                state.status = Status::CONNECTING;
                esp_wifi_connect();
            } else if (state.sta_requested) {
                state.status = Status::FAILED;
            }
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        state.retries = 0;
        state.status = Status::CONNECTED;
    }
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

bool applyMode() FL_NO_EXCEPT {
    WifiState& state = wifiState();
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (state.sta_requested && state.ap_active) {
        mode = WIFI_MODE_APSTA;
    } else if (state.sta_requested) {
        mode = WIFI_MODE_STA;
    } else if (state.ap_active) {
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

    wifi_config_t cfg;
    fl::memset(&cfg, 0, sizeof(cfg));
    fl::platforms::preferStrongestWifiAp(cfg.sta);
    fl::strncpy(reinterpret_cast<char *>(cfg.sta.ssid), ssid, // ok reinterpret cast - IDF field is uint8_t[]
                sizeof(cfg.sta.ssid) - 1);
    if (password != nullptr) {
        fl::strncpy(reinterpret_cast<char *>(cfg.sta.password), password, // ok reinterpret cast - IDF field is uint8_t[]
                    sizeof(cfg.sta.password) - 1);
    }

    state.sta_requested = true;
    state.retries = 0;
    state.status = Status::CONNECTING;
    if (!applyMode()) {
        return false;
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        FL_WARN("wifi: STA set_config failed: " << esp_err_to_name(err));
        return false;
    }
    err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        FL_WARN("wifi: start failed: " << esp_err_to_name(err));
        return false;
    }
    if (state.driver_started) {
        // Driver was already running (mode change) — STA_START will not
        // re-fire, so kick the join directly.
        esp_wifi_connect();
    }
    state.driver_started = true;
    return true;
}

bool startAp(const char *ssid, const char *password, u8 channel) FL_NO_EXCEPT {
    WifiState& state = wifiState();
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

    state.ap_active = true;
    if (!applyMode()) {
        state.ap_active = false;
        return false;
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_AP, &cfg);
    if (err != ESP_OK) {
        FL_WARN("wifi: AP set_config failed: " << esp_err_to_name(err));
        state.ap_active = false;
        return false;
    }
    err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        FL_WARN("wifi: start failed: " << esp_err_to_name(err));
        state.ap_active = false;
        return false;
    }
    state.driver_started = true;
    if (state.status == Status::IDLE ||
        state.status == Status::UNSUPPORTED) {
        state.status = Status::AP_ACTIVE;
    }
    return true;
}

void stop() FL_NO_EXCEPT {
    WifiState& state = wifiState();
    state.sta_requested = false;
    state.ap_active = false;
    if (state.driver_started) {
        esp_wifi_stop();
        applyMode();  // both flags are clear: WIFI_MODE_NULL
        state.driver_started = false;
    }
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
    state.status = Status::IDLE;
}

Status status() FL_NO_EXCEPT {
    return wifiState().status;
}

bool isConnected() FL_NO_EXCEPT {
    return wifiState().status == Status::CONNECTED;
}

fl::string ipAddress() FL_NO_EXCEPT {
    return wifiState().sta_netif ? netifIp("WIFI_STA_DEF") : fl::string();
}

fl::string apIpAddress() FL_NO_EXCEPT {
    return wifiState().ap_netif ? netifIp("WIFI_AP_DEF") : fl::string();
}

} // namespace wifi
} // namespace net
} // namespace fl

#endif // FL_WIFI_AVAILABLE && FL_IS_ESP32
