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
#include "fl/stl/static_assert.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace wifi_portal {

static constexpr size_t kMaxSsidLen = 32u;
static constexpr size_t kMaxPassLen = 64u;
static constexpr size_t kStatusBufCap = 768u;
static constexpr size_t kScanBufCap = 1280u;
static constexpr size_t kPeersBufCap = 1024u;
static constexpr size_t kNetworksBufCap = 896u;
static constexpr size_t kPeerPostBufCap = 1600u;
static constexpr size_t kChallengeBufCap = 320u;
static constexpr size_t kBeaconBufCap = 512u;
FL_STATIC_ASSERT(kBeaconBufCap >= 2 * (kMaxPeerMessageLen + 16) + 128, "UDP box and envelope");
static constexpr size_t kMaxScanEntries = 24u;
static constexpr size_t kMaxBulletinsPerScan = 8u;
static constexpr size_t kMaxBulletinDedup = 16u;
static constexpr u32 kBulletinNudgeCooldownMs = 600000u;
static constexpr u32 kBulletinDedupExpiryMs = 600000u;  // Unsigned SOS only
static constexpr u16 kBulletinSeqBlock = 32u;           // Numbers reserved per flash write
static constexpr u32 kSoftApPortalWindowMs = 25000u;
static constexpr u32 kSoftApBulletinWindowMs = 5000u;
static constexpr const char* kBulletinSsidPrefix = "FLB1-";
static constexpr u32 kPeerExpiryMs = 90000u;
static constexpr u32 kPeerSessionPendingTtlMs = 10000u;
static constexpr u32 kPeerSessionMinTenureMs = 30000u;
static constexpr u32 kPeerSessionExpiryMs = 180000u;
static constexpr u8 kMaxPendingPeerSessions = 2u;
static constexpr u32 kPendingHoldMs = 2000u;            // A younger inbound handshake is kept
static constexpr u32 kCrossingMs = 2000u;               // How late a crossed CHALLENGE may come
static constexpr size_t kOutboundHandshakes = 4u;       // One is never given to a beacon
static constexpr u32 kHandshakeEvictMs = 1500u;         // Unanswered for this long: replaceable
static constexpr u32 kHandshakeRetryMs = 5000u;         // Per peer and address
static constexpr u8 kMaxResponsesPerPeer = 4u;          // Per name in kFloodBurstWindowMs
static constexpr u32 kRekeyReplyIntervalMs = 1000u;     // Per name and source address
static constexpr size_t kSeenChallenges = 16u;
static constexpr size_t kSentMarks = 8u;                // Recent boxes a REKEY may name
static constexpr size_t kSentMarkBytes = 8u;
static constexpr u32 kSwarmEpochMs = 60000u;
static constexpr size_t kMaxTrackedIps = 8u;
static constexpr size_t kMaxBackoffPeers = 8u;
static constexpr u32 kFloodBurstWindowMs = 10000u;
static constexpr u8 kFloodMaxPktsPerWindow = 12u;
static constexpr u32 kSybilNameWindowMs = 60000u;
static constexpr u8 kSybilMaxNamesPerIp = 2u;
static constexpr u32 kQuarantineBaseMs = 60000u;
static constexpr u32 kQuarantineMaxMs = 300000u;
static constexpr u8 kGlobalMaxHandshakesPerWindow = 8u;
static constexpr u32 kRejoinBackoffBaseMs = 5000u;
static constexpr u32 kRejoinBackoffMaxMs = 60000u;
static constexpr size_t kMaxHealCooldownEntries = 8u;
static constexpr u32 kPeerHealMaxCooldownMs = 900000u;  // 15 min cap
static constexpr u32 kPeerHealStaggerMaxMs = 30000u;    // 0..30 s per-device jitter
static constexpr u32 kPeerHealBusyCooldownMs = 30000u;
static constexpr u32 kPeerHealPauseBaseMs = 300000u;    // After the second failure in a row
static constexpr u32 kPeerHealPauseMaxMs = 3600000u;
static constexpr u32 kSignedSosWindowMs = 300000u;
static constexpr size_t kMaxSignedSos = 4u;
static constexpr size_t kCredentialBlobCap = 12u + kMaxSavedNetworks * 100u + 4u;
static constexpr size_t kFleetKeyBytes = 32u;
static constexpr size_t kFleetKeyHexLen = 64u;
static constexpr size_t kPeerProofBytes = 16u;
static constexpr size_t kPeerProofHexLen = 32u;
static constexpr size_t kKeyHalfHexLen = 32u;
static constexpr size_t kChallengeNonceHexLen = 32u;
static constexpr size_t kMaxChallengeClientLen = 64u;
static constexpr u32 kChallengeNonceTtlMs = 30000u;
static constexpr size_t kStoredChallenges = 3u;
static constexpr u8 kHopsNotLimited = 0xffu;            // NetworkRecord::mHopsLeft of the owner's own entry
static constexpr u8 kMaxShareHops = 8u;                 // Largest hop count a handoff may carry

/// Bring `Options::max_share_hops` into the range a handoff packet allows.
u8 clampShareHops(u8 hops) FL_NO_EXCEPT;

/// SSID prefix & suffix for idiomatic FastLED Setup AP discovery.
/// Example: "FastLED-Kitchen-Setup", "FastLED-Demo-Setup".
static constexpr const char* kSetupSsidPrefix = "FastLED-";
static constexpr const char* kSetupSsidSuffix = "-Setup";

/// Parsed Wi-Fi credentials from portal POST /api/wifi or sibling POST /api/peer-wifi.
struct Credentials {
    char mSsid[kMaxSsidLen + 1u] = {};
    char mPass[kMaxPassLen + 1u] = {};
    char mFromPeer[25] = {};
    u32 mGeneration = 0u;
    u8 mPriority = 150u;
    u8 mHopsLeft = 0u;
    bool mShareWithPeers = true;
    bool mShareChoiceMade = false;  ///< False when the request had no share field
    bool mIsRoamSwitch = false;  ///< True if initiated by proactive multi-Wi-Fi roam
};

/// Single 2.4 GHz Wi-Fi AP entry (non-sibling network).
struct ScanEntry {
    char mSsid[kMaxSsidLen + 1u] = {};
    i8 mRssi = 0;
    u8 mChannel = 0u;
    bool mOpen = false;
};

