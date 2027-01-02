#pragma once

/// @file fl/net/wifi_portal/wifi_portal.h
/// @brief Auto-AP captive portal Wi-Fi recovery, multi-Wi-Fi preferential
///        credential table with anti-hysteresis / anti-wedge safeguards, and
///        opt-in fleet credential sharing (zero Bluetooth/NimBLE).
///
/// Mirrors fl::net::Link and fl::net::WorldClock:
///   - Platform-specific ESP-IDF Wi-Fi AP/STA + non-blocking DNS/HTTP/UDP
///     logic lives in an isolated translation unit
///     (fl/build/platforms.esp.32.wifi_portal+.cpp) so sketches that do not
///     reference fl::net::WifiPortal pay 0 bytes flash/RAM.
///   - Zero NimBLE/Bluetooth footprint: works on every Wi-Fi ESP32 variant
///     (including ESP32-S2) and opens natively on iOS/Android/desktop via OS
///     captive-portal auto-detection.
///   - Idiomatic Setup AP convention: `FastLED-<Name>-Setup` (e.g.
///     `FastLED-Kitchen-Setup`, `FastLED-Demo-Setup`), only brought up when
///     STA has no saved SSID or stays offline past `offline_grace_ms`.
///   - Multi-Wi-Fi credential table ("fl_wifi" NVS namespace, CRC32-checked)
///     with preferential priority ranking, EWMA RSSI filtering, 3GPP Event A3
///     hysteresis + Time-to-Trigger (TTT), minimum dwell timer, sliding-window
///     anti-flap circuit breaker, and truncated binary exponential backoff.
///   - Anti-brick / anti-wedge guarantees:
///       1) Every credential update and proactive roam runs through RAM-test +
///          automatic rollback to the last verified config on failure/timeout.
///       2) Proactive roaming is inhibited during OTA (`setRoamingInhibited`),
///          active portal sessions, credential tests, and sibling sharing.
///       3) ESP-IDF's native WIFI_STORAGE_FLASH STA config stays synced to the
///          last-known-good network and NVS is never erased (`nvs_flash_erase`
///          is never called).
///   - Opt-in fleet sharing (`Options::enable_peer_sharing`, off by default,
///     fleet key required): once a device verifies new credentials, it scans
///     for nearby `FastLED-*-Setup` siblings, hands off the credentials via
///     HTTP `POST /api/peer-wifi` (with hop limit & generation dedup), and
///     returns to STA mode. Sibling handoffs use authenticated encryption.

#include "fl/stl/function.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {
class IWifiPortal;
}  // namespace platforms
}  // namespace fl

