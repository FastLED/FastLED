/// @file platforms/link.h
/// @brief Platform interface for FastLED Link remote OTA updates.
///
/// Mirrors platforms/ota.h: platform implementations override ILink::create()
/// in an isolated translation unit (fl/build/platforms.esp.32.link+.cpp) so
/// sketches that never use fl::net::Link do not link the WiFi/TLS/HTTP stack.

#pragma once

#include "fl/net/link/link.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/function.h"
#include "fl/stl/has_include.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"

// IWYU pragma: begin_keep
#include "platforms/esp/esp_version.h"
#include "platforms/esp/is_esp.h"
// IWYU pragma: end_keep

// Single source of truth for whether a native platform Link backend is compiled
// in its dedicated translation unit (fl/build/platforms.esp.32.link+.cpp).
#if defined(FL_IS_ESP32) && ESP_IDF_VERSION_4_OR_HIGHER && \
    !ESP_IDF_VERSION_6_OR_HIGHER && \
    !defined(FL_IS_ESP_32H2) && !defined(FL_IS_ESP_32P4) && \
    FL_HAS_INCLUDE("esp_http_client.h") && \
    FL_HAS_INCLUDE("esp_netif.h")
#define FL_LINK_HAS_PLATFORM_IMPL
#endif

namespace fl {
namespace platforms {

/// @brief Platform interface for FastLED Link client implementations.
class ILink {
public:
    virtual ~ILink() FL_DTOR_NOEXCEPT;

    /// @brief Factory method to create platform-specific Link instance.
    static fl::shared_ptr<ILink> create() FL_NO_EXCEPT;

    virtual bool begin(const fl::net::link::Options& options) FL_NO_EXCEPT = 0;
    virtual bool beginWiFi(const char* ssid, const char* wifi_pass,
                           const fl::net::link::Options& options) FL_NO_EXCEPT = 0;
    virtual void stop() FL_NO_EXCEPT = 0;
    virtual void poll() FL_NO_EXCEPT = 0;

    virtual void onProgress(fl::function<void(size_t, size_t)> callback) FL_NO_EXCEPT = 0;
    virtual void onError(fl::function<void(const char*)> callback) FL_NO_EXCEPT = 0;
    virtual void onStatus(fl::function<void(fl::net::link::Status)> callback) FL_NO_EXCEPT = 0;
    virtual void onBeforeReboot(fl::function<void()> callback) FL_NO_EXCEPT = 0;

    virtual bool isConnected() const FL_NO_EXCEPT = 0;
    virtual bool isClaimed() const FL_NO_EXCEPT = 0;
    virtual fl::net::link::Status status() const FL_NO_EXCEPT = 0;
};

fl::shared_ptr<ILink> platform_create_link() FL_NO_EXCEPT;

}  // namespace platforms
}  // namespace fl
