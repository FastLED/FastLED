#pragma once

/// @file fl/net/wifi_portal/protocol.h
/// @brief Pure, platform-independent protocol & roaming engine for fl::net::WifiPortal:
///        - Idiomatic Setup AP SSID formatting & sibling discovery (`FastLED-<Name>-Setup`)
///        - RFC 1035 captive-portal DNS responder packet builder
///        - Minimal HTTP/1.1 request parser & OS captive-probe detector
///        - JSON serializers/parsers for portal API, sibling handoff, and LAN beacons
///        - Fixed-size fleet PeerTable with loop-free generation tracking
///        - CRC32-verified Multi-Wi-Fi CredentialTable with priority & truncated
///          binary exponential backoff
///        - Literature-backed RoamController (EWMA RSSI, minimum dwell timer,
///          3GPP Event A3 hysteresis + Time-to-Trigger, sliding-window flap budget)
///        - Anti-brick CredentialTxn state machine (RAM-test -> commit or rollback)
///        - Embedded single-page dark-themed captive portal HTML

#include "fl/net/wifi_portal/wifi_portal.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace wifi_portal {

static constexpr size_t kMaxSsidLen = 32u;
static constexpr size_t kMaxPassLen = 64u;
static constexpr size_t kStatusBufCap = 448u;
static constexpr size_t kScanBufCap = 1280u;
static constexpr size_t kPeersBufCap = 1024u;
static constexpr size_t kNetworksBufCap = 768u;
static constexpr size_t kPeerPostBufCap = 480u;
static constexpr size_t kChallengeBufCap = 320u;
static constexpr size_t kBeaconBufCap = 192u;
static constexpr size_t kMaxScanEntries = 14u;
static constexpr u32 kPeerExpiryMs = 90000u;
static constexpr size_t kCredentialBlobCap = 12u + kMaxSavedNetworks * 100u + 4u;
static constexpr size_t kFleetKeyBytes = 32u;
static constexpr size_t kFleetKeyHexLen = 64u;
static constexpr size_t kPeerProofBytes = 16u;
static constexpr size_t kPeerProofHexLen = 32u;
static constexpr size_t kChallengeNonceHexLen = 32u;
static constexpr size_t kMaxChallengeClientLen = 64u;
static constexpr u32 kChallengeNonceTtlMs = 30000u;

/// SSID prefix & suffix for idiomatic FastLED Setup AP discovery.
/// Example: "FastLED-Kitchen-Setup", "FastLED-Demo-Setup".
static constexpr const char* kSetupSsidPrefix = "FastLED-";
static constexpr const char* kSetupSsidSuffix = "-Setup";

/// Parsed Wi-Fi credentials from portal POST /api/wifi or sibling POST /api/peer-wifi.
struct Credentials {
    char mSsid[kMaxSsidLen + 1u] = {};
    char mPass[kMaxPassLen + 1u] = {};
    char mFromPeer[25] = {};
    char mNonce[kChallengeNonceHexLen + 1u] = {};
    char mProof[kPeerProofHexLen + 1u] = {};
    u32 mGeneration = 0u;
    u8 mPriority = 150u;
    u8 mHopsLeft = 0u;
    bool mShareWithPeers = true;
    bool mIsRoamSwitch = false;  ///< True if initiated by proactive multi-Wi-Fi roam
};

/// Parsed response from sibling GET /api/peer-challenge?c=<client_str>.
struct PeerChallengeResponse {
    char mName[25] = {};
    char mClient[kMaxChallengeClientLen + 1u] = {};
    char mNonce[kChallengeNonceHexLen + 1u] = {};
    char mProof[kPeerProofHexLen + 1u] = {};
    bool mHasAuth = false;
};

/// Single 2.4 GHz Wi-Fi AP entry (non-sibling network).
struct ScanEntry {
    char mSsid[kMaxSsidLen + 1u] = {};
    i8 mRssi = 0;
    u8 mChannel = 0u;
    bool mOpen = false;
};