namespace fl {
namespace net {
namespace wifi_portal {

/// Maximum number of discovered sibling peers held in the partial peer view.
static constexpr size_t kMaxPeers = 12u;

/// Fixed RAM cache size for concurrent bidirectional P2P session keys.
/// Swarms of any size N > 8 degrade gracefully via partial peer views,
/// tenure-protected LRU rotation, and on-demand session key regeneration.
static constexpr u8 kMaxPeerSessions = 8u;

/// Maximum payload bytes in a single bidirectional authenticated P2P message.
static constexpr size_t kMaxPeerMessageLen = 160u;

/// Maximum number of saved Wi-Fi networks in the multi-Wi-Fi credential table.
static constexpr size_t kMaxSavedNetworks = 6u;

/// Lifecycle state of the Wi-Fi captive portal & fleet provisioner.
enum class Status : u8 {
    IDLE = 0,
    ONLINE = 1,          ///< STA connected; setup AP dormant; LAN beacons active
    PORTAL_ACTIVE = 2,   ///< Offline past grace period; Setup AP + captive portal live
    SCANNING = 3,        ///< Scanning 2.4 GHz networks & sibling Setup APs
    TESTING_WIFI = 4,    ///< RAM-testing candidate STA credentials
    SHARING_PEERS = 5,   ///< Propagating verified credentials to sibling Setup APs
    ROLLED_BACK = 6,     ///< Candidate credentials failed; previous config restored
    ERROR = 7,
};

/// Opcodes for the 802.11 SSID Bulletin-Board "Punch-Through" Broadcast Beacon
/// (`FLB1-<O><SSSS>-<NNNN>-<TTTTTTTT>-<AAAA>`, <= 32 ASCII bytes).
/// Semantics: "ignore this SSID name for internet; check the bulletin board /
/// peer rescue for an important message." Received during non-blocking STA scans
/// even by devices locked onto an isolated or zombie Wi-Fi connection.
enum class BulletinOp : u8 {
    UNKNOWN = 0,
    SOS_NEED_CREDS = 1,   ///< 'S': distressed node requesting Wi-Fi credentials
    CREDS_READY = 2,      ///< 'R': rescuer announcing fresh verified credentials
    RECONNECT_NUDGE = 3,  ///< 'N': fleet-signed punch-through BSSID/SSID reconnect nudge
    BULLETIN_CHECK = 4,   ///< 'B': fleet-signed alert to check bulletin board / Link
};

/// Parsed 802.11 SSID Bulletin-Board punch-through message.
struct BulletinMessage {
    BulletinOp mOp = BulletinOp::UNKNOWN;
    u16 mSeq = 0u;
    u16 mSourceHash = 0u;
    u16 mArg = 0u;        ///< Target node hash (0 = fleet-wide) or 16-bit bulletin code
    char mTagHex[9] = {}; ///< First four HMAC-SHA256 bytes as hex
    i8 mRssi = 0;
    bool mAuthenticated = false;
};

/// Discovered sibling FastLED device (either online on LAN or in Setup AP mode).
struct PeerInfo {
    char mName[25] = {};      ///< Link / device name (e.g. "Kitchen", "Demo")
    char mApSsid[33] = {};    ///< Setup AP SSID when mNeedsWifi is true
    char mIp[16] = {};        ///< LAN IPv4 address when online
    i8 mRssi = 0;             ///< Signal strength in dBm
    bool mNeedsWifi = false;  ///< True if seen advertising FastLED-<Name>-Setup
    bool mShared = false;     ///< True if credentials were shared in current gen
    bool mSecured = false;    ///< Its setup network needs a password (WPA2 or better)
    u32 mLastSeenMs = 0u;     ///< Monotonic timestamp (ms) of last observation
};

/// Public metadata for a saved Wi-Fi network (never exposes plaintext password).
struct SavedNetworkInfo {
    char mSsid[33] = {};
    u8 mPriority = 100u;           ///< Higher = more preferred (0..255)
    bool mLastGood = false;        ///< Most recently verified working network
    bool mPinned = false;          ///< Golden fallback slot; never evicted when full
    bool mBackedOff = false;       ///< Temporarily quarantined after failures
    u8 mConsecutiveFailures = 0u;  ///< RAM-only failure count
    i8 mLastSeenRssi = 0;          ///< Last observed scan RSSI (dBm)
};

/// Thread-safe value snapshot exposed to sketches and serialized to /api/status.
struct Snapshot {
    Status mStatus = Status::IDLE;
    bool mPortalActive = false;
    bool mWifiConnected = false;
    bool mTestingCredentials = false;
    bool mSharingPeers = false;
    bool mRolledBack = false;
    bool mScanning = false;
    bool mRoamingFrozen = false;   ///< True when anti-flap budget exhausted or inhibited
    bool mHasFleetKey = false;     ///< True when a 256-bit fleet key is loaded
    bool mKeyUnreadable = false;   ///< Key storage failed. A key already loaded stays in use
    bool mCanShare = false;        ///< Sharing is enabled and a fleet key is loaded
    bool mLinkHealthy = true;      ///< False when L3/Link health watchdog detects zombie Wi-Fi
    bool mBulletinBroadcastActive = false;  ///< True while emitting an FLB1-* SSID beacon
    i8 mRssi = 0;
    u8 mSavedNetworkCount = 0u;
    u8 mPeerCount = 0u;            ///< Partial-view count of discovered peers (<= kMaxPeers)
    u8 mPeerSessionCount = 0u;     ///< Active RAM-only P2P session keys (<= kMaxPeerSessions)
    u16 mEstimatedSwarmSize = 0u;  ///< Heuristic swarm size estimate across partial views (IP-deduped)
    u8 mQuarantinedIpCount = 0u;   ///< Active bad-actor / flood-quarantined source IPs
    u32 mDroppedFloodPackets = 0u; ///< Total packets dropped by flood/Sybil hardening
    u32 mBulletinsReceived = 0u;   ///< Total accepted FLB1-* punch-through beacons
    u8 mPeersNeedingWifi = 0u;
    u8 mPeersSharedCount = 0u;
    u8 mZombieEscalations = 0u;    ///< Current L3/Link zombie escalation level (0..3)
    u8 mRadioCycles = 0u;          ///< Total full Wi-Fi radio reset cycles performed
    char mDeviceName[25] = {};
    char mApSsid[33] = {};
    char mSsid[33] = {};
    char mIp[16] = {};
    char mLastError[48] = {};
};

/// Configuration options for fl::net::WifiPortal.
struct Options {
    /// Device / Link name used in `FastLED-<Name>-Setup` and fleet beacons.
    /// If nullptr or empty, falls back to "Node-XXXX" from the chip MAC.
    const char* device_name = nullptr;

