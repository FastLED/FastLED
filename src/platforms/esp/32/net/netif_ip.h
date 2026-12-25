#pragma once

// IWYU pragma: private

/// @file netif_ip.h
/// @brief Read an interface's IPv4 state without racing its destruction.
///
/// Turning Wi-Fi off frees its interfaces, possibly while another task is
/// reading one. From ESP-IDF 5.2 an interface is freed inside the lwIP task, so
/// a lookup and read done together in that task cannot see freed memory (#5712).

#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"

FL_EXTERN_C_BEGIN
// IWYU pragma: begin_keep
#include <esp_idf_version.h>
#include <esp_netif.h>
// IWYU pragma: end_keep
FL_EXTERN_C_END

/// 1 when esp_netif_destroy() runs entirely in the lwIP task.
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 2, 0)
#define FL_NETIF_DESTROY_IS_SERIALIZED 1
#else
#define FL_NETIF_DESTROY_IS_SERIALIZED 0
#endif

namespace fl {
namespace platforms {

struct NetifIp {
    esp_ip4_addr_t ip;  ///< 0 when the interface has no address
    bool up;
};

namespace detail {

struct NetifIpQuery {
    const char* if_key;  ///< nullptr selects the default interface
    NetifIp result;
};

inline esp_err_t readNetifIpInTcpip(void* arg) FL_NO_EXCEPT {
    NetifIpQuery* query = static_cast<NetifIpQuery*>(arg);
    esp_netif_t* netif = nullptr;
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0)
    if (query->if_key == nullptr) {
        netif = esp_netif_get_default_netif();
    }
#endif
    if (query->if_key != nullptr) {
        netif = esp_netif_get_handle_from_ifkey(query->if_key);
    }
    esp_netif_ip_info_t info = {};
    if (netif != nullptr && esp_netif_get_ip_info(netif, &info) == ESP_OK) {
        query->result.ip = info.ip;
        query->result.up = esp_netif_is_netif_up(netif);
    }
    return ESP_OK;
}

} // namespace detail

/// @param if_key e.g. "WIFI_STA_DEF"; nullptr reads the default interface
///        (ESP-IDF 5.1 or later).
/// @return no address and down when the interface does not exist.
inline NetifIp readNetifIp(const char* if_key) FL_NO_EXCEPT {
    detail::NetifIpQuery query = {};
    query.if_key = if_key;
    // The lwIP task only exists once some interface does.
    if (esp_netif_get_nr_of_ifs() > 0) {
#if FL_NETIF_DESTROY_IS_SERIALIZED
        (void)esp_netif_tcpip_exec(detail::readNetifIpInTcpip, &query);
#else
        (void)detail::readNetifIpInTcpip(&query);
#endif
    }
    return query.result;
}

inline bool netifHasUsableIp(const char* if_key) FL_NO_EXCEPT {
    const NetifIp state = readNetifIp(if_key);
    return state.up && state.ip.addr != 0;
}

} // namespace platforms
} // namespace fl

#endif // FL_IS_ESP32
