// IWYU pragma: private

// Network Detection API Implementation
// Uses weak symbol fallback pattern to gracefully handle builds without
// network components (WiFi, Ethernet, Bluetooth)

#include "platforms/esp/32/drivers/rmt/rmt_5/network_detector.h"

#if FASTLED_RMT5

#include "fl/stl/atomic.h"
#include "fl/stl/chrono.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/cstring.h"
#include "fl/stl/noexcept.h"

// Use ESP-IDF SoC capability macros to detect hardware features
// These are defined in soc/soc_caps.h for each chip variant
FL_EXTERN_C_BEGIN
// IWYU pragma: begin_keep
#include "soc/soc_caps.h"
// IWYU pragma: end_keep
FL_EXTERN_C_END

// Platform capability detection using SoC macros
#ifndef SOC_WIFI_SUPPORTED
#define SOC_WIFI_SUPPORTED 0
#endif

#ifndef SOC_EMAC_SUPPORTED
#define SOC_EMAC_SUPPORTED 0
#endif

#ifndef SOC_BT_SUPPORTED
#define SOC_BT_SUPPORTED 0
#endif

// Map SoC capabilities to FastLED feature flags
#define FASTLED_RMT_WIFI_CAPABLE_PLATFORM SOC_WIFI_SUPPORTED
#define FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM SOC_EMAC_SUPPORTED
#define FASTLED_RMT_BLUETOOTH_CAPABLE_PLATFORM SOC_BT_SUPPORTED

// Bluetooth enabled requires both hardware support AND build config enabled
#ifndef FL_ESP_32_BLUETOOTH_ENABLED
#if FASTLED_RMT_BLUETOOTH_CAPABLE_PLATFORM && defined(CONFIG_BT_ENABLED)
#define FL_ESP_32_BLUETOOTH_ENABLED 1
#else
#define FL_ESP_32_BLUETOOTH_ENABLED 0
#endif
#endif

//=============================================================================
// ESP-IDF Includes (Platform-Specific)
//=============================================================================

#if FASTLED_RMT_WIFI_CAPABLE_PLATFORM || FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM
FL_EXTERN_C_BEGIN
#include "esp_err.h"
#include "esp_netif.h"
FL_EXTERN_C_END
#endif