    /// Dedicated NVS namespace for the CRC32-protected multi-Wi-Fi credential
    /// table (strictly separate from "fl_link" and "fl_time").
    const char* wifi_table_namespace = "fl_wifi";

    /// Read-only NVS namespace where fl::net::Link stores the pairing token
    /// hash ("fkey") obtained from fbuild / fastled.dev pairing.
    ///
    /// An older build hashed any pairing token, even a short one. Such a key
    /// stays in NVS, looks like any other and can be guessed offline from one
    /// recorded packet. If a device was ever paired with a token under 20
    /// characters, pair it again or call setFleetToken() with a new random key.
    const char* link_nvs_namespace = "fl_link";

    /// Use the random 64-hex key from fbuild pairing. An explicit key wins
    /// over Link. begin() rejects a nonempty token shorter than 20 characters.
    /// Length alone cannot protect a predictable token from offline guessing.
    ///
    /// The setup network's password is derived from this key, so it is the same
    /// on every controller in the fleet and changes when the key does. Without a
    /// key the setup network is open.
    const char* fleet_token = nullptr;

    /// Wait this long while STA is disconnected before bringing up Setup AP.
    /// Avoids flashing an AP during brief router reboots. When no saved SSID
    /// exists in NVS, Setup AP starts immediately regardless of grace period.
    u32 offline_grace_ms = 25000u;

    /// Maximum wait for DHCP IP when RAM-testing candidate Wi-Fi credentials.
    u32 connect_timeout_ms = 15000u;

    /// Keep Setup AP alive briefly after committing credentials so the phone's
    /// captive portal UI receives the final "connected" status JSON cleanly.
    u32 portal_hold_after_save_ms = 4000u;

    /// Periodic LAN UDP broadcast beacon interval while STA is online.
    u32 beacon_interval_ms = 10000u;

    /// UDP port for permissive LAN fleet discovery beacons.
    u16 beacon_port = 41927u;

    /// Maximum multi-hop propagation depth when sharing credentials to
    /// `FastLED-*-Setup` siblings (prevents infinite relay loops). At most 8.
    /// A network received from a sibling keeps the hops it has left, also after a
    /// restart. 0 never passes a network on.
    u8 max_share_hops = 3u;