/// Parsed minimal HTTP/1.1 request from a captive-portal or sibling client.
struct HttpRequest {
    char mMethod[8] = {};
    char mPath[64] = {};
    char mQuery[96] = {};
    size_t mContentLength = 0u;
    size_t mHeaderEnd = 0u;
    bool mHeadersComplete = false;
};

/// Decoded LAN UDP fleet beacon.
struct BeaconMessage {
    char mName[25] = {};
    char mIp[16] = {};
    i8 mRssi = 0;
};

/// Transaction decision returned by CredentialTxn.
enum class TxnAction : u8 {
    NONE = 0,
    COMMIT = 1,
    ROLLBACK_TIMEOUT = 2,
    ROLLBACK_AUTH_FAIL = 3,
};

/// Internal saved Wi-Fi network slot inside CredentialTable.
struct NetworkRecord {
    char mSsid[kMaxSsidLen + 1u] = {};
    char mPass[kMaxPassLen + 1u] = {};
    u8 mPriority = 100u;
    bool mLastGood = false;
    // RAM-only backoff & telemetry state (never persisted to NVS -> never permanently bricks)
    u8 mConsecutiveFailures = 0u;
    bool mAuthFailed = false;
    bool mHasBackoff = false;
    u32 mBackoffStartedMs = 0u;
    u32 mBackoffDurationMs = 0u;
    i8 mLastSeenRssi = -127;
    bool mHasScanRssi = false;
};

/// Deterministic RAM-test -> commit/rollback transaction tracker.
class CredentialTxn {
  public:
    CredentialTxn() FL_NO_EXCEPT = default;

    void start(const Credentials& creds, u32 now_ms, u32 timeout_ms) FL_NO_EXCEPT;
    void cancel() FL_NO_EXCEPT;
    void markCommitted() FL_NO_EXCEPT;

    TxnAction onWifiConnected(const char* connected_ssid) FL_NO_EXCEPT;
    TxnAction onAuthFailure() FL_NO_EXCEPT;
    TxnAction pollTimeout(u32 now_ms) FL_NO_EXCEPT;

    bool isActive() const FL_NO_EXCEPT { return mActive; }
    const Credentials& pending() const FL_NO_EXCEPT { return mPending; }
    u32 startedMs() const FL_NO_EXCEPT { return mStartedMs; }
    u32 timeoutMs() const FL_NO_EXCEPT { return mTimeoutMs; }

  private:
    Credentials mPending;
    u32 mStartedMs = 0u;
    u32 mTimeoutMs = 15000u;
    bool mActive = false;
};

/// Persistent multi-Wi-Fi credential table with preferential access and
/// truncated binary exponential backoff (anti-wedge).
class CredentialTable {
  public:
    CredentialTable() FL_NO_EXCEPT = default;

    void clear() FL_NO_EXCEPT;

    /// Add or update an SSID. Never evicts `mLastGood` when full.
    bool upsert(const char* ssid, const char* pass, u8 priority,
                bool mark_last_good = false) FL_NO_EXCEPT;

    /// Remove an SSID and scrub its password bytes from RAM.
    bool remove(const char* ssid) FL_NO_EXCEPT;

    /// Mark `ssid` as last-known-good, clearing all failure/backoff counters.
    bool markConnected(const char* ssid) FL_NO_EXCEPT;

    /// Record a failed connection attempt and apply truncated binary
    /// exponential backoff with deterministic per-SSID jitter.
    void recordFailure(const char* ssid, bool auth_failed, u32 now_ms,
                       u32 base_ms, u32 max_ms) FL_NO_EXCEPT;

    /// Clear backoff for `ssid` (e.g. after explicit user portal submission).
    void clearBackoff(const char* ssid) FL_NO_EXCEPT;

    /// Expire elapsed backoff timers (prevents 32-bit uptime wraparound issues).
    void expireBackoffs(u32 now_ms) FL_NO_EXCEPT;

    /// Update observed RSSI from a Wi-Fi scan. Anti-wedge fast recovery: if a
    /// non-auth-failed AP reappears strongly (>= -75 dBm), clear its backoff.
    void onScanObserved(const char* ssid, i8 rssi, u32 now_ms) FL_NO_EXCEPT;

