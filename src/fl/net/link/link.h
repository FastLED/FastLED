#pragma once

/// @file fl/net/link/link.h
/// @brief FastLED Link remote OTA client for ESP32 controllers.
///
/// Connects outbound to the FastLED Link broker (https://fastled.dev/api/link/)
/// so signed-in owners can deploy firmware by controller name (e.g.
/// `fbuild deploy --ota kitchen`) without tracking IP addresses or opening
/// router ports.
///
/// Key properties:
/// - Outbound-only HTTPS polling with pinned minimal Root CA bundle (~4.5 KB vs
///   ~69 KB full Mozilla bundle).
/// - Zero flash overhead when unused (isolated unity build units).
/// - Non-blocking background FreeRTOS task on ESP32 so LED animations never
///   stall during TLS handshakes or firmware transfers.
/// - Automatic LAN fast path (private IPv4:8131, no credentials sent to LAN
///   peer) with seamless HTTPS cloud relay fallback.
/// - Streams directly into the inactive OTA slot with SHA-256 verification and
///   post-reboot running-slot hash confirmation.
/// - Preserves NVS layout ("fl_link": key/id/len) compatible with existing
///   paired devices.
///
/// Example usage:
/// @code
/// #include <FastLED.h>
/// #include "fl/net/link.h"
///
/// fl::net::Link link;
///
/// void setup() {
///     // Option 1: Connect using Wi-Fi credentials
///     link.beginWiFi("MySSID", "wifi-pass");
///
///     // Option 2: Already provisioned device (saved NVS Wi-Fi credentials)
///     // link.beginWiFi(nullptr, nullptr);
///
///     // Option 3: Network already configured externally
///     // link.begin();
/// }
///
/// void loop() {
///     link.poll();
///     // ... your LED animation code ...
/// }
/// @endcode

#include "fl/stl/function.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/stdint.h"

namespace fl {

namespace platforms {
    class ILink;
}  // namespace platforms

namespace net {
namespace link {

/// @brief Runtime status of the FastLED Link client.
enum class Status : u8 {
    IDLE = 0,             ///< Not started
    WAITING_NETWORK = 1,  ///< Waiting for IP address on station interface
    SYNCING_TIME = 2,     ///< Waiting for SNTP clock sync for TLS validation
    CLAIMING = 3,         ///< Claiming a one-time pairing invitation code
    POLLING = 4,          ///< Online and polling the FastLED Link broker
    DOWNLOADING = 5,      ///< Downloading firmware image (LAN or relay)
    VERIFYING = 6,        ///< Verifying SHA-256 digest before switching slots
    REBOOTING = 7,        ///< Boot partition updated, reboot imminent
    ERROR = 8             ///< Recoverable error encountered (will retry)
};

/// @brief Configuration options for fl::net::Link.
struct Options {
    /// Base URL for the FastLED Link API (must end with '/').
    const char* base_url = "https://fastled.dev/api/link/";

    /// Optional one-time 32-char lowercase hex pairing code from
    /// `fbuild link pair <name>`. Only sent if the broker returns HTTP 401.
    const char* invite_code = nullptr;

    /// Optional custom PEM root CA certificate for self-hosted brokers.
    /// When nullptr, uses the built-in minimal root bundle (~4.5 KB) for
    /// fastled.dev (GTS Root R4, GTS Root R1, ISRG Root X1).
    const char* root_cert_pem = nullptr;

    /// Optional device DHCP hostname (used when beginWiFi() configures STA).
    const char* hostname = nullptr;

    /// NVS namespace storing device key ("key"), last job ("id"), and length
    /// ("len"). Defaults to "fl_link" for compatibility with provisioned units.
    const char* nvs_namespace = "fl_link";

    /// Polling interval in milliseconds once online and time-synced.
    u32 poll_interval_ms = 12000;

    /// Retry interval in milliseconds when waiting for Wi-Fi connection.
    u32 network_retry_ms = 15000;

    /// Retry interval in milliseconds when waiting for SNTP clock sync.
    u32 sntp_retry_ms = 30000;

    /// Allow plaintext LAN download from private IPv4:8131 when offered by the
    /// broker. Chunks stream into the inactive OTA slot before SHA-256
    /// verification completes: a corrupted or spoofed LAN transfer is rejected
    /// before boot-partition selection and will never boot, but it overwrites
    /// any previously bootable recovery image in that inactive slot. Set false
    /// on untrusted LANs to force authenticated HTTPS cloud relay and preserve
    /// the inactive slot.
    bool allow_lan = true;

