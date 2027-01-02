#pragma once

// IWYU pragma: private

#include "platforms/esp/is_esp.h"

#ifdef FL_IS_ESP32

#include "fl/stl/noexcept.h"
#include "platforms/esp/32/bluetooth_active.hpp"

// IWYU pragma: begin_keep
#include <esp_wifi.h>
#include <esp_idf_version.h>
// IWYU pragma: end_keep

namespace fl {
namespace platforms {

inline void applyWifiStationPowerDefault() FL_NO_EXCEPT {
#if ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0)
    if (!bluetoothControllerEnabled()) {
        (void)esp_wifi_set_ps(WIFI_PS_NONE);
    }
#else
    // Older coexistence libraries can abort if Bluetooth starts without modem sleep.
#endif
}

inline void preferStrongestWifiAp(wifi_sta_config_t &sta) FL_NO_EXCEPT {
    // Fast scan stops at the first matching SSID, even if its signal is weak.
    // Scan every channel and rank matches by signal to choose the strongest AP.
    sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
}

} // namespace platforms
} // namespace fl

#endif // FL_IS_ESP32