/// BAD also covers a repeated header, which two parsers could read differently.
enum class HeaderCheck : u8 { MISSING, GOOD, BAD };

/// Parsed minimal HTTP/1.1 request from a captive-portal or sibling client.
struct HttpRequest {
    char mMethod[8] = {};
    char mPath[64] = {};
    char mQuery[96] = {};
    size_t mContentLength = 0u;
    size_t mHeaderEnd = 0u;
    bool mHeadersComplete = false;
    HeaderCheck mHost = HeaderCheck::MISSING;    ///< GOOD: 192.168.4.1
    HeaderCheck mOrigin = HeaderCheck::MISSING;  ///< GOOD: http://192.168.4.1
    HeaderCheck mJson = HeaderCheck::MISSING;    ///< GOOD: Content-Type application/json
};

enum class HttpVerdict : u8 {
    HANDLE,
    REDIRECT,  ///< To http://192.168.4.1/
    REFUSE,    ///< 403, and change nothing
};

/// Decoded LAN UDP fleet beacon.
struct BeaconMessage {
    char mName[25] = {};
    char mIp[16] = {};
    i8 mRssi = 0;
};

/// Bidirectional RAM-only peer session lifecycle state (never persisted to NVS).
enum class PeerSessionState : u8 {
    EMPTY = 0,
    PENDING = 1,      ///< Challenge accepted; awaiting peer ACK
    ESTABLISHED = 2,  ///< Bidirectional session key active in RAM
};

/// Single ephemeral bidirectional peer session stored in RAM only.
/// Reboot discards all keys. A fresh handshake is required.
struct PeerSession {
    char mName[25] = {};
    char mIp[16] = {};
    u8 mSend[32] = {}, mReceive[32] = {}, mAck[32] = {};
    /// Digests of the last boxes sent, indexed by sequence. A REKEY must name one.
    u8 mSentMarks[kSentMarks][kSentMarkBytes] = {};
    char mNonce[kChallengeNonceHexLen + 1u] = {};
    u32 mTxSeq = 0u;
    u32 mLastRxSeq = 0u;
    u32 mLastActiveMs = 0u;
    u32 mOpenedMs = 0u;
    bool mInitiator = false;  ///< Opened by our own CHALLENGE
    PeerSessionState mState = PeerSessionState::EMPTY;
};

/// Unified LAN UDP P2P packet types carried on `beacon_port` (default 41927).
enum class PeerPacketType : u8 {
    UNKNOWN = 0,
    BEACON = 1,     ///< "fl_peer": periodic LAN discovery beacon
    CHALLENGE = 2,  ///< "fl_chal": initiator sends client challenge + ephemeral key half
    RESPONSE = 3,   ///< "fl_resp": responder proves fleet key + sends nonce + key half
    ACK = 4,        ///< "fl_ack":  initiator proves derived session key -> bidirectional open
    MESSAGE = 5,    ///< "fl_msg": encrypted payload and authenticated sequence
    REKEY = 6,      ///< "fl_rekey": peer lost RAM session (e.g. reboot) -> trigger re-handshake
    DENY = 7,       ///< "fl_deny": authenticated refusal of a specific challenge
};

/// Parsed LAN UDP packet (beacon, handshake, or authenticated P2P message).
struct PeerPacket {
    PeerPacketType mType = PeerPacketType::UNKNOWN;
    char mFrom[25] = {};
    char mTo[25] = {};
    char mIp[16] = {};
    char mClient[kMaxChallengeClientLen + 1u] = {};
    char mNonce[kChallengeNonceHexLen + 1u] = {};
    char mKeyHalf[kKeyHalfHexLen + 1u] = {};
    char mProof[kPeerProofHexLen + 1u] = {};
    char mBox[2 * (kMaxPeerMessageLen + 16) + 1] = {};
    u32 mSeq = 0u;
    i8 mRssi = 0;
};

/// Transaction decision returned by CredentialTxn.
enum class TxnAction : u8 {
    NONE = 0,
    COMMIT = 1,
    ROLLBACK_TIMEOUT = 2,
    ROLLBACK_AUTH_FAIL = 3,
    ROLLBACK_NO_ROOM = 4,  ///< The saved table refused the network
    ROLLBACK_REFUSED = 5,  ///< The Wi-Fi driver refused the settings
};

/// Internal saved Wi-Fi network slot inside CredentialTable.
struct NetworkRecord {
    char mSsid[kMaxSsidLen + 1u] = {};
    char mPass[kMaxPassLen + 1u] = {};
    u8 mPriority = 100u;
    bool mLastGood = false;
    bool mPinned = false;  ///< Golden fallback slot; never evicted when full
    bool mNoShare = false; ///< User unticked sharing for this network
    /// How much further it may travel. 0 came with the last hop: do not pass on.
    u8 mHopsLeft = kHopsNotLimited;
    // RAM-only backoff & telemetry state (never persisted to NVS -> never permanently bricks)
    u8 mConsecutiveFailures = 0u;
    bool mAuthFailed = false;
    bool mHasBackoff = false;
    u32 mBackoffStartedMs = 0u;
    u32 mBackoffDurationMs = 0u;
    i8 mLastSeenRssi = -127;
    bool mHasScanRssi = false;
};

/// Escalation action returned by LinkHealthWatchdog when STA is associated
/// with an IPv4 lease but L3 / Link connectivity is dead ("zombie Wi-Fi").
enum class HealthAction : u8 {
    NONE = 0,
    SOFT_RECONNECT = 1,        ///< Level 1: flush BSSID/PMKSA & reconnect
    RADIO_CYCLE_FAILOVER = 2,  ///< Level 2: full Wi-Fi stop/start + failover
    OPEN_PORTAL_SOS = 3,       ///< Level 3: open Setup AP + broadcast SOS
};

/// Pure-RAM anti-wedge L3 / Link health watchdog.
/// Detects zombie Wi-Fi (L2-associated with cached IPv4, L3/Link/SNTP dead)
/// and escalates progressively with cooldowns and OTA-inhibit protection.
class LinkHealthWatchdog {
  public:
    LinkHealthWatchdog() FL_NO_EXCEPT = default;