    /// Lookup record by SSID (const).
    const NetworkRecord* find(const char* ssid) const FL_NO_EXCEPT;

    /// Return true if `ssid` is currently quarantined in backoff at `now_ms`.
    bool isBackedOff(const NetworkRecord& rec, u32 now_ms) const FL_NO_EXCEPT;

    /// Return true if any saved network has strictly higher priority than `ssid`.
    bool hasHigherPriorityThan(const char* ssid) const FL_NO_EXCEPT;

    /// Select best available candidate when offline (prefers scanned APs ordered
    /// by priority DESC then RSSI DESC, falling back to unscanned non-backed-off
    /// entries ordered by mLastGood DESC then priority DESC).
    bool selectFailoverCandidate(u32 now_ms, fl::span<const ScanEntry> scan,
                                 NetworkRecord& out) const FL_NO_EXCEPT;

    /// Copy public metadata (no passwords) into `out`.
    size_t copyInfo(fl::span<SavedNetworkInfo> out, u32 now_ms) const FL_NO_EXCEPT;

    /// Encode/decode CRC32-protected versioned blob for NVS storage ("fl_wifi").
    size_t encodeBlob(fl::span<u8> out) const FL_NO_EXCEPT;
    bool decodeBlob(fl::span<const u8> blob) FL_NO_EXCEPT;

    size_t count() const FL_NO_EXCEPT { return mCount; }
    const NetworkRecord* data() const FL_NO_EXCEPT { return mEntries; }

  private:
    NetworkRecord mEntries[kMaxSavedNetworks];
    size_t mCount = 0u;
};

/// Literature-backed anti-hysteresis & anti-flap roaming controller.
/// Implements:
///   - EWMA RSSI smoothing (alpha = 0.25)
///   - Minimum dwell timer (60 s default)
///   - 3GPP TS 36.331 Event A3 hysteresis + Time-to-Trigger (TTT = 3 scans)
///   - Cisco/Aruba sticky RSSI floor (-67 dBm) & promotion RSSI floor (-72 dBm)
///   - Sliding-window anti-flap circuit breaker (max 3 switches / 15 min)
///   - External inhibit lock (e.g. active Link OTA download or captive portal)
class RoamController {
  public:
    static constexpr size_t kMaxSwitchHistory = 8u;

    RoamController() FL_NO_EXCEPT = default;

    void reset() FL_NO_EXCEPT;
    void onConnected(const char* ssid, i8 initial_rssi, u32 now_ms) FL_NO_EXCEPT;
    void onDisconnected() FL_NO_EXCEPT;
    void updateCurrentRssi(i8 rssi) FL_NO_EXCEPT;
    void recordSwitch(u32 now_ms) FL_NO_EXCEPT;
    void setInhibited(bool inhibited) FL_NO_EXCEPT;
    bool isInhibited() const FL_NO_EXCEPT { return mInhibited; }

    i8 ewmaRssi() const FL_NO_EXCEPT;
    bool isFlapBudgetExhausted(u32 now_ms, u8 max_switches, u32 window_ms) const FL_NO_EXCEPT;

    /// Evaluate whether a proactive RAM-tested switch should occur based on
    /// `scan` results. Returns true ONLY after all anti-hysteresis & anti-wedge
    /// gates (inhibit, dwell, flap budget, RSSI floor/margin, TTT) pass.
    bool evaluateProactiveSwitch(const CredentialTable& table,
                                 const char* current_ssid,
                                 fl::span<const ScanEntry> scan,
                                 u32 now_ms,
                                 const Options& opts,
                                 NetworkRecord& out_target) FL_NO_EXCEPT;

  private:
    u32 mConnectedSinceMs = 0u;
    i16 mEwmaRssiQ4 = 0;
    bool mHasEwma = false;
    bool mInhibited = false;
    char mTttSsid[kMaxSsidLen + 1u] = {};
    u8 mTttCount = 0u;
    u32 mSwitchHistoryMs[kMaxSwitchHistory] = {};
    size_t mSwitchHistoryCount = 0u;
};

/// Fixed-size sibling peer registry (zero dynamic allocations).
class PeerTable {
  public:
    PeerTable() FL_NO_EXCEPT = default;