    /// Share Wi-Fi credentials with `FastLED-*-Setup` siblings, and accept them
    /// from siblings. Off by default. A fleet key is required as well, and the
    /// user can opt a network out on the setup page.
    ///
    /// Sibling handoffs use ChaCha20-Poly1305 without forward secrecy.
    /// Helpers join a setup network with the password derived from the fleet key
    /// and never visit an open one.
    bool enable_peer_sharing = false;

    /// Periodically scan while online (after `min_dwell_ms`, with per-device
    /// jitter and OTA inhibit guard) to find distressed `FastLED-*-Setup`
    /// siblings and autonomously self-heal them with verified credentials.
    /// Does nothing unless `enable_peer_sharing` is on and a fleet key is loaded.
    bool enable_periodic_peer_heal = true;

    /// Base interval (ms) between periodic distressed-peer self-heal scans
    /// while steadily online (0..30 s deterministic per-device stagger added).
    u32 peer_heal_scan_interval_ms = 120000u;

    /// Base cooldown (ms) per distressed Setup AP after a heal attempt (doubles
    /// exponentially on repeat/rejected attempts up to 15 min to prevent
    /// evil-twin or broken-node loops).
    u32 peer_heal_cooldown_ms = 180000u;

    /// Test new credentials in RAM before committing to NVS flash; restore
    /// previous working credentials on failure/timeout.
    bool rollback_on_failure = true;

    /// Enable multi-Wi-Fi credential table failover & conservative preferential
    /// promotion (protected by dwell, EWMA, hysteresis, TTT, and flap budget).
    bool enable_multi_wifi = true;

    /// Minimum dwell time (ms) after connecting to any working network before
    /// proactive preferential switching is considered.
    u32 min_dwell_ms = 60000u;

    /// Background scan cadence (ms) while connected to a backup (non-top) AP
    /// to check if a higher-priority preferred AP has returned.
    u32 roam_scan_interval_ms = 30000u;

    /// 3GPP Event A3 Time-to-Trigger: consecutive scans a candidate must
    /// qualify across before initiating a proactive RAM-tested switch.
    u8 roam_ttt_scans = 3u;

    /// Minimum RSSI (dBm) required on a higher-priority candidate before
    /// proactively leaving a working backup AP.
    i8 promote_min_rssi_dbm = -72;

    /// Sticky comfort floor (dBm): when already on a comfortable link
    /// (>= -67 dBm), never proactively roam to an equal-priority AP.
    i8 sticky_rssi_dbm = -67;

    /// Hysteresis margin (dB) required for an equal-priority AP to beat the
    /// current EWMA-smoothed RSSI.
    i8 rssi_hysteresis_dbm = 10;

    /// Anti-flap circuit breaker: max proactive switches allowed per sliding
    /// window before proactive roaming freezes until the window clears.
    /// Zero disables proactive switching. Values above eight are capped at eight.
    u8 max_switches_per_window = 3u;
    u32 switch_window_ms = 900000u;

    /// Truncated binary exponential backoff bounds (ms) for failed APs.
    u32 backoff_base_ms = 10000u;
    u32 backoff_max_ms = 300000u;

    /// Anti-wedge L3 / Link health watchdog: detects "zombie" Wi-Fi (STA
    /// associated with an IPv4 lease, but Link/gateway/SNTP unreachable) and
    /// escalates cleanly (soft reconnect -> full radio cycle + failover ->
    /// Setup AP + SOS). Set `zombie_timeout_ms = 0` to disable.
    u32 zombie_timeout_ms = 90000u;
    u8 zombie_fail_threshold = 3u;
    u32 health_escalation_cooldown_ms = 60000u;