    void reset() FL_NO_EXCEPT;
    void onOnline(u32 now_ms) FL_NO_EXCEPT;
    void onOffline() FL_NO_EXCEPT;

    /// Record a reachability probe outcome (`true` resets all failure state).
    void reportHealth(bool healthy, u32 now_ms) FL_NO_EXCEPT;

    /// Evaluate whether an escalation action should execute at `now_ms`.
    HealthAction evaluate(u32 now_ms, bool wifi_connected, bool inhibited,
                          const Options& opts) FL_NO_EXCEPT;

    bool isZombie() const FL_NO_EXCEPT;
    u8 escalationLevel() const FL_NO_EXCEPT;
    u8 consecutiveFailures() const FL_NO_EXCEPT;

  private:
    u32 mFirstFailureMs = 0u;
    u32 mLastEscalationMs = 0u;
    u8 mConsecutiveFailures = 0u;
    u8 mEscalationLevel = 0u;
    bool mOnline = false;
    bool mHasFailureWindow = false;
    bool mHasEscalated = false;
};

/// Deterministic RAM-test -> commit/rollback transaction tracker.
class CredentialTable;

class CredentialTxn {
  public:
    CredentialTxn() FL_NO_EXCEPT = default;

    void start(const Credentials& creds, u32 now_ms, u32 timeout_ms) FL_NO_EXCEPT;
    void cancel() FL_NO_EXCEPT;

    /// Report whether the Wi-Fi driver took the new settings. Until it has, a
    /// connection comes from the old settings and proves nothing. Connect only
    /// after NONE.
    TxnAction onDriverConfig(bool accepted) FL_NO_EXCEPT;

    /// Saves the tested network in `table`. After COMMIT the test is over and
    /// `committed` holds the credentials. After ROLLBACK_NO_ROOM it is still
    /// active, and nothing was saved.
    TxnAction onWifiConnected(const char* connected_ssid, CredentialTable& table,
                              Credentials& committed) FL_NO_EXCEPT;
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
    bool mInDriver = false;
};

/// Where a network is kept besides the saved table. SSIDs, "" for none.
struct NetworkCopies {
    const char* mHome = "";      ///< Last verified network, restored after a visit
    const char* mRollback = "";  ///< Restored if the running test fails
    const char* mFlash = "";     ///< ESP-IDF's own saved network, loaded at boot
    const char* mStation = "";   ///< What the Wi-Fi driver is set to now
    const char* mQueued = "";    ///< Waiting to be tested
    const char* mTesting = "";
    const char* mSharing = "";   ///< Being handed to siblings
};

/// Which copies must go for a forgotten network to stay forgotten.
struct ForgetPlan {
    bool mHome = false;
    bool mRollback = false;
    bool mFlash = false;
    bool mQueued = false;
    bool mTest = false;
    bool mSharing = false;
    bool any() const FL_NO_EXCEPT;
};
ForgetPlan planForget(const char* ssid, const NetworkCopies& copies) FL_NO_EXCEPT;

/// Persistent multi-Wi-Fi credential table with preferential access and
/// truncated binary exponential backoff (anti-wedge).
class CredentialTable {
  public:
    CredentialTable() FL_NO_EXCEPT = default;

    void clear() FL_NO_EXCEPT;

    /// Add or update an SSID. Never evicts `mLastGood` when full.
    bool upsert(const char* ssid, const char* pass, u8 priority,
                bool mark_last_good = false, bool from_peer = false) FL_NO_EXCEPT;
    /// A peer must not replace or evict a private network.
    bool canStorePeer(const char* ssid) const FL_NO_EXCEPT;

    /// Remove an SSID and scrub its password bytes from RAM.
    bool remove(const char* ssid) FL_NO_EXCEPT;

    /// The network to fall back to: the last good one, else the highest
    /// priority. nullptr if the table is empty.
    const NetworkRecord* best() const FL_NO_EXCEPT;

    /// Pin or unpin an existing SSID as a non-evictable golden fallback slot.
    bool pin(const char* ssid, bool pinned) FL_NO_EXCEPT;

    /// Save credentials that connected. Only a real user choice sets `mNoShare`.
    /// The hops left follow the latest handoff, and a user entry lifts the limit.
    bool commit(const Credentials& creds) FL_NO_EXCEPT;

    /// Record the user's choice to let `ssid` be shared with siblings.
    bool setShareAllowed(const char* ssid, bool allowed) FL_NO_EXCEPT;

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

