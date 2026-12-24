#pragma once

/// @file fl/net/world_clock/world_clock.h
/// @brief Automatic UTC time sync (SNTP), IP geolocation, and persistent NVS
///        location/timezone caching for FastLED sketches.
///
/// Mirrors fl::net::Link: platform-specific networking/TLS/NVS lives in an
/// isolated translation unit (fl/build/platforms.esp.32.world_clock+.cpp) so
/// sketches that do not reference fl::net::WorldClock pay 0 bytes flash/RAM.

#include "fl/stl/function.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/stdint.h"
#include "fl/time/solar.h"

namespace fl {
namespace platforms {
class IWorldClock;
}  // namespace platforms
}  // namespace fl

namespace fl {
namespace net {
namespace world_clock {

/// Current lifecycle state of WorldClock.
enum class Status : u8 {
    IDLE = 0,
    WAITING_NETWORK = 1,
    SYNCING_TIME = 2,
    DISCOVERING_LOCATION = 3,
    READY = 4,
    ERROR = 5,
};

/// Provenance of the active geographic location (precedence: MANUAL > PROVISIONED > IP_GEO).
enum class Source : u8 {
    NONE = 0,
    PROVISIONED = 1,  ///< Host-written to NVS during deploy/programming
    IP_GEO = 2,       ///< Discovered via HTTPS IP geolocation & cached in NVS
    MANUAL = 3,       ///< Explicitly supplied by caller via setLocation()
};

/// Thread-safe value snapshot of synchronized time and location.
struct Snapshot {
    i64 mUtcEpoch = 0;
    fl::GeoLocation mLocation;
    i32 mUtcOffsetSec = 0;
    char mPosixTz[64] = {};
    Source mLocationSource = Source::NONE;
    bool mTimeValid = false;
    bool mLocationValid = false;
};

/// Configuration options for fl::net::WorldClock.
struct Options {
    /// Primary HTTPS IP-geolocation JSON endpoint (signed by GTS Root R4).
    const char* geo_url =
        "https://ipwho.is/?fields=success,latitude,longitude,timezone";
    /// Secondary HTTPS fallback endpoint if primary fails (signed by GTS Root R4).
    const char* fallback_geo_url = "https://get.geojs.io/v1/ip/geo.json";
    /// Optional custom root CA PEM for self-hosted geo_url (nullptr uses built-in ~4.5 KB bundle).
    const char* root_cert_pem = nullptr;
    /// Dedicated NVS namespace (kept strictly separate from "fl_link").
    const char* nvs_namespace = "fl_time";
    const char* ntp_server_0 = "time.google.com";
    const char* ntp_server_1 = "time.cloudflare.com";
    const char* ntp_server_2 = "pool.ntp.org";
    u32 sntp_retry_ms = 30000u;
    /// Skip live IP geolocation if NVS cache is newer than this and SSID matches.
    u32 geo_refresh_sec = 86400u;
    bool sync_time = true;
    bool discover_location = true;
    bool apply_posix_tz = true;
    bool allow_insecure_http = false;
};

}  // namespace world_clock

/// High-level automatic UTC clock + IP-geolocated timezone/coordinates manager.
///
/// Designed to compose cleanly with fl::DuskToDawn and fl::net::Link:
///   - Loads cached/provisioned NVS location synchronously in begin() so
///     hasLocation() is immediately true on Frame 1.
///   - Runs SNTP + one-shot IP geolocation on a self-deleting background task
///     (coordinating SNTP safely with fl::net::Link via esp32_sntp).
///   - Call poll() from loop() to dispatch onReady/onStatus/onError callbacks
///     on the main thread; utcEpoch()/location()/snapshot() are always safe
///     to call directly from loop().
class WorldClock {
  public:
    WorldClock() FL_NO_EXCEPT;
    ~WorldClock() FL_NO_EXCEPT;

    /// Start using an already-connected Wi-Fi/network session (e.g. alongside fl::net::Link).
    bool begin(const world_clock::Options& options = world_clock::Options()) FL_NO_EXCEPT;

    /// Connect Wi-Fi STA (pass nullptr/nullptr to reuse credentials saved in NVS) and start.
    bool beginWiFi(const char* ssid, const char* wifi_pass,
                   const world_clock::Options& options = world_clock::Options()) FL_NO_EXCEPT;

    void stop() FL_NO_EXCEPT;
    void poll() FL_NO_EXCEPT;

    bool isTimeValid() const FL_NO_EXCEPT;
    bool hasLocation() const FL_NO_EXCEPT;
    i64 utcEpoch() const FL_NO_EXCEPT;
    fl::GeoLocation location() const FL_NO_EXCEPT;
    world_clock::Snapshot snapshot() const FL_NO_EXCEPT;
    world_clock::Status status() const FL_NO_EXCEPT;

    /// Explicitly set location (and optional POSIX TZ / UTC offset), taking
    /// Source::MANUAL precedence over automatic IP geolocation.
    /// The in-memory override (and process TZ when enabled) is applied
    /// immediately once arguments validate; returns true iff validation
    /// succeeds and (when `persist` is true) durable NVS persistence succeeds.
    bool setLocation(fl::GeoLocation loc, const char* posix_tz = nullptr,
                     i32 utc_offset_sec = 0, bool persist = true) FL_NO_EXCEPT;

    /// Request a fresh background IP geolocation lookup (no-op if not started).
    void refreshLocation() FL_NO_EXCEPT;

    using ReadyCallback = fl::function<void(const world_clock::Snapshot&)>;
    using StatusCallback = fl::function<void(world_clock::Status)>;
    using ErrorCallback = fl::function<void(const char*)>;

    void onReady(ReadyCallback cb) FL_NO_EXCEPT;
    void onStatus(StatusCallback cb) FL_NO_EXCEPT;
    void onError(ErrorCallback cb) FL_NO_EXCEPT;

  private:
    fl::shared_ptr<fl::platforms::IWorldClock> mImpl;
};

}  // namespace net
}  // namespace fl