    /// Enable 802.11 SSID Bulletin-Board "Punch-Through" Beacons (`FLB1-*`).
    /// Periodically scans in the background while STA stays connected (without
    /// disconnecting) and supports time-sliced single-AP beacon emission when
    /// duplicate Wi-Fi SSIDs are not available.
    bool enable_bulletin_beacons = true;
    u32 bulletin_scan_interval_ms = 45000u;
    u32 bulletin_broadcast_ttl_ms = 15000u;
};

}  // namespace wifi_portal

/// High-level Wi-Fi captive portal recovery, multi-Wi-Fi credential table, and
/// opt-in fleet sharing service.
///
/// With a fleet key the setup network is WPA2, with one password for the whole
/// fleet: see copySetupPassword(). Anyone given it can use every setup network in
/// the fleet until the key changes. It does not reveal the key.
/// copySetupPassword() is the reliable way to get it. Builds with `FL_LOG_LEVEL` 1 or higher also
/// print it on the log each time the setup network starts, so remove it before
/// you share a log. Release builds default to 0 and print nothing. Without a key
/// the setup network has no password, and anyone nearby can change the Wi-Fi
/// settings. If storage cannot be read, the portal cannot know whether there is a
/// key: it keeps the one it has, or opens no setup network until a read works.
/// See Snapshot::mKeyUnreadable.
class WifiPortal {
  public:
    WifiPortal() FL_NO_EXCEPT;
    ~WifiPortal() FL_NO_EXCEPT;

    /// Start the Wi-Fi portal, multi-Wi-Fi table, and fleet discovery service.
    bool begin(const wifi_portal::Options& options = wifi_portal::Options()) FL_NO_EXCEPT;

    /// Stop Setup AP, close portal/beacon sockets, and unregister Wi-Fi hooks.
    void stop() FL_NO_EXCEPT;

    /// Drive non-blocking DNS/HTTP portal, STA failover/roam, beacons, and sharing.
    void poll() FL_NO_EXCEPT;

    bool isActive() const FL_NO_EXCEPT;
    bool isPortalActive() const FL_NO_EXCEPT;
    bool isWifiConnected() const FL_NO_EXCEPT;
    wifi_portal::Status status() const FL_NO_EXCEPT;
    wifi_portal::Snapshot snapshot() const FL_NO_EXCEPT;

    /// Add or update a saved Wi-Fi network in the multi-Wi-Fi table (priority 0..255).
    /// Call addNetwork, removeNetwork and pinNetwork after begin(). They return
    /// false if the table cannot be saved. A failed save may leave the change
    /// in RAM until restart.
    bool addNetwork(const char* ssid, const char* pass, u8 priority = 100u) FL_NO_EXCEPT;

    /// Remove a saved Wi-Fi network from the multi-Wi-Fi table.
    bool removeNetwork(const char* ssid) FL_NO_EXCEPT;

    /// Pin or unpin a saved network as a golden fallback slot that can never
    /// be evicted when the multi-Wi-Fi table is full.
    bool pinNetwork(const char* ssid, bool pinned = true) FL_NO_EXCEPT;

    /// Feed L3 / Link reachability health into the anti-wedge zombie watchdog
    /// (`true` resets failure & escalation counters; `false` records a failed
    /// reachability probe). Also wired automatically when `fl::net::Link` runs
    /// alongside `WifiPortal` on ESP32.
    void reportLinkHealth(bool healthy) FL_NO_EXCEPT;

    /// Force a clean STA reconnect (flushing stale BSSID/PMKSA state, and when
    /// `full_radio_cycle` is true, performing a full Wi-Fi stop/start cycle).
    bool forceReconnect(bool full_radio_cycle = false) FL_NO_EXCEPT;

    /// Copy saved networks into `out` (passwords never exposed).
    size_t copySavedNetworks(fl::span<wifi_portal::SavedNetworkInfo> out) const FL_NO_EXCEPT;

    /// Copy discovered fleet peers into `out`.
    size_t copyPeers(fl::span<wifi_portal::PeerInfo> out) const FL_NO_EXCEPT;

    /// Manually initiate a sibling scan & Wi-Fi credential share pass (when
    /// online). Returns false unless sharing is enabled, a fleet key is loaded
    /// and the current network may be passed on. Also returns false for a while
    /// (5 min to 1 h) after several setup APs in a row failed the check.
    bool triggerPeerShare() FL_NO_EXCEPT;

