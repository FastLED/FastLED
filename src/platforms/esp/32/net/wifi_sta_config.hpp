#pragma once

// IWYU pragma: private

#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

#include "fl/stl/noexcept.h"

// IWYU pragma: begin_keep
#include <esp_wifi.h>
// IWYU pragma: end_keep

namespace fl {
namespace platforms {

inline void preferStrongestWifiAp(wifi_sta_config_t &sta) FL_NO_EXCEPT {
    // Fast scan stops at the first matching SSID, even if its signal is weak.
    // Scan every channel and rank matches by signal to choose the strongest AP.
    sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
}

} // namespace platforms
} // namespace fl

#endif // FL_IS_ESP32