    void clear() FL_NO_EXCEPT;

    void upsertOnlinePeer(const char* name, const char* ip, i8 rssi, u32 now_ms) FL_NO_EXCEPT;
    void upsertSetupPeer(const char* name, const char* ap_ssid, i8 rssi, u32 now_ms) FL_NO_EXCEPT;
    void markShared(const char* ap_ssid, u32 generation) FL_NO_EXCEPT;
    void resetSharedForGeneration(u32 generation) FL_NO_EXCEPT;
    void pruneExpired(u32 now_ms, u32 max_age_ms = kPeerExpiryMs) FL_NO_EXCEPT;
    bool nextUnsharedSetupPeer(PeerInfo& out) const FL_NO_EXCEPT;

    size_t count() const FL_NO_EXCEPT { return mCount; }
    u8 countNeedingWifi() const FL_NO_EXCEPT;
    u8 countShared() const FL_NO_EXCEPT;
    size_t copyTo(fl::span<PeerInfo> out) const FL_NO_EXCEPT;
    const PeerInfo* data() const FL_NO_EXCEPT { return mPeers; }

  private:
    PeerInfo mPeers[kMaxPeers];
    size_t mCount = 0u;
    u32 mShareGeneration = 0u;
};

/// Sanitize `device_name` (alphanumeric, '-', '_') into `out` (<= 18 chars).
void sanitizeDeviceName(const char* raw_name, char* out, size_t cap) FL_NO_EXCEPT;

/// Format the idiomatic Setup AP SSID: `FastLED-<Name>-Setup` (<= 32 bytes).
size_t formatSetupApSsid(const char* device_name, char* out, size_t cap) FL_NO_EXCEPT;

/// Parse `FastLED-<Name>-Setup` into `name_out`.
bool parseSetupApSsid(const char* ssid, char* name_out, size_t name_cap) FL_NO_EXCEPT;

/// Return true if `ssid` equals `own_ap_ssid`.
bool isSelfSetupAp(const char* ssid, const char* own_ap_ssid) FL_NO_EXCEPT;

/// Build an RFC 1035 DNS A-record response pointing any queried domain to `ipv4_be`.
size_t buildCaptiveDnsResponse(fl::span<const u8> query, u32 ipv4_be,
                               fl::span<u8> out) FL_NO_EXCEPT;

/// Parse HTTP/1.1 request line (including query string) and Content-Length header.
bool parseHttpRequest(fl::span<const char> buf, HttpRequest& out) FL_NO_EXCEPT;

/// Extract a URL-safe query parameter (e.g. `c` from `c=Demo-ab12&x=1`).
bool extractQueryParam(const char* query, const char* key, char* out, size_t cap) FL_NO_EXCEPT;

/// Lightweight MCU-universal keyed hash: rotating XOR into the 256-bit high-entropy
/// secret key followed by 4 key-seeded MurmurHash3_x86_32 lanes (128-bit signature).
/// Pulls in zero external cryptographic libraries.
void xorMurmurHash128(fl::span<const u8, kFleetKeyBytes> key,
                      fl::span<const u8> data,
                      fl::span<u8, kPeerProofBytes> out) FL_NO_EXCEPT;
bool constantTimeEquals(fl::span<const u8> a, fl::span<const u8> b) FL_NO_EXCEPT;
bool bytesToLowerHex(fl::span<const u8> bytes, fl::span<char> out_hex) FL_NO_EXCEPT;
bool hexToBytes(const char* hex, fl::span<u8> out_bytes) FL_NO_EXCEPT;

/// Derive a 32-byte fleet secret key from `token`:
///   - If `token` is already a 64-char hex SHA-256 key (from fbuild/fastled.dev),
///     decodes those 32 bytes directly.
///   - Otherwise expands `token` into 32 bytes via rotating-XOR + MurmurHash3.
bool deriveFleetKeyFromToken(const char* token,
                             fl::span<u8, kFleetKeyBytes> out_key) FL_NO_EXCEPT;