    /// Select best available DISTINCT saved SSID != `exclude_ssid` (for
    /// non-duplicate SSID networks where reconnecting to the same SSID would
    /// land back on a wedged single-BSSID AP).
    bool selectAlternateCandidate(const char* exclude_ssid, u32 now_ms,
                                  fl::span<const ScanEntry> scan,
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
    bool isFlapBudgetExhausted(u32 now_ms, u8 max_switches, u32 window_ms) FL_NO_EXCEPT;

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

    /// Beacons are unsigned: with `verified` false a recent setup AP sighting of
    /// the same name stays, and only the address is added to it.
    void upsertOnlinePeer(const char* name, const char* ip, i8 rssi, u32 now_ms,
                          bool verified = false) FL_NO_EXCEPT;
    /// `secured` means WPA2 or better. An open network never replaces a recent
    /// secured one of the same name, so a copycat cannot hide it.
    void upsertSetupPeer(const char* name, const char* ap_ssid, i8 rssi, u32 now_ms,
                         bool secured) FL_NO_EXCEPT;
    void markShared(const char* ap_ssid, u32 generation) FL_NO_EXCEPT;
    void resetSharedForGeneration(u32 generation) FL_NO_EXCEPT;
    void pruneExpired(u32 now_ms, u32 max_age_ms = kPeerExpiryMs) FL_NO_EXCEPT;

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

using MeshKey = fl::span<const u8>; // Empty when unpaired, otherwise 32 bytes.
/// Called under the state lock, so it must not call the Wi-Fi driver. Pass
/// nullptr when the radio cannot supply entropy: no handshake is then started.
using MeshRandom = bool (*)(fl::span<char, 33>);
enum class MeshAction : u8 {
    DROP,
    BEACON,      ///< Beacon taken, no handshake needed or possible now
    REPLY,       ///< Send `reply` to the source
    CHALLENGE,   ///< A new handshake: send `reply` to the source
    OPEN_REPLY,  ///< Session open: send `reply` to the source
    OPEN,
    MESSAGE,     ///< `plaintext` holds a verified message
};
/// Who asked for an outbound handshake.
enum class MeshStart : u8 {
    BEACON,   ///< An unsigned beacon. May be evicted, and leaves one slot free.
    REQUEST,  ///< The sketch, or an authenticated REKEY
};
class PeerFloodGuard;

static constexpr size_t kSetupPasswordLen = 8u;
static constexpr u32 kPortalSocketWaitMs = 5000u;

/// The setup network's password: 8 characters (40 bits) derived from the fleet
/// key. That is short enough to type on a phone, and WPA2 accepts nothing
/// shorter. Someone who records a phone joining can guess it offline with fast
/// hardware. It is the same on every controller in the fleet and does not reveal
/// the key. Returns false and an empty string without a 32-byte key.
bool deriveSetupPassword(MeshKey fleet_key, fl::span<char> out) FL_NO_EXCEPT;

/// Result of reading the fleet key from storage. A controller that never had a
/// key gives NONE. Every other failure is UNREADABLE and says nothing about
/// whether there is a key.
enum class StoredKey : u8 { NONE, FOUND, UNREADABLE };

static constexpr u32 kKeyRetryMs = 2000u;

/// Decides when the fleet key is read from storage and what the result means.
class FleetKeyLoad {
  public:
    /// Read now, as at start.
    void reset() FL_NO_EXCEPT { *this = FleetKeyLoad{}; }
    /// The sketch set the key. Storage is not read again.
    void onExplicit() FL_NO_EXCEPT;
    /// True at start, after Link reports a new `generation`, and now and then
    /// while storage cannot be read.
    bool due(u32 generation, u32 now_ms) const FL_NO_EXCEPT;
    /// Returns true if the result replaces the current key: with the one found,
    /// or with no key after NONE. Returns false to keep the current key.
    bool onRead(StoredKey result, bool explicit_key, u32 generation, u32 now_ms) FL_NO_EXCEPT;
    bool unreadable() const FL_NO_EXCEPT { return mUnreadable; }

  private:
    u32 mGeneration = 0u;
    u32 mReadMs = 0u;
    bool mStarted = false;
    bool mExplicit = false;
    bool mUnreadable = false;
};

enum class ApPurpose : u8 {
    SETUP,     ///< People and siblings join it
    BULLETIN,  ///< Only its name matters. Nobody may join.
};

struct ApSettings {
    bool mSecured = false;  ///< WPA2-PSK with `mPassword`, otherwise open
    char mPassword[33] = {};
    ~ApSettings() FL_NO_EXCEPT;
};

/// Decides how this controller's access point is protected, and when the running
/// setup network no longer matches the fleet key.
class SetupApControl {
  public:
    /// Settings for an access point about to start. Returns false if it must not
    /// start: a key is loaded but gives no password, no key is loaded because
    /// storage cannot be read, or a bulletin has no randomness. Only the setup
    /// network of a controller known to have no fleet key is open.
    bool choose(ApPurpose purpose, MeshKey key, MeshRandom random, ApSettings& out) FL_NO_EXCEPT;
    /// Report every key change, including to and from no key.
    void onKey(MeshKey before, MeshKey after) FL_NO_EXCEPT;
    /// Storage cannot be read, and `held` is the key in use. Without one, a
    /// running open network must stop. The next onKey() ends this.
    void onKeyUnreadable(MeshKey held) FL_NO_EXCEPT;
    /// True if the key changed since the last settings for SETUP.
    bool mustRestart() const FL_NO_EXCEPT { return mRunning != mKeys; }

  private:
    u32 mKeys = 0u;
    u32 mRunning = 0u;
    bool mUnknown = false;
};

enum class PortalSocketAction : u8 {
    KEEP,
    WAIT,
    OPEN,     ///< Close what is open and bind to the access point again
    CLOSE,
    GIVE_UP,  ///< Turn the setup network off
};
/// Setup page sockets are bound to the access point's interface. lwIP gives the
/// interface a new index each time the access point starts. `bound` is the index
/// in use and `ap` the current one, both 0 for none.
PortalSocketAction judgePortalSockets(int bound, int ap, u32 unbound_ms) FL_NO_EXCEPT;

/// How a helper joins a sibling's setup network. The station must also refuse
/// anything weaker than WPA2.
struct PeerJoin {
    char mSsid[33] = {};
    char mPassword[kSetupPasswordLen + 1u] = {};
    ~PeerJoin() FL_NO_EXCEPT;
};
bool preparePeerJoin(MeshKey key, const PeerInfo& peer, PeerJoin& out) FL_NO_EXCEPT;

/// One setup-page challenge, held by either side.
struct WifiChallenge {
    char mName[25] = {};
    char mClient[65] = {};
    char mNonce[33] = {};
    u32 mIssued = 0;
    bool mVerified = false;

    size_t issue(MeshKey key, const char* name, const char* client, const char* nonce,
                 u32 now, fl::span<char> out) FL_NO_EXCEPT;
    bool verify(MeshKey key, const char* expected, const char* client,
                fl::span<const u8> reply) FL_NO_EXCEPT;
    size_t seal(MeshKey key, const char* from, const Credentials& creds, u8 hops,
                fl::span<char> out) FL_NO_EXCEPT;
};

/// Challenges the setup page has issued and not yet seen answered. A handoff
/// that names none of them changes nothing. One that does uses it up, even if
/// the box then fails. Anyone on the open AP can still push out the oldest.
class WifiChallengeSet {
  public:
    size_t issue(MeshKey key, const char* name, const char* client, const char* nonce,
                 u32 now, fl::span<char> out) FL_NO_EXCEPT;
    bool open(MeshKey key, fl::span<const u8> body, u32 now, const CredentialTable& table,
              Credentials& creds) FL_NO_EXCEPT;
    void clear() FL_NO_EXCEPT;

  private:
    WifiChallenge mSlots[kStoredChallenges];
};

/// What the setup page does with a handoff whose box opened.
enum class HandoffAction : u8 {
    APPLY,
    DUPLICATE,  ///< Already queued or under test: report success
    BUSY,       ///< Different credentials are queued or under test
};
HandoffAction judgeHandoff(const Credentials* pending, const Credentials& incoming) FL_NO_EXCEPT;

void enqueueBulletin(fl::span<BulletinMessage> queue, size_t& count,
                     const BulletinMessage& msg) FL_NO_EXCEPT;
class PeerSessionTable {
  public:
    PeerSessionTable() FL_NO_EXCEPT = default;
    ~PeerSessionTable() FL_NO_EXCEPT;
    PeerSessionTable(const PeerSessionTable&) FL_NO_EXCEPT = delete;
    PeerSessionTable& operator=(const PeerSessionTable&) FL_NO_EXCEPT = delete;
    /// Write a CHALLENGE for `peer` at `ip` into `out`. Returns 0 if none may start.
    size_t start(MeshKey key, const char* me, const char* peer, const char* ip, MeshStart why,
                 u32 now, PeerFloodGuard& guard, MeshRandom random,
                 fl::span<char> out) FL_NO_EXCEPT;
    /// The entry point for every parsed packet, flood guard included. Cheap checks
    /// come first, then authentication. Only beacons and failures are counted.
    MeshAction receive(MeshKey key, const char* me, const PeerPacket& packet, const char* ip,
                       u32 now, PeerFloodGuard& guard, MeshRandom random,
                       fl::span<char> reply, fl::span<char> plaintext) FL_NO_EXCEPT;
    size_t sealMessage(const char* me, const char* peer, const char* payload, u32 now,
                       fl::span<char> out) FL_NO_EXCEPT;

    void clear() FL_NO_EXCEPT;

    /// Add a PENDING session (responder side after accepting challenge) next to
    /// any other. Never evicts an ESTABLISHED peer, nor a PENDING one younger
    /// than `kPendingHoldMs`. Returns false if no slot is available.
    bool upsertPending(const char* peer_name, const char* ip,
                       fl::span<const u8, kFleetKeyBytes> session_key,
                       const char* server_nonce, u32 now_ms) FL_NO_EXCEPT;

    /// Insert or update an ESTABLISHED session (initiator side after verifying
    /// challenge response). Evicts expired slots first, then an
    /// LRU ESTABLISHED peer idle >= `min_tenure_ms` (30 s default).
    bool upsertEstablished(const char* peer_name, const char* ip,
                           fl::span<const u8, kFleetKeyBytes> session_key,
                           const char* server_nonce, u32 now_ms,
                           u32 min_tenure_ms = kPeerSessionMinTenureMs) FL_NO_EXCEPT;

    /// Lookup session by peer name (PENDING or ESTABLISHED).
    const PeerSession* find(const char* peer_name) const FL_NO_EXCEPT;
    const PeerSession* findEstablished(const char* peer_name) const FL_NO_EXCEPT;

    /// Allocate next monotonic outbound sequence number for an ESTABLISHED session.
    bool nextTxSeq(const char* peer_name, u32& out_seq, u32 now_ms) FL_NO_EXCEPT;

    /// Validate and advance monotonic inbound sequence number (anti-replay).
    bool acceptRxSeq(const char* peer_name, u32 seq, const char* ip, u32 now_ms) FL_NO_EXCEPT;

    /// Refresh liveness after an authenticated exchange.
    void touch(const char* peer_name, const char* ip, u32 now_ms) FL_NO_EXCEPT;

    /// Remove and scrub a peer session from RAM.
    bool remove(const char* peer_name) FL_NO_EXCEPT;

    /// Expire stale PENDING (10 s) and inactive ESTABLISHED (180 s) sessions,
    /// scrubbing all expired session keys from RAM.
    size_t pruneExpired(u32 now_ms,
                        u32 pending_ttl_ms = kPeerSessionPendingTtlMs,
                        u32 session_ttl_ms = kPeerSessionExpiryMs) FL_NO_EXCEPT;

    u8 countEstablished() const FL_NO_EXCEPT;
    u8 countPending() const FL_NO_EXCEPT;
    u8 countActive() const FL_NO_EXCEPT;
    const PeerSession* slots() const FL_NO_EXCEPT { return mSlots; }

  private:
    struct Outbound {
        char peer[25] = {}, ip[16] = {}, client[33] = {}, half[33] = {};
        u32 sent = 0;
        MeshStart why = MeshStart::BEACON;
    };
    Outbound mOutbound[kOutboundHandshakes];
    u32 mSeen[kSeenChallenges] = {};  // Answered CHALLENGEs: each is answered once
    u8 mSeenNext = 0;
    PeerSession* destination(const char* peer, u32 now, u32 tenure) FL_NO_EXCEPT;
    PeerSession* established(const char* peer) FL_NO_EXCEPT;
    bool promote(PeerSession& pending, u32 now) FL_NO_EXCEPT;
    void dropHandshakes(const char* peer, bool inbound) FL_NO_EXCEPT;
    static constexpr size_t kSlots = kMaxPeerSessions + kMaxPendingPeerSessions;
    PeerSession mSlots[kSlots];
};

/// 20-byte RAM Linear-Counting swarm size estimator (2-epoch 64-bit sketch).
/// Tracks distinct non-quarantined peer IPs (immune to single-IP name flooding)
/// and distinct verified peer names, allowing accurate swarm size heuristics
/// even when N >> 8 and only a partial view of 8 keys is cached in RAM.
class SwarmEstimator {
  public:
    SwarmEstimator() FL_NO_EXCEPT = default;

    void clear() FL_NO_EXCEPT;
    void tick(u32 now_ms) FL_NO_EXCEPT;

    /// Record a beacon/packet from a non-quarantined source IP.
    void observeIp(const char* ip, u32 now_ms) FL_NO_EXCEPT;

    /// Record an authenticated/verified peer name.
    void observeVerifiedPeer(const char* peer_name, u32 now_ms) FL_NO_EXCEPT;

    /// Heuristic count of distinct peers observed across the 2-epoch sliding window.
    u16 estimateObserved(u32 now_ms) const FL_NO_EXCEPT;
    u16 estimateVerified(u32 now_ms) const FL_NO_EXCEPT;
    u16 estimateSwarmSize(u32 now_ms) const FL_NO_EXCEPT;

  private:
    u64 mCurrIpMask = 0u;
    u64 mPrevIpMask = 0u;
    u64 mCurrAuthMask = 0u;
    u64 mPrevAuthMask = 0u;
    u32 mEpochStartMs = 0u;
    bool mInitialized = false;
};

/// Mesh-stability & bad-actor hardening controller (pure RAM, zero heap):
///   1) Per-source-IP Sybil / name-flood guard: quarantines any IP advertising
///      > 2 distinct device names in 60 s or bursting > 12 packets in 10 s
///      (exponential quarantine 60 s -> 300 s, self-healing on expiry).
///      It sees beacons and packets that failed authentication, nothing else.
///   2) Separate budgets, so that one kind of traffic cannot use up another's:
///      requested handshakes (8 / 10 s), answers per peer name (4 / 10 s),
///      beacon handshakes per address (1 / 5 s), REKEY per name and address (1 / s).
///   3) Per-peer exponential rejoin backoff (5 s -> 60 s + jitter) on busy/deny.
class PeerFloodGuard {
  public:
    PeerFloodGuard() FL_NO_EXCEPT = default;

    void clear() FL_NO_EXCEPT;

    /// Check per-IP flood & rapid name-change Sybil rules. Returns false if the
    /// packet should be silently dropped (source IP quarantined or tripped).
    bool allowInbound(const char* src_ip, const char* claimed_name, u32 now_ms) FL_NO_EXCEPT;

    /// Handshakes this node asks for itself.
    bool allowGlobalHandshake(u32 now_ms) FL_NO_EXCEPT;
    bool allowBeaconHandshake(const char* ip, u32 now_ms) FL_NO_EXCEPT;
    /// Call only for a CHALLENGE that verified.
    bool allowResponse(const char* peer_name, u32 now_ms) FL_NO_EXCEPT;
    bool allowRekeyReply(const char* peer_name, const char* ip, u32 now_ms) FL_NO_EXCEPT;

    /// Per-peer exponential backoff for outbound handshake / rejoin attempts.
    bool isPeerBackedOff(const char* peer_name, u32 now_ms) const FL_NO_EXCEPT;
    void recordPeerBackoff(const char* peer_name, u32 now_ms) FL_NO_EXCEPT;
    void clearPeerBackoff(const char* peer_name) FL_NO_EXCEPT;

    /// Expire elapsed quarantines and backoffs (self-healing).
    void prune(u32 now_ms) FL_NO_EXCEPT;

    bool isIpQuarantined(const char* src_ip, u32 now_ms) const FL_NO_EXCEPT;
    u8 quarantinedIpCount(u32 now_ms) const FL_NO_EXCEPT;
    u32 droppedPackets() const FL_NO_EXCEPT { return mDroppedPackets; }

  private:
    struct IpRecord {
        char mIp[16] = {};
        u32 mBurstStartMs = 0u;
        u8 mBurstCount = 0u;
        u32 mNameWindowStartMs = 0u;
        u32 mNameHashes[kSybilMaxNamesPerIp] = {};
        u8 mDistinctNames = 0u;
        u32 mQuarantineStartMs = 0u;
        u32 mQuarantineDurationMs = 0u;
        u8 mStrikes = 0u;
        u32 mLastSeenMs = 0u;
        bool mInUse = false;
        bool mQuarantined = false;
    };

    struct PeerBackoffRecord {
        char mName[25] = {};
        u32 mStartMs = 0u;
        u32 mDurationMs = 0u;
        u8 mAttempts = 0u;
        bool mInUse = false;
    };

    struct Meter {
        u32 mKey = 0u;
        u32 mStartMs = 0u;
        u8 mCount = 0u;
    };
    // A full table forgets its oldest entry: a flood of made-up names or
    // addresses loosens the limit, it does not shut out a real peer.
    static bool spend(fl::span<Meter> table, u32 key, u32 now_ms, u32 window_ms,
                      u8 max) FL_NO_EXCEPT;
    Meter mBeaconStarts[kMaxTrackedIps];
    Meter mResponses[kMaxTrackedIps];
    Meter mRekeys[kMaxTrackedIps];

    IpRecord mIps[kMaxTrackedIps];
    PeerBackoffRecord mBackoffs[kMaxBackoffPeers];
    u32 mGlobalHsWindowMs = 0u;
    u8 mGlobalHsCount = 0u;
    u32 mDroppedPackets = 0u;
};

enum class HealOutcome : u8 {
    DELIVERED,
    FAILED,
    BUSY,  ///< The sibling is testing other credentials: a short cooldown
};
/// Read the reply to a credential POST.
HealOutcome handoffOutcome(const char* http_reply) FL_NO_EXCEPT;

/// Autonomous periodic distressed-peer self-heal scheduler (pure RAM, zero heap).
/// Periodically triggers a background 2.4 GHz scan while online to detect
/// distressed `FastLED-*-Setup` siblings and verify whether they can be healed
/// with the host's verified Wi-Fi credentials.
/// Anti-wedge / anti-storm invariants:
///   - Honors `min_dwell_ms` after connecting so boot SNTP/OTA confirmation finishes.
///   - Honors `inhibited` lock (never scans or hops during Link OTA downloads).
///   - Adds deterministic 0..30 s per-device stagger so N online siblings never
///     synchronized-hop to a distressed node at the same instant.
///   - Enforces per-AP exponential cooldown (3 min -> 6 min -> 15 min) after every
///     heal attempt or failed challenge-response so evil twins / broken nodes
///     cannot repeatedly pull an online device off Home Wi-Fi.
///   - Two failed checks in a row, on any APs, pause all visits for 5 min,
///     doubling to 1 h. A delivery or new credentials end the pause, so fake
///     APs with fresh names gain little.
///   - Setup APs backed by a recent signed SOS go first.
class PeerHealScheduler {
  public:
    PeerHealScheduler() FL_NO_EXCEPT = default;

    void reset(const char* device_name, u32 now_ms) FL_NO_EXCEPT;
    void onOnline(u32 now_ms) FL_NO_EXCEPT;
    void onOffline() FL_NO_EXCEPT;

    /// Return true when a periodic distressed-peer scan should be launched now.
    bool shouldStartScan(u32 now_ms, bool online, bool inhibited,
                         const Options& opts) FL_NO_EXCEPT;

    /// The one place that chooses a setup AP to visit: signed SOS first, then
    /// signal. A share pass skips peers served in this generation, a periodic
    /// visit skips those on cooldown. Returns false while paused.
    bool selectPeer(const PeerTable& peers, u32 now_ms, bool share_pass,
                    PeerInfo& out_peer) const FL_NO_EXCEPT;

    /// Remember that the node with this hash signed an SOS.
    void noteSignedSos(u16 source_hash, u32 now_ms) FL_NO_EXCEPT;
    bool isPaused(u32 now_ms) const FL_NO_EXCEPT;
    /// New credentials were committed, so older failures say nothing.
    void endPause() FL_NO_EXCEPT;

    /// Record a heal attempt on `ap_ssid` (succeeded, failed, or evil-twin
    /// rejected) and apply exponential per-AP cooldown.
    void recordAttempt(const char* ap_ssid, HealOutcome outcome, u32 now_ms,
                       u32 base_cooldown_ms) FL_NO_EXCEPT;

    bool isOnCooldown(const char* ap_ssid, u32 now_ms) const FL_NO_EXCEPT;
    void prune(u32 now_ms) FL_NO_EXCEPT;
    u32 staggerMs() const FL_NO_EXCEPT { return mStaggerMs; }

  private:
    struct CooldownEntry {
        char mApSsid[kMaxSsidLen + 1u] = {};
        u32 mStartMs = 0u;
        u32 mDurationMs = 0u;
        u8 mFailures = 0u;
        bool mInUse = false;
    };

    struct SignedSos {
        u16 mHash = 0u;
        u32 mSeenMs = 0u;
    };
    bool hasSignedSos(const char* name, u32 now_ms) const FL_NO_EXCEPT;

    CooldownEntry mCooldowns[kMaxHealCooldownEntries];
    SignedSos mSos[kMaxSignedSos];
    u32 mLastFailMs = 0u;
    u8 mFailStreak = 0u;
    u32 mOnlineSinceMs = 0u;
    u32 mLastScanMs = 0u;
    u32 mStaggerMs = 0u;
    bool mOnline = false;
    bool mHasScannedOnce = false;
};

/// Sanitize `device_name` (alphanumeric, '-', '_') into `out` (<= 18 chars).
/// A longer name keeps its start and gets a hash of the whole ("Kitchen-Ceili-1a2b"),
/// so that long names stay distinct. A clean name is returned unchanged.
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

bool constantTimeEquals(fl::span<const u8> a, fl::span<const u8> b) FL_NO_EXCEPT;
bool bytesToLowerHex(fl::span<const u8> bytes, fl::span<char> out_hex) FL_NO_EXCEPT;
bool hexToBytes(const char* hex, fl::span<u8> out_bytes) FL_NO_EXCEPT;

/// Derive a 32-byte fleet secret key from `token`:
///   - If `token` is already a 64-char hex SHA-256 key (from fbuild/fastled.dev),
///     decodes those 32 bytes directly.
///   - Otherwise require at least 20 random characters and hash with SHA-256.
bool deriveFleetKeyFromToken(const char* token,
                             fl::span<u8, kFleetKeyBytes> out_key) FL_NO_EXCEPT;

/// Keeps other websites out of the setup page. The captive DNS answers every
/// name with our address, so a page open on a joined phone can reach us even
/// under its own name. Under a foreign name everything redirects, so nothing is
/// served or readable there. A change also needs our Origin, if one is sent, and
/// JSON, which a browser does not send across sites without asking first. The
/// sibling endpoints carry their own proof and always pass.
HttpVerdict judgeHttpRequest(const HttpRequest& req) FL_NO_EXCEPT;

/// Return true if `path` is a known iOS/Android/Windows/macOS captive-portal probe.
bool isCaptiveProbePath(const char* path) FL_NO_EXCEPT;

/// Parse JSON payload for POST /api/wifi: {"ssid":"...","pass":"...","priority":150,"share":true}
bool parseWifiPostJson(fl::span<const u8> payload, Credentials& out,
                       char* err_buf, size_t err_cap) FL_NO_EXCEPT;

/// Parse JSON payload for POST /api/forget: {"ssid":"..."}
bool parseForgetPostJson(fl::span<const u8> payload, char* ssid_out, size_t ssid_cap,
                         char* err_buf, size_t err_cap) FL_NO_EXCEPT;

/// The one rule for handing Wi-Fi credentials to, or taking them from, a peer.
/// Every credential path asks this; change the policy here.
bool mayShareCredentials(const Options& opts, bool has_fleet_key) FL_NO_EXCEPT;

/// `mayShareCredentials` plus the per-network choice: `ssid` must be saved and
/// the user must not have unticked sharing for it, and it must have a hop left.
bool mayShareNetwork(const Options& opts, bool has_fleet_key,
                     const CredentialTable& table, const char* ssid) FL_NO_EXCEPT;

/// How many hops a saved network may still travel: what it arrived with, and at
/// most `max_share_hops`. 0 if it is not saved.
u8 shareHops(const Options& opts, const CredentialTable& table, const char* ssid) FL_NO_EXCEPT;

size_t formatStatusJson(const Snapshot& snap, char* out, size_t cap) FL_NO_EXCEPT;
size_t formatScanJson(bool scanning, fl::span<const ScanEntry> nets,
                      const PeerTable& peers, char* out, size_t cap) FL_NO_EXCEPT;
size_t formatPeersJson(const PeerTable& peers, char* out, size_t cap) FL_NO_EXCEPT;
size_t formatSavedNetworksJson(const CredentialTable& table, u32 now_ms,
                               char* out, size_t cap) FL_NO_EXCEPT;

/// Format and parse lightweight LAN UDP fleet discovery beacons & P2P frames.
size_t formatBeaconJson(const char* device_name, const char* ip, i8 rssi,
                        char* out, size_t cap) FL_NO_EXCEPT;
bool parseBeaconJson(fl::span<const u8> payload, BeaconMessage& out) FL_NO_EXCEPT;

bool parsePeerPacket(fl::span<const u8> payload, PeerPacket& out) FL_NO_EXCEPT;

/// Return the embedded zero-dependency captive portal HTML page.
const char* portalHtml() FL_NO_EXCEPT;
size_t portalHtmlLen() FL_NO_EXCEPT;

// ---------------------------------------------------------------------------
// 802.11 SSID Bulletin-Board "Punch-Through" Broadcast Beacon (`FLB1-*`)
// and Single-SoftAP Time-Sliced Multiplexer (no duplicate SSIDs required)
// ---------------------------------------------------------------------------

/// Stable 16-bit non-zero node fingerprint derived from sanitized device name.
/// 0x0000 is reserved for fleet-wide broadcasts.
u16 bulletinNodeHash(const char* device_name) FL_NO_EXCEPT;

/// Return true if `ssid` starts with the `FLB1-` bulletin magic prefix.
bool isBulletinSsid(const char* ssid) FL_NO_EXCEPT;

/// Format a <= 32-byte ASCII `FLB1-<O><SSSS>-<NNNN>-<TTTTTTTT>-<AAAA>` SSID.
size_t formatBulletinSsid(BulletinOp op, u16 seq, u16 source_hash, u16 arg,
                          fl::span<const u8, kFleetKeyBytes> fleet_key,
                          bool has_fleet_key,
                          char* out, size_t cap) FL_NO_EXCEPT;

/// Parse an `FLB1-*` SSID into `out` (does not verify fleet signature yet).
bool parseBulletinSsid(const char* ssid, i8 rssi, BulletinMessage& out) FL_NO_EXCEPT;

/// Verify the truncated HMAC-SHA256 tag.
bool verifyBulletinSignature(fl::span<const u8, kFleetKeyBytes> fleet_key,
                             const BulletinMessage& msg) FL_NO_EXCEPT;

/// Sequence numbers for bulletins this node sends. They survive a reboot, or
/// receivers would take the new ones for replays. Flash is written once per
/// `kBulletinSeqBlock` numbers, and a reboot skips the rest of the block.
///
/// The u16 wraps, and zero is skipped. Receivers take a number up to 32767 ahead
/// of the last one. So a bulletin recorded more than 32768 numbers ago can be
/// replayed once, and a sender whose flash was erased is ignored until its
/// numbers pass the old ones or the receiver restarts.
class BulletinSequence {
  public:
    /// `stored` is the last value from `reserve()`, or 0.
    void restore(u16 stored) FL_NO_EXCEPT;
    bool needsReserve() const FL_NO_EXCEPT { return mLast == mReserved; }
    /// Take the next block. Store the result before calling `next()`.
    u16 reserve() FL_NO_EXCEPT;
    /// Never returns a number beyond the block, or 0 when it is used up.
    u16 next() FL_NO_EXCEPT;

  private:
    u16 mLast = 0u;
    u16 mReserved = 0u;
};

/// Flood-hardened, anti-replay pure-RAM inbox for `FLB1-*` SSID beacons.
///
/// A signed bulletin is accepted once while this node runs. What remains: after
/// a restart, or once 16 other signed sources have been heard, a recorded one
/// is accepted again. A replayed nudge then costs one reconnect per
/// `kBulletinNudgeCooldownMs`, and a replayed SOS or CREDS_READY one scan or a
/// setup portal on a node that is offline anyway.
class BulletinInbox {
  public:
    BulletinInbox() FL_NO_EXCEPT = default;

    void clear() FL_NO_EXCEPT;
    void beginScan() FL_NO_EXCEPT;

    /// Validate auth, self-echo, target hash, per-scan flood budget, and
    /// per-source monotonic sequence window. Authenticated and unauthenticated
    /// bulletins use strictly isolated budgets & dedup tables so unauthenticated
    /// SOS floods can never starve or evict fleet-signed control beacons.
    bool accept(BulletinMessage& msg, u16 own_hash,
                fl::span<const u8, kFleetKeyBytes> fleet_key,
                bool has_fleet_key, u32 now_ms) FL_NO_EXCEPT;

    /// Anti-thrash cooldown for acting on `RECONNECT_NUDGE` beacons.
    bool canExecuteNudge(u32 now_ms,
                         u32 cooldown_ms = kBulletinNudgeCooldownMs) const FL_NO_EXCEPT;
    void recordNudgeExecuted(u32 now_ms) FL_NO_EXCEPT;

  private:
    struct DedupEntry {
        u16 mSourceHash = 0u;
        u16 mLastSeq = 0u;
        u32 mLastSeenMs = 0u;
        bool mInUse = false;
    };

    static bool checkAndRecordDedup(fl::span<DedupEntry> table, u16 src_hash,
                                    u16 seq, u32 now_ms, bool expire) FL_NO_EXCEPT;

    DedupEntry mAuthDedup[kMaxBulletinDedup];
    DedupEntry mOpenDedup[kMaxBulletinDedup];
    u8 mAuthScanAccepted = 0u;
    u8 mOpenScanAccepted = 0u;
    u32 mLastNudgeMs = 0u;
    bool mHasExecutedNudge = false;
};

/// Active role for single-SoftAP time-sliced multiplexing when duplicate Wi-Fi
/// SSIDs are not supported or disabled.
enum class SoftApRole : u8 {
    SETUP_PORTAL = 0,  ///< Advertising `FastLED-<Name>-Setup` for phones & peer healers
    SOS_BULLETIN = 1,  ///< Emitting `FLB1-S...` SOS punch-through beacon burst
};

/// Pure-RAM single-SoftAP time-slicer. Rotates `SETUP_PORTAL` (25 s) <->
/// `SOS_BULLETIN` (5 s) ONLY when zero stations are connected and no HTTP
/// portal session is active, so phones and healing peers are never disrupted.
class SoftApBeaconMux {
  public:
    SoftApBeaconMux() FL_NO_EXCEPT = default;

    void reset(u32 now_ms) FL_NO_EXCEPT;

    /// Advance mux state. Returns true iff `activeRole()` changed and the
    /// caller should reconfigure `WIFI_IF_AP` to the new SSID.
    bool tick(u32 now_ms, bool portal_active, u8 ap_sta_count, bool http_busy,
              u32 portal_window_ms = kSoftApPortalWindowMs,
              u32 bulletin_window_ms = kSoftApBulletinWindowMs) FL_NO_EXCEPT;

    SoftApRole activeRole() const FL_NO_EXCEPT;

  private:
    SoftApRole mRole = SoftApRole::SETUP_PORTAL;
    u32 mRoleStartMs = 0u;
};

}  // namespace wifi_portal
}  // namespace net
}  // namespace fl
