/// @file platforms/world_clock.h
/// @brief Platform interface for fl::net::WorldClock (SNTP + IP geolocation + NVS).
///
/// Mirrors platforms/link.h: platform implementations override
/// IWorldClock::create() in an isolated translation unit
/// (fl/build/platforms.esp.32.world_clock+.cpp) so sketches that never use
/// fl::net::WorldClock pay 0 bytes flash/RAM.

#pragma once

#include "fl/net/world_clock/world_clock.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/function.h"
#include "fl/stl/has_include.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"

// IWYU pragma: begin_keep
#include "platforms/esp/esp_version.h"
#include "platforms/esp/is_esp.h"
// IWYU pragma: end_keep

// Single source of truth for whether a native platform WorldClock backend is
// compiled in its dedicated TU (fl/build/platforms.esp.32.world_clock+.cpp).
#if defined(FL_IS_ESP32) && ESP_IDF_VERSION_4_OR_HIGHER && \
    !ESP_IDF_VERSION_6_OR_HIGHER && \
    !defined(FL_IS_ESP_32H2) && !defined(FL_IS_ESP_32P4) && \
    FL_HAS_INCLUDE("esp_http_client.h") && \
    FL_HAS_INCLUDE("esp_netif.h")
#define FL_WORLD_CLOCK_HAS_PLATFORM_IMPL
#endif

namespace fl {
namespace platforms {

/// Platform interface for fl::net::WorldClock implementations.
class IWorldClock {
  public:
    virtual ~IWorldClock() FL_DTOR_NOEXCEPT;

    static fl::shared_ptr<IWorldClock> create() FL_NO_EXCEPT;

    virtual bool begin(const fl::net::world_clock::Options& options) FL_NO_EXCEPT = 0;
    virtual bool beginWiFi(const char* ssid, const char* wifi_pass,
                           const fl::net::world_clock::Options& options) FL_NO_EXCEPT = 0;
    virtual void stop() FL_NO_EXCEPT = 0;
    virtual void poll() FL_NO_EXCEPT = 0;

    virtual bool isTimeValid() const FL_NO_EXCEPT = 0;
    virtual bool hasLocation() const FL_NO_EXCEPT = 0;
    virtual i64 utcEpoch() const FL_NO_EXCEPT = 0;
    virtual fl::GeoLocation location() const FL_NO_EXCEPT = 0;
    virtual fl::net::world_clock::Snapshot snapshot() const FL_NO_EXCEPT = 0;
    virtual fl::net::world_clock::Status status() const FL_NO_EXCEPT = 0;

    virtual bool setLocation(fl::GeoLocation loc, const char* posix_tz,
                             i32 utc_offset_sec, bool persist) FL_NO_EXCEPT = 0;
    virtual void refreshLocation() FL_NO_EXCEPT = 0;

    virtual void onReady(fl::net::WorldClock::ReadyCallback cb) FL_NO_EXCEPT = 0;
    virtual void onStatus(fl::net::WorldClock::StatusCallback cb) FL_NO_EXCEPT = 0;
    virtual void onError(fl::net::WorldClock::ErrorCallback cb) FL_NO_EXCEPT = 0;
};

fl::shared_ptr<IWorldClock> platform_create_world_clock() FL_NO_EXCEPT;

}  // namespace platforms
}  // namespace fl