/// Compute & verify Setup AP challenge response:
///   xorMurmurHash128(secret_key, "fastled-peer-v1:" + device_name + ":" + client_str)
bool computeChallengeProof(fl::span<const u8, kFleetKeyBytes> key,
                           const char* device_name,
                           const char* client_str,
                           fl::span<char, kPeerProofHexLen + 1u> out_hex) FL_NO_EXCEPT;
bool verifyChallengeProof(fl::span<const u8, kFleetKeyBytes> key,
                          const char* device_name,
                          const char* client_str,
                          const char* proof_hex) FL_NO_EXCEPT;

/// Compute & verify mutual sender proof for POST /api/peer-wifi:
///   xorMurmurHash128(secret_key, "fastled-wifi-v1:" + from_peer + ":" + nonce + ":" + ssid + ":" + pass)
bool computePeerWifiProof(fl::span<const u8, kFleetKeyBytes> key,
                          const char* from_peer,
                          const char* nonce,
                          const char* ssid,
                          const char* pass,
                          fl::span<char, kPeerProofHexLen + 1u> out_hex) FL_NO_EXCEPT;
bool verifyPeerWifiProof(fl::span<const u8, kFleetKeyBytes> key,
                         const char* from_peer,
                         const char* nonce,
                         const char* ssid,
                         const char* pass,
                         const char* proof_hex) FL_NO_EXCEPT;

/// Format & parse GET /api/peer-challenge?c=<client_str> JSON responses.
size_t formatPeerChallengeJson(const char* device_name,
                               const char* client_str,
                               const char* server_nonce,
                               const char* proof_hex,
                               char* out, size_t cap) FL_NO_EXCEPT;
bool parsePeerChallengeJson(fl::span<const u8> payload,
                            PeerChallengeResponse& out) FL_NO_EXCEPT;

/// Return true if `path` is a known iOS/Android/Windows/macOS captive-portal probe.
bool isCaptiveProbePath(const char* path) FL_NO_EXCEPT;

/// Parse JSON payload for POST /api/wifi: {"ssid":"...","pass":"...","priority":150,"share":true}
bool parseWifiPostJson(fl::span<const u8> payload, Credentials& out,
                       char* err_buf, size_t err_cap) FL_NO_EXCEPT;

/// Parse JSON payload for POST /api/forget: {"ssid":"..."}
bool parseForgetPostJson(fl::span<const u8> payload, char* ssid_out, size_t ssid_cap,
                         char* err_buf, size_t err_cap) FL_NO_EXCEPT;

/// Parse JSON payload for POST /api/peer-wifi.
bool parsePeerWifiJson(fl::span<const u8> payload, Credentials& out,
                       char* err_buf, size_t err_cap) FL_NO_EXCEPT;

/// Format JSON body for outbound sibling POST /api/peer-wifi.
size_t formatPeerWifiJson(const Credentials& creds, const char* sender_name,
                          u8 hops_to_send, char* out, size_t cap) FL_NO_EXCEPT;

/// Format JSON bodies for portal HTTP API.
size_t formatStatusJson(const Snapshot& snap, char* out, size_t cap) FL_NO_EXCEPT;
size_t formatScanJson(bool scanning, fl::span<const ScanEntry> nets,
                      const PeerTable& peers, char* out, size_t cap) FL_NO_EXCEPT;
size_t formatPeersJson(const PeerTable& peers, char* out, size_t cap) FL_NO_EXCEPT;
size_t formatSavedNetworksJson(const CredentialTable& table, u32 now_ms,
                               char* out, size_t cap) FL_NO_EXCEPT;

/// Format and parse lightweight LAN UDP fleet discovery beacons.
size_t formatBeaconJson(const char* device_name, const char* ip, i8 rssi,
                        char* out, size_t cap) FL_NO_EXCEPT;
bool parseBeaconJson(fl::span<const u8> payload, BeaconMessage& out) FL_NO_EXCEPT;

/// Return the embedded zero-dependency captive portal HTML page.
const char* portalHtml() FL_NO_EXCEPT;
size_t portalHtmlLen() FL_NO_EXCEPT;

}  // namespace wifi_portal
}  // namespace net
}  // namespace fl