#if FL_ESP_32_BLUETOOTH_ENABLED
FL_EXTERN_C_BEGIN
#include "esp_bt.h"
FL_EXTERN_C_END
#endif
namespace fl {


//=============================================================================
// Shared esp_netif Weak Symbols & Serialized TCPIP Scan Helpers
//=============================================================================

#if FASTLED_RMT_WIFI_CAPABLE_PLATFORM || FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM

// Weak symbol declarations for the esp_netif functions used to detect Wi-Fi
// and Ethernet.
//
// Wi-Fi is detected through esp_netif, never through esp_wifi_* (#4791). On
// classic ESP32 Arduino the core's Bluetooth/PHY init already extracts
// libnet80211's ieee80211_api.o, so a weak esp_wifi_get_mode reference always
// resolves; merely referencing it keeps ~1.3 KB of Wi-Fi BSS (s_wifi_nvs) and
// its call chain alive in every sketch. libesp_netif's objects are only
// extracted when the application brings up a network stack (Arduino WiFi,
// fl::wifi, IDF esp_netif_create_default_wifi_*), so these stay null and cost
// nothing in sketches without networking.
FL_EXTERN_C_BEGIN

FL_LINK_WEAK size_t esp_netif_get_nr_of_ifs(void);
FL_LINK_WEAK esp_err_t esp_netif_tcpip_exec(esp_netif_callback_fn fn, void* ctx);
FL_LINK_WEAK esp_netif_t* esp_netif_next_unsafe(esp_netif_t* netif);
FL_LINK_WEAK esp_netif_t* esp_netif_get_handle_from_ifkey(const char* if_key);
FL_LINK_WEAK const char* esp_netif_get_desc(esp_netif_t* esp_netif);
FL_LINK_WEAK const char* esp_netif_get_ifkey(esp_netif_t* esp_netif);
FL_LINK_WEAK bool esp_netif_is_netif_up(esp_netif_t* esp_netif);
FL_LINK_WEAK esp_err_t esp_netif_get_ip_info(esp_netif_t* esp_netif, esp_netif_ip_info_t* ip_info);

FL_EXTERN_C_END

namespace {

bool noNetifsRegistered() FL_NO_EXCEPT {
    return esp_netif_get_nr_of_ifs != nullptr && esp_netif_get_nr_of_ifs() == 0;
}

bool isEthernetDesc(const char* desc) FL_NO_EXCEPT {
    return desc != nullptr && (fl::strstr(desc, "eth") != nullptr ||
                               fl::strstr(desc, "ETH") != nullptr);
}

#if FASTLED_RMT_WIFI_CAPABLE_PLATFORM
esp_netif_t* wifiNetif(const char* key) FL_NO_EXCEPT {
    if (esp_netif_get_handle_from_ifkey == nullptr) {
        return nullptr;  // esp_netif component not linked
    }
    return esp_netif_get_handle_from_ifkey(key);
}

/// Serialized scan executed inside esp_netif_tcpip_exec() so interface
/// enumeration and all key/description reads cannot race with concurrent
/// interface destruction (ESP-IDF v5.5 esp_netif_next_unsafe contract).
esp_err_t scanNonEthernetNetifInTcpip(void* ctx) FL_NO_EXCEPT {
    bool* found = static_cast<bool*>(ctx);
    *found = false;
    if (esp_netif_next_unsafe == nullptr || esp_netif_get_desc == nullptr) {
        return ESP_OK;
    }
    for (esp_netif_t* n = esp_netif_next_unsafe(nullptr); n != nullptr;
         n = esp_netif_next_unsafe(n)) {
        if (esp_netif_get_ifkey != nullptr) {
            const char* key = esp_netif_get_ifkey(n);
            if (key != nullptr && (fl::strcmp(key, "WIFI_STA_DEF") == 0 ||
                                   fl::strcmp(key, "WIFI_AP_DEF") == 0)) {
                *found = true;
                return ESP_OK;
            }
        }
        if (!isEthernetDesc(esp_netif_get_desc(n))) {
            *found = true;
            return ESP_OK;
        }
    }
    return ESP_OK;
}

esp_err_t checkWifiConnectedInTcpip(void* ctx) FL_NO_EXCEPT {
    bool* connected = static_cast<bool*>(ctx);
    *connected = false;
    esp_netif_t* sta = wifiNetif("WIFI_STA_DEF");
    if (sta == nullptr || esp_netif_is_netif_up == nullptr ||
        esp_netif_get_ip_info == nullptr || !esp_netif_is_netif_up(sta)) {
        return ESP_OK;
    }
    esp_netif_ip_info_t ip_info;
    *connected = esp_netif_get_ip_info(sta, &ip_info) == ESP_OK &&
                 ip_info.ip.addr != 0;
    return ESP_OK;
}
#endif  // FASTLED_RMT_WIFI_CAPABLE_PLATFORM

#if FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM
struct EthernetCheckCtx {
    bool require_ip;
    bool result;
};

esp_err_t checkEthernetInTcpip(void* ctx) FL_NO_EXCEPT {
    auto* state = static_cast<EthernetCheckCtx*>(ctx);
    state->result = false;
    if (esp_netif_next_unsafe == nullptr || esp_netif_get_desc == nullptr) {
        return ESP_OK;
    }
    for (esp_netif_t* n = esp_netif_next_unsafe(nullptr); n != nullptr;
         n = esp_netif_next_unsafe(n)) {
        if (!isEthernetDesc(esp_netif_get_desc(n))) {
            continue;
        }
        if (!state->require_ip) {
            if (esp_netif_is_netif_up != nullptr && esp_netif_is_netif_up(n)) {
                state->result = true;
                return ESP_OK;
            }
        } else {
            esp_netif_ip_info_t ip_info;
            if (esp_netif_get_ip_info != nullptr &&
                esp_netif_get_ip_info(n, &ip_info) == ESP_OK &&
                ip_info.ip.addr != 0) {
                state->result = true;
                return ESP_OK;
            }
        }
    }
    return ESP_OK;
}
#endif  // FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM

}  // namespace

#endif  // FASTLED_RMT_WIFI_CAPABLE_PLATFORM || FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM

//=============================================================================
// WiFi Detection (WiFi-capable platforms only)
//=============================================================================

#if FASTLED_RMT_WIFI_CAPABLE_PLATFORM

bool NetworkDetector::isWiFiActive() FL_NO_EXCEPT {
    // A default Wi-Fi STA or AP interface exists once Wi-Fi has been
    // initialized (Arduino WiFi, fl::wifi and IDF default handlers all create
    // one); custom Wi-Fi netifs are caught by the non-Ethernet scan.
    // Conservative by design: reporting "active" only selects the
    // network-safe RMT configuration. Limitation: raw esp_wifi_start() with
    // no netif at all (e.g. bare-IDF ESP-NOW) is not detected.
    if (noNetifsRegistered()) {
        return false;
    }
    if (esp_netif_tcpip_exec != nullptr && esp_netif_next_unsafe != nullptr &&
        esp_netif_get_desc != nullptr) {
        bool found = false;
        return esp_netif_tcpip_exec(scanNonEthernetNetifInTcpip, &found) ==
                   ESP_OK &&
               found;
    }
    return wifiNetif("WIFI_STA_DEF") != nullptr ||
           wifiNetif("WIFI_AP_DEF") != nullptr;
}

bool NetworkDetector::isWiFiConnected() FL_NO_EXCEPT {
    if (noNetifsRegistered()) {
        return false;
    }
    if (esp_netif_tcpip_exec != nullptr) {
        bool connected = false;
        return esp_netif_tcpip_exec(checkWifiConnectedInTcpip, &connected) ==
                   ESP_OK &&
               connected;
    }
    bool connected = false;
    checkWifiConnectedInTcpip(&connected);
    return connected;
}

#else  // !FASTLED_RMT_WIFI_CAPABLE_PLATFORM

// Non-WiFi platforms (ESP32-C2, etc.) - stub implementations
bool NetworkDetector::isWiFiActive() FL_NO_EXCEPT {
    return false;  // No WiFi hardware
}

bool NetworkDetector::isWiFiConnected() FL_NO_EXCEPT {
    return false;  // No WiFi hardware
}

#endif  // FASTLED_RMT_WIFI_CAPABLE_PLATFORM

//=============================================================================
// Ethernet Detection (Ethernet-capable platforms only)
//=============================================================================

#if FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM

bool NetworkDetector::isEthernetActive() FL_NO_EXCEPT {
    if (noNetifsRegistered() || esp_netif_tcpip_exec == nullptr) {
        return false;
    }
    EthernetCheckCtx state{false, false};
    return esp_netif_tcpip_exec(checkEthernetInTcpip, &state) == ESP_OK &&
           state.result;
}

bool NetworkDetector::isEthernetConnected() FL_NO_EXCEPT {
    if (noNetifsRegistered() || esp_netif_tcpip_exec == nullptr) {
        return false;
    }
    EthernetCheckCtx state{true, false};
    return esp_netif_tcpip_exec(checkEthernetInTcpip, &state) == ESP_OK &&
           state.result;
}

#else  // !FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM

// Non-Ethernet platforms - stub implementations
bool NetworkDetector::isEthernetActive() FL_NO_EXCEPT {
    return false;  // No Ethernet hardware
}

bool NetworkDetector::isEthernetConnected() FL_NO_EXCEPT {
    return false;  // No Ethernet hardware
}

#endif  // FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM

//=============================================================================
// Bluetooth Detection (Bluetooth-capable platforms only)
//=============================================================================

#if FL_ESP_32_BLUETOOTH_ENABLED

// Weak symbol declaration for Bluetooth controller function
FL_EXTERN_C_BEGIN

FL_LINK_WEAK esp_bt_controller_status_t esp_bt_controller_get_status(void);

FL_EXTERN_C_END

bool NetworkDetector::isBluetoothActive() FL_NO_EXCEPT {
    // Check if Bluetooth function is linked (weak symbol resolution)
    if (esp_bt_controller_get_status == nullptr) {
        return false;  // Bluetooth component not linked
    }

    esp_bt_controller_status_t status = esp_bt_controller_get_status();

    // Controller is active only when enabled (not just initialized)
    return (status == ESP_BT_CONTROLLER_STATUS_ENABLED);
}

#else  // !FL_ESP_32_BLUETOOTH_ENABLED

// Non-Bluetooth platforms (ESP32-S2) or Bluetooth disabled in build config - stub implementation
bool NetworkDetector::isBluetoothActive() FL_NO_EXCEPT {
    return false;  // No Bluetooth hardware or Bluetooth disabled in project configuration
}

#endif  // FL_ESP_32_BLUETOOTH_ENABLED

//=============================================================================
// Convenience Methods (All Platforms)
//=============================================================================

#if FASTLED_RMT_WIFI_CAPABLE_PLATFORM || FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM
namespace {

// Last netif scan result (#5713). Every show() and every iteration of the
// channel wait loops asks isAnyNetworkActive(), and each scan is a synchronous
// RPC into the lwIP task. A changed netif count rescans at once; the interval
// catches transitions that keep the count (Ethernet link up/down, or one
// interface replacing another).
//
// Packed into one word so tasks on different cores never see a torn entry:
//   bit 31     entry valid
//   bit 30     network active
//   bits 24-29 netif count (modulo 64)
//   bits 0-23  scan time, millis()
constexpr u32 kNetifRescanMs = 250;
constexpr u32 kNetifCacheValid = 1u << 31;
constexpr u32 kNetifCacheActive = 1u << 30;
constexpr u32 kNetifCacheCountShift = 24;
constexpr u32 kNetifCacheCountMask = 0x3f;
constexpr u32 kNetifCacheTimeMask = 0xffffff;
atomic_u32 gNetifCache(0);

bool isAnyNetifActive() FL_NO_EXCEPT {
    u32 count = 0;
    if (esp_netif_get_nr_of_ifs != nullptr) {
        const size_t registered = esp_netif_get_nr_of_ifs();
        if (registered == 0) {
            gNetifCache.store(0, memory_order_relaxed);  // scan the next interface
            return false;
        }
        count = static_cast<u32>(registered) & kNetifCacheCountMask;
    }
    const u32 now = millis() & kNetifCacheTimeMask;
    const u32 key = kNetifCacheValid | (count << kNetifCacheCountShift);
    const u32 cached = gNetifCache.load(memory_order_relaxed);
    if ((cached & ~(kNetifCacheActive | kNetifCacheTimeMask)) == key &&
        ((now - cached) & kNetifCacheTimeMask) < kNetifRescanMs) {
        return (cached & kNetifCacheActive) != 0;
    }
    const bool active = NetworkDetector::isWiFiActive() ||
                        NetworkDetector::isEthernetActive();
    gNetifCache.store(key | (active ? kNetifCacheActive : 0) | now,
                      memory_order_relaxed);
    return active;
}

}  // namespace
#endif  // FASTLED_RMT_WIFI_CAPABLE_PLATFORM || FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM

bool NetworkDetector::isAnyNetworkActive() FL_NO_EXCEPT {
#if FASTLED_RMT_WIFI_CAPABLE_PLATFORM || FASTLED_RMT_ETHERNET_CAPABLE_PLATFORM
    if (isAnyNetifActive()) {
        return true;
    }
#endif
    return isBluetoothActive();
}

bool NetworkDetector::isAnyNetworkConnected() FL_NO_EXCEPT {
    return isWiFiConnected() || isEthernetConnected();
}

} // namespace fl

#endif  // FASTLED_RMT5
