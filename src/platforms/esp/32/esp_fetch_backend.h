// IWYU pragma: private
#pragma once

// ESP-IDF dependencies stay at this dispatch boundary. Match Link's SDK and
// radio exclusions; P4/H2 and IDF 6 currently use the clean unavailable path.
#include "platforms/esp/is_esp.h"
#include "platforms/esp/esp_version.h"
#include "fl/stl/has_include.h"

#if defined(FL_IS_ESP32) && ESP_IDF_VERSION_4_OR_HIGHER && \
    !ESP_IDF_VERSION_6_OR_HIGHER && !defined(FL_IS_ESP_32P4) && \
    !defined(FL_IS_ESP_32H2) && FL_HAS_INCLUDE("esp_http_client.h") && \
    FL_HAS_INCLUDE("esp_netif.h")
#define FL_FETCH_HAS_ESP_BACKEND

#include "fl/net/http/fetch.h"
namespace fl { namespace platforms {
class EspFetchBackend {
public:
    static fl::task::Promise<fl::net::http::Response> start(
        const fl::string& address, const fl::net::http::FetchOptions& opts) FL_NO_EXCEPT;
};
} }
#endif