    /// Inhibit all proactive preferential switching (e.g. during Link OTA download).
    void setRoamingInhibited(bool inhibited) FL_NO_EXCEPT;

    /// Prefer a random 64-hex key from fbuild pairing. Other tokens must
    /// contain at least 20 characters and are hashed with SHA-256. Short
    /// tokens are rejected. The key is saved in wifi_table_namespace.
    /// Returns false on a storage error even if the in-memory key changed.
    bool setFleetToken(const char* token) FL_NO_EXCEPT;

    /// Clear any explicitly saved fleet key from `wifi_table_namespace` and
    /// fall back to `"fl_link"` NVS if paired.
    /// Returns false if the local key could not be erased from storage.
    bool clearFleetToken() FL_NO_EXCEPT;

    /// Return true if a 256-bit fleet key is currently loaded.
    bool hasFleetKey() const FL_NO_EXCEPT;

    /// Copy the setup network's password into `out` (20 bytes or more), so the
    /// sketch can show it to the owner. It is the same on every controller in the
    /// fleet, and changes only with the fleet key. Returns false and an empty
    /// string without a fleet key: the setup network is then open, or off while
    /// Snapshot::mKeyUnreadable is set.
    bool copySetupPassword(fl::span<char> out) const FL_NO_EXCEPT;

    /// Send an encrypted and authenticated P2P message over an established
    /// RAM peer session (unicast by peer_name, or nullptr/"*" to broadcast to
    /// all established peers). Triggers on-demand challenge-response rekeying
    /// if a discovered peer does not yet have an established session.
    bool sendPeerMessage(const char* peer_name, const char* payload) FL_NO_EXCEPT;

    /// Return true if an established RAM-only bidirectional session exists for `peer_name`.
    bool hasPeerSession(const char* peer_name) const FL_NO_EXCEPT;

    /// Return the heuristic swarm size estimate (distinct non-quarantined peers
    /// observed across the sliding window, even when swarm size N > 8).
    u16 estimatedSwarmSize() const FL_NO_EXCEPT;

    /// Temporarily emit an 802.11 SSID Bulletin-Board "Punch-Through" Beacon
    /// (`FLB1-*`, <= 32 ASCII bytes) on the single SoftAP interface for `ttl_ms`
    /// (defaults to `options.bulletin_broadcast_ttl_ms`), then restore STA or
    /// Setup AP mode automatically. Control opcodes (`RECONNECT_NUDGE`,
    /// `BULLETIN_CHECK`) are signed with the 256-bit fleet key. Anyone who
    /// records one can replay it to a receiver that has restarted since. For
    /// that reason a receiver obeys at most one reconnect nudge in 10 minutes.
    bool broadcastBulletin(wifi_portal::BulletinOp op, u16 arg = 0u,
                           u32 ttl_ms = 0u) FL_NO_EXCEPT;

    using StatusCallback = fl::function<void(const wifi_portal::Snapshot&)>;
    using CredentialsSavedCallback = fl::function<void(const char* ssid)>;
    using PeerMessageCallback = fl::function<void(const char* from_peer, const char* payload)>;
    using PeerSessionCallback = fl::function<void(const char* peer_name, bool established)>;
    using BulletinCallback = fl::function<void(const wifi_portal::BulletinMessage&)>;

    void onStatus(StatusCallback cb) FL_NO_EXCEPT;
    void onCredentialsSaved(CredentialsSavedCallback cb) FL_NO_EXCEPT;
    void onPeerMessage(PeerMessageCallback cb) FL_NO_EXCEPT;
    void onPeerSession(PeerSessionCallback cb) FL_NO_EXCEPT;
    void onBulletinMessage(BulletinCallback cb) FL_NO_EXCEPT;

  private:
    fl::shared_ptr<fl::platforms::IWifiPortal> mImpl;
};

}  // namespace net
}  // namespace fl