    /// Allow non-HTTPS base_url (e.g. local test broker on 127.0.0.1 or LAN).
    /// Disabled by default; production deployments should keep this false.
    bool allow_insecure_http = false;

    /// Optional yield (ms) between OTA flash write chunks when LEDs are
    /// actively rendering. With adaptive 16-64 KB chunks, 8 ms adds < 0.25 s
    /// total across a 1.5 MB image while keeping LED animations responsive.
    /// Set to 0 for maximum OTA throughput.
    u32 ota_yield_ms = 8;

    /// Listen on UDP port 8132 for unauthenticated LAN wake nudges from
    /// `fbuild deploy --ota` when allow_lan is true. The UDP packet carries no
    /// credentials or URL; it only triggers an immediate authenticated poll to
    /// base_url (rate-limited to at most once every 2 s).
    bool enable_lan_wake = true;
};

}  // namespace link

/// @brief FastLED Link remote OTA manager.
///
/// Wraps the platform-specific ILink implementation with lazy initialization
/// and zero flash cost on sketches that do not instantiate fl::net::Link.
class Link {
public:
    /// @brief Default constructor (lazy initialization).
    Link() FL_NO_EXCEPT;

    /// @brief Destructor -- stops background polling and releases resources.
    ~Link() FL_NO_EXCEPT;

    /// @brief Start FastLED Link assuming network connectivity is already set up.
    /// @param options Optional Link configuration.
    /// @return true if started successfully, false if unsupported or invalid.
    bool begin(const link::Options& options = link::Options()) FL_NO_EXCEPT;

    /// @brief Start Wi-Fi STA and FastLED Link.
    /// @param ssid Wi-Fi SSID, or nullptr/empty to reconnect using credentials
    ///        already saved in ESP32 NVS.
    /// @param wifi_pass Wi-Fi password (may be nullptr for open networks or when
    ///        reconnecting with saved NVS credentials).
    /// @param options Optional Link configuration.
    /// @return true if started successfully, false if unsupported or invalid.
    bool beginWiFi(const char* ssid, const char* wifi_pass,
                   const link::Options& options = link::Options()) FL_NO_EXCEPT;

    /// @brief Stop FastLED Link background polling.
    /// @note Cancels pending downloads and verification cleanly. Once a verified
    ///       OTA image enters the boot-partition commit phase, stop() cannot
    ///       cancel the pending reboot.
    void stop() FL_NO_EXCEPT;

    /// @brief Poll hook for loop(). On ESP32, Link runs in a background FreeRTOS
    ///        task so poll() has near-zero overhead.
    void poll() FL_NO_EXCEPT;

    using ProgressCallback = fl::function<void(size_t written, size_t total)>;
    using ErrorCallback = fl::function<void(const char* message)>;
    using StatusCallback = fl::function<void(link::Status status)>;
    using BeforeRebootCallback = fl::function<void()>;

    /// @note On ESP32, steady-state callbacks (polling, downloading, verifying,
    ///       progress, reboot) are invoked on the background Link FreeRTOS
    ///       worker task. Synchronous lifecycle notifications -- initial
    ///       WAITING_NETWORK and startup errors from begin()/beginWiFi(), plus
    ///       the IDLE transition from stop() -- are invoked on the caller task.
    ///       Callback setters are mutex-synchronized and safe to call before or
    ///       after begin()/beginWiFi().
    void onProgress(ProgressCallback callback) FL_NO_EXCEPT;
    void onError(ErrorCallback callback) FL_NO_EXCEPT;
    void onStatus(StatusCallback callback) FL_NO_EXCEPT;
    void onBeforeReboot(BeforeRebootCallback callback) FL_NO_EXCEPT;

    /// @brief True once the station interface has obtained an IPv4 address.
    bool isConnected() const FL_NO_EXCEPT;

    /// @brief True once the device has authenticated with the Link broker.
    bool isClaimed() const FL_NO_EXCEPT;

    /// @brief Current runtime status.
    link::Status status() const FL_NO_EXCEPT;

private:
    fl::shared_ptr<fl::platforms::ILink> mImpl;
};

}  // namespace net
}  // namespace fl
