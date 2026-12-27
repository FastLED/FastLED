// IWYU pragma: private

/// @file platforms/esp/32/wifi_portal/wifi_portal_impl.cpp.hpp
/// @brief Pure ESP-IDF auto-AP captive portal, CRC32 multi-Wi-Fi credential
///        table with anti-hysteresis / anti-wedge safeguards, and permissive
///        fleet Wi-Fi sharing backend for fl::net::WifiPortal (zero Bluetooth).

#include "platforms/wifi_portal.h"

#ifdef FL_WIFI_PORTAL_HAS_PLATFORM_IMPL

// Pure ESP-IDF & lwIP C headers (never include Arduino.h under src/platforms/esp/)
// IWYU pragma: begin_keep
#include <errno.h>
#include <esp_event.h>
#include <esp_mac.h>
#include <esp_netif.h>
#if FL_HAS_INCLUDE("esp_random.h")
#include <esp_random.h>
#endif
#include <esp_timer.h>
#include <esp_wifi.h>
#include <fcntl.h>
#include <lwip/inet.h>
#include <lwip/sockets.h>
#include <nvs.h>
#include <nvs_flash.h>
// IWYU pragma: end_keep

#include "fl/log/log.h"
#include "fl/net/wifi_portal/protocol.h"
#include "fl/net/wifi_portal/wifi_portal.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/cstring.h"
#include "fl/stl/move.h"
#include "fl/stl/mutex.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"
#include "fl/stl/stdio.h"

namespace fl {
namespace platforms {

namespace {

using fl::net::wifi_portal::BeaconMessage;
using fl::net::wifi_portal::CredentialTable;
using fl::net::wifi_portal::CredentialTxn;
using fl::net::wifi_portal::Credentials;
using fl::net::wifi_portal::HttpRequest;
using fl::net::wifi_portal::NetworkRecord;
using fl::net::wifi_portal::Options;
using fl::net::wifi_portal::PeerAuthMode;
using fl::net::wifi_portal::PeerChallengeResponse;
using fl::net::wifi_portal::PeerInfo;
using fl::net::wifi_portal::PeerTable;
using fl::net::wifi_portal::RoamController;
using fl::net::wifi_portal::SavedNetworkInfo;
using fl::net::wifi_portal::ScanEntry;
using fl::net::wifi_portal::Snapshot;
using fl::net::wifi_portal::Status;
using fl::net::wifi_portal::TxnAction;
using fl::net::wifi_portal::buildCaptiveDnsResponse;
using fl::net::wifi_portal::bytesToLowerHex;
using fl::net::wifi_portal::computeChallengeProof;
using fl::net::wifi_portal::computePeerWifiProof;
using fl::net::wifi_portal::constantTimeEquals;
using fl::net::wifi_portal::deriveFleetKeyFromToken;
using fl::net::wifi_portal::extractQueryParam;
using fl::net::wifi_portal::formatBeaconJson;
using fl::net::wifi_portal::formatPeerChallengeJson;
using fl::net::wifi_portal::formatPeerWifiJson;
using fl::net::wifi_portal::formatPeersJson;
using fl::net::wifi_portal::formatSavedNetworksJson;
using fl::net::wifi_portal::formatScanJson;
using fl::net::wifi_portal::formatSetupApSsid;
using fl::net::wifi_portal::formatStatusJson;
using fl::net::wifi_portal::hexToBytes;
using fl::net::wifi_portal::isCaptiveProbePath;
using fl::net::wifi_portal::isSelfSetupAp;
using fl::net::wifi_portal::kBeaconBufCap;
using fl::net::wifi_portal::kChallengeBufCap;
using fl::net::wifi_portal::kChallengeNonceHexLen;
using fl::net::wifi_portal::kChallengeNonceTtlMs;
using fl::net::wifi_portal::kCredentialBlobCap;
using fl::net::wifi_portal::kFleetKeyBytes;
using fl::net::wifi_portal::kFleetKeyHexLen;
using fl::net::wifi_portal::kMaxChallengeClientLen;
using fl::net::wifi_portal::kMaxScanEntries;
using fl::net::wifi_portal::kNetworksBufCap;
using fl::net::wifi_portal::kPeerPostBufCap;
using fl::net::wifi_portal::kPeerProofHexLen;
using fl::net::wifi_portal::kPeersBufCap;
using fl::net::wifi_portal::kScanBufCap;
using fl::net::wifi_portal::kStatusBufCap;
using fl::net::wifi_portal::parseBeaconJson;
using fl::net::wifi_portal::parseForgetPostJson;
using fl::net::wifi_portal::parseHttpRequest;
using fl::net::wifi_portal::parsePeerChallengeJson;
using fl::net::wifi_portal::parsePeerWifiJson;
using fl::net::wifi_portal::parseSetupApSsid;
using fl::net::wifi_portal::parseWifiPostJson;
using fl::net::wifi_portal::portalHtml;
using fl::net::wifi_portal::portalHtmlLen;
using fl::net::wifi_portal::sanitizeDeviceName;
using fl::net::wifi_portal::verifyChallengeProof;
using fl::net::wifi_portal::verifyPeerWifiProof;

constexpr u16 kMaxScanApRecords = 18u;
constexpr u32 kStaRetryIntervalMs = 15000u;
constexpr u32 kTxnRetryIntervalMs = 2500u;
constexpr u32 kPeerJoinTimeoutMs = 8000u;
constexpr u32 kPeerHttpTimeoutMs = 3500u;
constexpr u32 kPeerPruneIntervalMs = 15000u;
constexpr u32 kRssiSampleIntervalMs = 5000u;
constexpr u32 kPortalHttpQuietMs = 30000u;  // Pause STA failover while phone actively uses portal
constexpr u32 kPortalIpBe = 0xC0A80401u;    // 192.168.4.1
constexpr size_t kMaxHttpClients = 3u;
constexpr size_t kHttpRxCap = 2048u;
constexpr size_t kHttpTxCap = 1536u;
constexpr u32 kHttpClientIdleMs = 4000u;
constexpr u8 kMaxShareAttemptsPerPass = 4u;
constexpr u32 kFleetKeyRefreshIntervalMs = 30000u;
constexpr const char* kNvsTableBlobKey = "creds_v1";
constexpr const char* kNvsFleetKeyName = "fkey";

inline void fillRandomHexBytes(u8* raw, size_t n) FL_NO_EXCEPT {
    esp_fill_random(raw, n);
}

inline u32 nowMs32() FL_NO_EXCEPT {
    return static_cast<u32>(esp_timer_get_time() / 1000LL);
}

inline void copyFixedStr(char* dst, size_t cap, const char* src) FL_NO_EXCEPT {
    if (!dst || cap == 0u) return;
    if (dst == src) return;
    dst[0] = '\0';
    if (!src) return;
    const size_t n = fl::strlen(src);
    const size_t c = n < (cap - 1u) ? n : (cap - 1u);
    fl::memcpy(dst, src, c);
    dst[c] = '\0';
}

inline void copySsidBytes(char* dst, size_t cap, const u8* src, size_t src_cap) FL_NO_EXCEPT {
    if (!dst || cap == 0u) return;
    dst[0] = '\0';
    if (!src || src_cap == 0u) return;
    size_t n = 0u;
    while (n < src_cap && n < (cap - 1u) && src[n] != 0u) {
        dst[n] = static_cast<char>(src[n]);
        ++n;
    }
    dst[n] = '\0';
}

inline void scrubBuffer(void* buf, size_t len) FL_NO_EXCEPT {
    if (!buf || len == 0u) return;
    volatile u8* p = static_cast<volatile u8*>(buf);
    for (size_t i = 0u; i < len; ++i) {
        p[i] = 0u;
    }
}

inline struct sockaddr* asSockaddr(struct sockaddr_in* in) FL_NO_EXCEPT {
    return static_cast<struct sockaddr*>(static_cast<void*>(in));
}

inline const struct sockaddr* asConstSockaddr(const struct sockaddr_in* in) FL_NO_EXCEPT {
    return static_cast<const struct sockaddr*>(static_cast<const void*>(in));
}

inline const u8* asBytesPtr(const char* s) FL_NO_EXCEPT {
    return static_cast<const u8*>(static_cast<const void*>(s));
}

inline void setNonBlocking(int fd) FL_NO_EXCEPT {
    if (fd < 0) return;
    const int flags = fcntl(fd, F_GETFL, 0);
    if (flags >= 0) {
        fcntl(fd, F_SETFL, flags | O_NONBLOCK);
    }
}

inline void closeSocket(int& fd) FL_NO_EXCEPT {
    if (fd >= 0) {
        lwip_close(fd);
        fd = -1;
    }
}

inline void formatIpv4(const esp_ip4_addr_t& ip, char* out, size_t cap) FL_NO_EXCEPT {
    if (!out || cap == 0u) return;
    const u32 a = ip.addr;
    fl::snprintf(out, cap, "%u.%u.%u.%u",
                 static_cast<unsigned>(a & 0xFFu),
                 static_cast<unsigned>((a >> 8) & 0xFFu),
                 static_cast<unsigned>((a >> 16) & 0xFFu),
                 static_cast<unsigned>((a >> 24) & 0xFFu));
}

inline bool isStrictPasswordFailure(u8 reason) FL_NO_EXCEPT {
    return reason == WIFI_REASON_AUTH_FAIL ||
           reason == WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT ||
           reason == WIFI_REASON_HANDSHAKE_TIMEOUT ||
           reason == WIFI_REASON_MIC_FAILURE;
}

inline bool isHttp200Response(const char* rx) FL_NO_EXCEPT {
    if (!rx) return false;
    return fl::strncmp(rx, "HTTP/1.1 200", 12u) == 0 ||
           fl::strncmp(rx, "HTTP/1.0 200", 12u) == 0;
}

enum class SharePhase : u8 {
    NONE = 0,
    START_SCAN = 1,
    WAIT_SCAN = 2,
    PICK_NEXT = 3,
    JOIN_PEER = 4,
    CHALLENGE_CONNECT = 5,
    CHALLENGE_SEND = 6,
    CHALLENGE_RECV = 7,
    CONNECT_HTTP = 8,
    SEND_HTTP = 9,
    RECV_HTTP = 10,
    RESTORE_HOME = 11,
};

struct HttpClientSlot {
    int mFd = -1;
    u32 mLastActiveMs = 0u;
    char mRx[kHttpRxCap] = {};
    size_t mRxLen = 0u;
    char mTxHdr[256] = {};
    size_t mTxHdrLen = 0u;
    size_t mTxHdrSent = 0u;
    const char* mTxBodyPtr = nullptr;
    char mTxBodyBuf[kHttpTxCap] = {};
    size_t mTxBodyLen = 0u;
    size_t mTxBodySent = 0u;
    bool mSending = false;

    void reset() FL_NO_EXCEPT {
        closeSocket(mFd);
        if (mRxLen > 0u) {
            scrubBuffer(mRx, mRxLen < sizeof(mRx) ? mRxLen : sizeof(mRx));
        }
        mRx[0] = '\0';
        mLastActiveMs = 0u;
        mRxLen = 0u;
        mTxHdrLen = 0u;
        mTxHdrSent = 0u;
        mTxBodyPtr = nullptr;
        mTxBodyLen = 0u;
        mTxBodySent = 0u;
        mSending = false;
    }
};

struct SharedState {
    fl::mutex mMutex;
    Options mOptions;
    Snapshot mSnapshot;
    CredentialTable mCredTable;
    RoamController mRoam;
    PeerTable mPeers;
    CredentialTxn mTxn;

    bool mActive = false;
    bool mStatusDirty = false;
    bool mSavedCallbackPending = false;
    char mSavedSsid[33] = {};
    char mNvsTableNs[16] = {};
    char mLinkNvsNs[16] = {};

    // Fleet challenge-response secret key (32-byte SHA-256 token hash)
    u8 mFleetKey[kFleetKeyBytes] = {};
    bool mHasFleetKey = false;
    u32 mLastFleetKeyRefreshMs = 0u;
    char mServerNonce[kChallengeNonceHexLen + 1u] = {};
    u32 mServerNonceIssuedMs = 0u;

    // Wi-Fi event flags set from ESP-IDF event loop callback
    bool mEvtGotIp = false;
    bool mEvtDisconnected = false;
    bool mEvtScanDone = false;
    u8 mLastDisconnectReason = 0u;
    char mEvtDisconnectedSsid[33] = {};
    char mEvtConnectedSsid[33] = {};
    char mEvtIp[16] = {};
    i8 mEvtRssi = 0;

    // Pending actions queued from HTTP handlers or API
    bool mReqScan = false;
    bool mReqApplyCreds = false;
    bool mReqTriggerShare = false;
    bool mPendingRoamEval = false;
    char mFailoverAttemptSsid[33] = {};
    Credentials mQueuedCreds;

    // Rollback & saved home Wi-Fi snapshot
    wifi_config_t mPrevWifiCfg = {};
    bool mHadPrevWifiCfg = false;
    wifi_config_t mHomeWifiCfg = {};
    bool mHasHomeWifiCfg = false;

    // Timing state
    u32 mDisconnectedSinceMs = 0u;
    u32 mLastStaRetryMs = 0u;
    u32 mLastTxnRetryMs = 0u;
    u32 mLastBeaconMs = 0u;
    u32 mLastPruneMs = 0u;
    u32 mLastRssiSampleMs = 0u;
    u32 mLastRoamScanMs = 0u;
    u32 mLastHttpActivityMs = 0u;
    bool mHadHttpActivity = false;
    u32 mPortalHoldUntilMs = 0u;
    bool mPortalTeardownPending = false;
    u32 mGenerationCounter = 1u;

    // Cached scan results for /api/scan & multi-Wi-Fi evaluation
    ScanEntry mScanNets[kMaxScanEntries];
    size_t mScanNetCount = 0u;

    // Non-blocking portal & LAN beacon sockets
    int mDnsFd = -1;
    int mHttpListenFd = -1;
    int mBeaconFd = -1;
    HttpClientSlot mClients[kMaxHttpClients];

    // Non-blocking sibling sharing state machine
    SharePhase mSharePhase = SharePhase::NONE;
    Credentials mShareCreds;
    PeerInfo mShareTarget;
    u32 mSharePhaseStartMs = 0u;
    u8 mShareAttempts = 0u;
    int mShareFd = -1;
    char mShareClientStr[kMaxChallengeClientLen + 1u] = {};
    char mSharePeerNonce[kChallengeNonceHexLen + 1u] = {};
    char mShareTx[768] = {};
    size_t mShareTxLen = 0u;
    size_t mShareTxSent = 0u;
    char mShareRx[512] = {};
    size_t mShareRxLen = 0u;

    // Registered callbacks
    fl::net::WifiPortal::StatusCallback mStatusCb;
    fl::net::WifiPortal::CredentialsSavedCallback mSavedCb;

    esp_event_handler_instance_t mWifiEventInst = nullptr;
    esp_event_handler_instance_t mIpEventInst = nullptr;
};

class Esp32WifiPortal : public IWifiPortal {
  public:
    Esp32WifiPortal() FL_NO_EXCEPT : mState(fl::make_shared<SharedState>()) {}

    ~Esp32WifiPortal() FL_NO_EXCEPT override {
        stop();
    }

    bool begin(const Options& options) FL_NO_EXCEPT override {
        if (!mState) return false;
        stop();

        if (!ensureWifiInitialized()) {
            return false;
        }

        const u32 now = nowMs32();
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            mState->mOptions = options;
            mState->mSnapshot = Snapshot{};
            mState->mCredTable.clear();
            mState->mRoam.reset();
            mState->mPeers.clear();
            mState->mTxn.cancel();
            mState->mActive = true;
            mState->mStatusDirty = true;
            mState->mSavedCallbackPending = false;
            mState->mDisconnectedSinceMs = now;
            mState->mLastStaRetryMs = now;
            mState->mLastBeaconMs = 0u;
            mState->mLastPruneMs = now;
            mState->mLastRssiSampleMs = now;
            mState->mLastRoamScanMs = now;
            mState->mHadHttpActivity = false;
            mState->mPortalHoldUntilMs = 0u;
            mState->mPortalTeardownPending = false;
            mState->mPendingRoamEval = false;
            mState->mFailoverAttemptSsid[0] = '\0';
            mState->mSharePhase = SharePhase::NONE;
            mState->mScanNetCount = 0u;
            copyFixedStr(mState->mNvsTableNs, sizeof(mState->mNvsTableNs),
                         (options.wifi_table_namespace && options.wifi_table_namespace[0] != '\0')
                             ? options.wifi_table_namespace
                             : "fl_wifi");
            copyFixedStr(mState->mLinkNvsNs, sizeof(mState->mLinkNvsNs),
                         (options.link_nvs_namespace && options.link_nvs_namespace[0] != '\0')
                             ? options.link_nvs_namespace
                             : "fl_link");
            scrubBuffer(mState->mFleetKey, sizeof(mState->mFleetKey));
            mState->mHasFleetKey = false;
            mState->mLastFleetKeyRefreshMs = now;
            mState->mServerNonce[0] = '\0';
            mState->mServerNonceIssuedMs = 0u;

            if (options.device_name && options.device_name[0] != '\0') {
                sanitizeDeviceName(options.device_name, mState->mSnapshot.mDeviceName,
                                   sizeof(mState->mSnapshot.mDeviceName));
            } else {
                u8 mac[6] = {};
                esp_read_mac(mac, ESP_MAC_WIFI_STA);
                char fallback[24] = {};
                fl::snprintf(fallback, sizeof(fallback), "Node-%02X%02X",
                             static_cast<unsigned>(mac[4]), static_cast<unsigned>(mac[5]));
                sanitizeDeviceName(fallback, mState->mSnapshot.mDeviceName,
                                   sizeof(mState->mSnapshot.mDeviceName));
            }
            formatSetupApSsid(mState->mSnapshot.mDeviceName,
                              mState->mSnapshot.mApSsid,
                              sizeof(mState->mSnapshot.mApSsid));
        }

        // Load CRC32-protected multi-Wi-Fi credential table from NVS ("fl_wifi")
        // and auto-seed ESP-IDF's native WIFI_STORAGE_FLASH STA config as anchor.
        loadCredentialTableFromNvs();
        seedNativeFlashStaIntoTable();
        loadFleetKeyFromNvs(options.fleet_token);

        esp_err_t e1 = esp_event_handler_instance_register(
            WIFI_EVENT, ESP_EVENT_ANY_ID, &Esp32WifiPortal::onWifiEvent,
            mState.get(), &mState->mWifiEventInst);
        esp_err_t e2 = esp_event_handler_instance_register(
            IP_EVENT, IP_EVENT_STA_GOT_IP, &Esp32WifiPortal::onIpEvent,
            mState.get(), &mState->mIpEventInst);
        if (e1 != ESP_OK || e2 != ESP_OK) {
            FL_WARN("[WifiPortal] event handler register failed");
            stop();
            return false;
        }

        refreshStaStatus(now);

        // If no saved network exists anywhere, bring up Setup AP immediately
        bool empty_creds = false;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            empty_creds = (mState->mCredTable.count() == 0u) && !mState->mSnapshot.mWifiConnected;
        }
        if (empty_creds && !hasSavedStaSsid()) {
            startSetupPortal(now);
        }

        return true;
    }

    void stop() FL_NO_EXCEPT override {
        if (!mState) return;

        esp_event_handler_instance_t wifi_inst = nullptr;
        esp_event_handler_instance_t ip_inst = nullptr;
        bool rollback_on_stop = false;
        wifi_config_t prev_cfg = {};
        bool was_portal = false;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (!mState->mActive && !mState->mWifiEventInst && !mState->mIpEventInst) {
                return;
            }
            wifi_inst = mState->mWifiEventInst;
            ip_inst = mState->mIpEventInst;
            mState->mWifiEventInst = nullptr;
            mState->mIpEventInst = nullptr;

            const bool active_txn = mState->mTxn.isActive();
            rollback_on_stop = active_txn && mState->mOptions.rollback_on_failure &&
                               mState->mHadPrevWifiCfg;
            if (rollback_on_stop) {
                prev_cfg = mState->mPrevWifiCfg;
            }
            was_portal = mState->mSnapshot.mPortalActive;
            mState->mTxn.cancel();
            scrubBuffer(&mState->mQueuedCreds, sizeof(mState->mQueuedCreds));
            scrubBuffer(&mState->mShareCreds, sizeof(mState->mShareCreds));
            scrubBuffer(mState->mFleetKey, sizeof(mState->mFleetKey));
            mState->mHasFleetKey = false;
            mState->mSnapshot.mHasFleetKey = false;
            mState->mServerNonce[0] = '\0';
            mState->mSharePhase = SharePhase::NONE;
            mState->mActive = false;
            mState->mSnapshot.mPortalActive = false;
            mState->mSnapshot.mStatus = Status::IDLE;
        }

        if (wifi_inst) {
            esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_inst);
        }
        if (ip_inst) {
            esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, ip_inst);
        }

        closePortalSockets();
        closeSocket(mState->mBeaconFd);
        closeSocket(mState->mShareFd);

        if (was_portal) {
            esp_wifi_set_mode(WIFI_MODE_STA);
        }
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);
        if (rollback_on_stop) {
            esp_wifi_disconnect();
            esp_wifi_set_config(WIFI_IF_STA, &prev_cfg);
            esp_wifi_connect();
        }
        scrubBuffer(&prev_cfg, sizeof(prev_cfg));
    }

    void poll() FL_NO_EXCEPT override {
        if (!mState) return;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (!mState->mActive) return;
        }

        const u32 now = nowMs32();

        processWifiEvents(now);

        if (isPortalActive()) {
            pollDnsServer();
            pollHttpServer(now);
        }

        processQueuedRequests(now);
        pollCredentialTxn(now);
        pollPeerSharing(now);
        pollAutoPortalAndRoam(now);
        pollFleetBeacons(now);
        dispatchCallbacks();
    }

    bool isActive() const FL_NO_EXCEPT override {
        if (!mState) return false;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        return mState->mActive;
    }

    bool isPortalActive() const FL_NO_EXCEPT override {
        if (!mState) return false;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        return mState->mSnapshot.mPortalActive;
    }

    bool isWifiConnected() const FL_NO_EXCEPT override {
        if (!mState) return false;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        return mState->mSnapshot.mWifiConnected;
    }

    Status status() const FL_NO_EXCEPT override {
        if (!mState) return Status::IDLE;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        return mState->mSnapshot.mStatus;
    }

    Snapshot snapshot() const FL_NO_EXCEPT override {
        if (!mState) return Snapshot{};
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        return mState->mSnapshot;
    }

    bool addNetwork(const char* ssid, const char* pass, u8 priority) FL_NO_EXCEPT override {
        if (!mState || !ssid || ssid[0] == '\0') return false;
        bool ok = false;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            ok = mState->mCredTable.upsert(ssid, pass, priority, false);
            if (ok) {
                mState->mSnapshot.mSavedNetworkCount =
                    static_cast<u8>(mState->mCredTable.count());
                mState->mStatusDirty = true;
            }
        }
        if (ok) {
            saveCredentialTableToNvs();
        }
        return ok;
    }

    bool removeNetwork(const char* ssid) FL_NO_EXCEPT override {
        if (!mState || !ssid || ssid[0] == '\0') return false;
        bool ok = false;
        bool has_replacement = false;
        NetworkRecord replacement;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            ok = mState->mCredTable.remove(ssid);
            if (ok) {
                mState->mSnapshot.mSavedNetworkCount =
                    static_cast<u8>(mState->mCredTable.count());
                mState->mStatusDirty = true;
                u8 best_prio = 0u;
                for (size_t i = 0u; i < mState->mCredTable.count(); ++i) {
                    const NetworkRecord& rec = mState->mCredTable.data()[i];
                    if (!has_replacement || rec.mLastGood || rec.mPriority > best_prio) {
                        has_replacement = true;
                        best_prio = rec.mPriority;
                        replacement = rec;
                        if (rec.mLastGood) break;
                    }
                }
            }
        }
        if (ok) {
            saveCredentialTableToNvs();
            // Keep native WIFI_STORAGE_FLASH synced so forgotten SSID never resurrects on reboot
            wifi_config_t flash_cfg = {};
            if (esp_wifi_get_config(WIFI_IF_STA, &flash_cfg) == ESP_OK) {
                char flash_ssid[33] = {};
                copySsidBytes(flash_ssid, sizeof(flash_ssid),
                              flash_cfg.sta.ssid, sizeof(flash_cfg.sta.ssid));
                if (fl::strcmp(flash_ssid, ssid) == 0) {
                    wifi_config_t next_cfg = {};
                    if (has_replacement) {
                        copyToWifiConfig(replacement.mSsid, replacement.mPass, next_cfg);
                    }
                    esp_wifi_set_storage(WIFI_STORAGE_FLASH);
                    esp_wifi_set_config(WIFI_IF_STA, &next_cfg);
                    {
                        fl::unique_lock<fl::mutex> lock(mState->mMutex);
                        mState->mHomeWifiCfg = next_cfg;
                        mState->mHasHomeWifiCfg = has_replacement;
                    }
                    scrubBuffer(&next_cfg, sizeof(next_cfg));
                }
            }
            scrubBuffer(&flash_cfg, sizeof(flash_cfg));
        }
        scrubBuffer(&replacement, sizeof(replacement));
        return ok;
    }

    size_t copySavedNetworks(fl::span<SavedNetworkInfo> out) const FL_NO_EXCEPT override {
        if (!mState || out.empty()) return 0u;
        const u32 now = nowMs32();
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        return mState->mCredTable.copyInfo(out, now);
    }

    size_t copyPeers(fl::span<PeerInfo> out) const FL_NO_EXCEPT override {
        if (!mState || out.empty()) return 0u;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        return mState->mPeers.copyTo(out);
    }

    bool triggerPeerShare() FL_NO_EXCEPT override {
        if (!mState) return false;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        if (!mState->mActive || !mState->mSnapshot.mWifiConnected ||
            mState->mTxn.isActive() || mState->mSharePhase != SharePhase::NONE) {
            return false;
        }
        mState->mReqTriggerShare = true;
        return true;
    }

    void setRoamingInhibited(bool inhibited) FL_NO_EXCEPT override {
        if (!mState) return;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        mState->mRoam.setInhibited(inhibited);
        mState->mSnapshot.mRoamingFrozen =
            inhibited ||
            mState->mRoam.isFlapBudgetExhausted(nowMs32(),
                                                mState->mOptions.max_switches_per_window,
                                                mState->mOptions.switch_window_ms);
    }

    bool setFleetToken(const char* token) FL_NO_EXCEPT override {
        if (!mState || !token || token[0] == '\0') return false;
        u8 key[kFleetKeyBytes] = {};
        if (!deriveFleetKeyFromToken(token, fl::span<u8, kFleetKeyBytes>(key))) {
            return false;
        }
        char hex[kFleetKeyHexLen + 1u] = {};
        if (!bytesToLowerHex(fl::span<const u8>(key, sizeof(key)),
                             fl::span<char>(hex, sizeof(hex)))) {
            scrubBuffer(key, sizeof(key));
            return false;
        }

        char ns[16] = {};
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            copyFixedStr(ns, sizeof(ns),
                         mState->mNvsTableNs[0] != '\0' ? mState->mNvsTableNs : "fl_wifi");
            fl::memcpy(mState->mFleetKey, key, sizeof(key));
            mState->mHasFleetKey = true;
            mState->mSnapshot.mHasFleetKey = true;
            mState->mStatusDirty = true;
        }
        nvs_handle_t h = 0;
        if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) {
            if (nvs_set_str(h, kNvsFleetKeyName, hex) == ESP_OK) {
                nvs_commit(h);
            }
            nvs_close(h);
        }
        scrubBuffer(key, sizeof(key));
        scrubBuffer(hex, sizeof(hex));
        return true;
    }

    bool clearFleetToken() FL_NO_EXCEPT override {
        if (!mState) return false;
        char ns[16] = {};
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            copyFixedStr(ns, sizeof(ns),
                         mState->mNvsTableNs[0] != '\0' ? mState->mNvsTableNs : "fl_wifi");
            scrubBuffer(mState->mFleetKey, sizeof(mState->mFleetKey));
            mState->mHasFleetKey = false;
            mState->mSnapshot.mHasFleetKey = false;
            mState->mStatusDirty = true;
        }
        nvs_handle_t h = 0;
        if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) {
            nvs_erase_key(h, kNvsFleetKeyName);
            nvs_commit(h);
            nvs_close(h);
        }
        loadFleetKeyFromNvs(nullptr);
        return true;
    }

    bool hasFleetKey() const FL_NO_EXCEPT override {
        if (!mState) return false;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        return mState->mHasFleetKey;
    }

    void onStatus(fl::net::WifiPortal::StatusCallback cb) FL_NO_EXCEPT override {
        if (!mState) return;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        mState->mStatusCb = fl::move(cb);
    }

    void onCredentialsSaved(fl::net::WifiPortal::CredentialsSavedCallback cb) FL_NO_EXCEPT override {
        if (!mState) return;
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        mState->mSavedCb = fl::move(cb);
    }

  private:
    fl::shared_ptr<SharedState> mState;

    // -----------------------------------------------------------------------
    // NVS Persistence for CRC32-Protected Multi-Wi-Fi Table ("fl_wifi")
    // -----------------------------------------------------------------------

    void loadCredentialTableFromNvs() FL_NO_EXCEPT {
        char ns[16] = {};
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            copyFixedStr(ns, sizeof(ns), mState->mNvsTableNs);
        }
        nvs_handle_t h = 0;
        if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) {
            return;
        }
        u8 blob[kCredentialBlobCap] = {};
        size_t len = sizeof(blob);
        const esp_err_t err = nvs_get_blob(h, kNvsTableBlobKey, blob, &len);
        nvs_close(h);
        if (err == ESP_OK && len > 0u) {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (!mState->mCredTable.decodeBlob(fl::span<const u8>(blob, len))) {
                FL_WARN("[WifiPortal] NVS credential table CRC failed; falling back to native STA");
            }
            mState->mSnapshot.mSavedNetworkCount = static_cast<u8>(mState->mCredTable.count());
        }
        scrubBuffer(blob, sizeof(blob));
    }

    void saveCredentialTableToNvs() FL_NO_EXCEPT {
        u8 blob[kCredentialBlobCap] = {};
        size_t len = 0u;
        char ns[16] = {};
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            copyFixedStr(ns, sizeof(ns), mState->mNvsTableNs);
            len = mState->mCredTable.encodeBlob(fl::span<u8>(blob, sizeof(blob)));
        }
        if (len == 0u) return;

        nvs_handle_t h = 0;
        if (nvs_open(ns, NVS_READWRITE, &h) == ESP_OK) {
            if (nvs_set_blob(h, kNvsTableBlobKey, blob, len) == ESP_OK) {
                nvs_commit(h);
            }
            nvs_close(h);
        }
        scrubBuffer(blob, sizeof(blob));
    }

    bool readFleetKeyFromNamespace(const char* ns, fl::span<u8, kFleetKeyBytes> out_key) FL_NO_EXCEPT {
        if (!ns || ns[0] == '\0') return false;
        nvs_handle_t h = 0;
        if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) {
            return false;
        }
        char stored[129] = {};
        size_t len = sizeof(stored);
        const esp_err_t err = nvs_get_str(h, kNvsFleetKeyName, stored, &len);
        nvs_close(h);
        if (err != ESP_OK || stored[0] == '\0') {
            scrubBuffer(stored, sizeof(stored));
            return false;
        }
        bool ok = false;
        if (fl::strlen(stored) == kFleetKeyHexLen) {
            ok = hexToBytes(stored, fl::span<u8>(out_key));
        }
        if (!ok) {
            ok = deriveFleetKeyFromToken(stored, out_key);
        }
        scrubBuffer(stored, sizeof(stored));
        return ok;
    }

    void loadFleetKeyFromNvs(const char* explicit_token) FL_NO_EXCEPT {
        u8 key[kFleetKeyBytes] = {};
        bool found = false;
        if (explicit_token && explicit_token[0] != '\0') {
            found = deriveFleetKeyFromToken(explicit_token, fl::span<u8, kFleetKeyBytes>(key));
        }
        char link_ns[16] = {};
        char wifi_ns[16] = {};
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            copyFixedStr(link_ns, sizeof(link_ns), mState->mLinkNvsNs);
            copyFixedStr(wifi_ns, sizeof(wifi_ns), mState->mNvsTableNs);
        }
        if (!found) {
            found = readFleetKeyFromNamespace(link_ns, fl::span<u8, kFleetKeyBytes>(key));
        }
        if (!found) {
            found = readFleetKeyFromNamespace(wifi_ns, fl::span<u8, kFleetKeyBytes>(key));
        }
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (found) {
                fl::memcpy(mState->mFleetKey, key, sizeof(key));
                mState->mHasFleetKey = true;
                mState->mSnapshot.mHasFleetKey = true;
            } else {
                scrubBuffer(mState->mFleetKey, sizeof(mState->mFleetKey));
                mState->mHasFleetKey = false;
                mState->mSnapshot.mHasFleetKey = false;
            }
            mState->mStatusDirty = true;
        }
        scrubBuffer(key, sizeof(key));
    }

    void seedNativeFlashStaIntoTable() FL_NO_EXCEPT {
        wifi_config_t cfg = {};
        if (esp_wifi_get_config(WIFI_IF_STA, &cfg) != ESP_OK || cfg.sta.ssid[0] == 0u) {
            return;
        }
        char ssid[33] = {};
        char pass[65] = {};
        copySsidBytes(ssid, sizeof(ssid), cfg.sta.ssid, sizeof(cfg.sta.ssid));
        copySsidBytes(pass, sizeof(pass), cfg.sta.password, sizeof(cfg.sta.password));
        bool changed = false;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            mState->mHomeWifiCfg = cfg;
            mState->mHasHomeWifiCfg = true;
            if (!mState->mCredTable.find(ssid)) {
                mState->mCredTable.upsert(ssid, pass, 200u, true);
                mState->mSnapshot.mSavedNetworkCount = static_cast<u8>(mState->mCredTable.count());
                changed = true;
            }
        }
        scrubBuffer(&cfg, sizeof(cfg));
        scrubBuffer(pass, sizeof(pass));
        if (changed) {
            saveCredentialTableToNvs();
        }
    }

    // -----------------------------------------------------------------------
    // ESP-IDF Event Callbacks
    // -----------------------------------------------------------------------

    static void onWifiEvent(void* arg, esp_event_base_t, i32 event_id,
                            void* event_data) FL_NO_EXCEPT {
        SharedState* st = static_cast<SharedState*>(arg);
        if (!st) return;
        fl::unique_lock<fl::mutex> lock(st->mMutex);
        if (!st->mActive) return;

        if (event_id == WIFI_EVENT_STA_DISCONNECTED) {
            const wifi_event_sta_disconnected_t* disc =
                static_cast<const wifi_event_sta_disconnected_t*>(event_data);
            st->mEvtDisconnected = true;
            st->mLastDisconnectReason = disc ? disc->reason : 0u;
            st->mEvtDisconnectedSsid[0] = '\0';
            if (disc && disc->ssid_len > 0u) {
                const size_t slen = disc->ssid_len < sizeof(disc->ssid) ? disc->ssid_len : sizeof(disc->ssid);
                copySsidBytes(st->mEvtDisconnectedSsid, sizeof(st->mEvtDisconnectedSsid),
                              disc->ssid, slen);
            }
        } else if (event_id == WIFI_EVENT_SCAN_DONE) {
            st->mEvtScanDone = true;
        }
    }

    static void onIpEvent(void* arg, esp_event_base_t, i32 event_id,
                          void* event_data) FL_NO_EXCEPT {
        SharedState* st = static_cast<SharedState*>(arg);
        if (!st || event_id != IP_EVENT_STA_GOT_IP) return;
        const ip_event_got_ip_t* evt = static_cast<const ip_event_got_ip_t*>(event_data);

        wifi_ap_record_t ap = {};
        const bool got_ap = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);

        fl::unique_lock<fl::mutex> lock(st->mMutex);
        if (!st->mActive) return;
        st->mEvtGotIp = true;
        st->mEvtConnectedSsid[0] = '\0';
        st->mEvtIp[0] = '\0';
        st->mEvtRssi = 0;
        if (evt) {
            formatIpv4(evt->ip_info.ip, st->mEvtIp, sizeof(st->mEvtIp));
        }
        if (got_ap) {
            copySsidBytes(st->mEvtConnectedSsid, sizeof(st->mEvtConnectedSsid),
                          ap.ssid, sizeof(ap.ssid));
            st->mEvtRssi = ap.rssi;
        }
    }

    // -----------------------------------------------------------------------
    // Non-Invasive Wi-Fi / SoftAP Helpers
    // -----------------------------------------------------------------------

    bool ensureWifiInitialized() FL_NO_EXCEPT {
        // Initialize NVS gently; NEVER call nvs_flash_erase()!
        esp_err_t err = nvs_flash_init();
        if (err != ESP_OK && err != ESP_ERR_NVS_NO_FREE_PAGES &&
            err != ESP_ERR_NVS_NEW_VERSION_FOUND) {
            FL_WARN("[WifiPortal] nvs_flash_init err=" << static_cast<i32>(err));
        }

        err = esp_netif_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
            esp_netif_create_default_wifi_sta();
        }

        wifi_mode_t mode = WIFI_MODE_NULL;
        if (esp_wifi_get_mode(&mode) != ESP_OK) {
            wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
            if (esp_wifi_init(&cfg) != ESP_OK) {
                return false;
            }
            if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {
                return false;
            }
        } else if (mode == WIFI_MODE_NULL) {
            esp_wifi_set_mode(WIFI_MODE_STA);
        }

        err = esp_wifi_start();
        if (err != ESP_OK && err != ESP_ERR_WIFI_CONN && err != ESP_ERR_INVALID_STATE) {
            FL_WARN("[WifiPortal] esp_wifi_start err=" << static_cast<i32>(err));
            return false;
        }
        return true;
    }

    bool hasSavedStaSsid() const FL_NO_EXCEPT {
        wifi_config_t cfg = {};
        if (esp_wifi_get_config(WIFI_IF_STA, &cfg) != ESP_OK) {
            return false;
        }
        return cfg.sta.ssid[0] != 0u;
    }

    void refreshStaStatus(u32 now) FL_NO_EXCEPT {
        esp_netif_t* sta_netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        esp_netif_ip_info_t ip_info = {};
        const bool has_ip = sta_netif && (esp_netif_get_ip_info(sta_netif, &ip_info) == ESP_OK) &&
                            (ip_info.ip.addr != 0u);
        wifi_ap_record_t ap = {};
        const bool associated = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);

        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        if (has_ip && associated) {
            mState->mSnapshot.mWifiConnected = true;
            mState->mSnapshot.mStatus = Status::ONLINE;
            mState->mSnapshot.mRssi = ap.rssi;
            copySsidBytes(mState->mSnapshot.mSsid, sizeof(mState->mSnapshot.mSsid),
                          ap.ssid, sizeof(ap.ssid));
            formatIpv4(ip_info.ip, mState->mSnapshot.mIp, sizeof(mState->mSnapshot.mIp));
            mState->mCredTable.markConnected(mState->mSnapshot.mSsid);
            mState->mRoam.onConnected(mState->mSnapshot.mSsid, ap.rssi, now);
            mState->mStatusDirty = true;
        } else {
            mState->mSnapshot.mWifiConnected = false;
            mState->mDisconnectedSinceMs = now;
        }
    }

    void startSetupPortal(u32 now) FL_NO_EXCEPT {
        char ap_ssid[33] = {};
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (mState->mSnapshot.mPortalActive) return;
            copyFixedStr(ap_ssid, sizeof(ap_ssid), mState->mSnapshot.mApSsid);
        }

        if (!esp_netif_get_handle_from_ifkey("WIFI_AP_DEF")) {
            esp_netif_create_default_wifi_ap();
        }

        wifi_config_t ap_cfg = {};
        const size_t slen = fl::strlen(ap_ssid);
        fl::memcpy(ap_cfg.ap.ssid, ap_ssid, slen < sizeof(ap_cfg.ap.ssid) ? slen : sizeof(ap_cfg.ap.ssid));
        ap_cfg.ap.ssid_len = static_cast<u8>(slen);
        ap_cfg.ap.channel = 1u;
        ap_cfg.ap.max_connection = 4u;
        ap_cfg.ap.authmode = WIFI_AUTH_OPEN;

        esp_wifi_set_storage(WIFI_STORAGE_RAM);
        if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK ||
            esp_wifi_set_config(WIFI_IF_AP, &ap_cfg) != ESP_OK) {
            esp_wifi_set_storage(WIFI_STORAGE_FLASH);
            FL_WARN("[WifiPortal] failed to start Setup AP " << ap_ssid);
            return;
        }
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);

        openPortalSockets();

        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            mState->mSnapshot.mPortalActive = true;
            if (!mState->mTxn.isActive() && mState->mSharePhase == SharePhase::NONE) {
                mState->mSnapshot.mStatus = Status::PORTAL_ACTIVE;
            }
            mState->mPortalTeardownPending = false;
            mState->mReqScan = true;
            mState->mLastStaRetryMs = now;
            mState->mStatusDirty = true;
        }
        FL_DBG("[WifiPortal] Setup AP active: " << ap_ssid);
    }

    void stopSetupPortal() FL_NO_EXCEPT {
        closePortalSockets();
        esp_wifi_set_mode(WIFI_MODE_STA);
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        mState->mSnapshot.mPortalActive = false;
        mState->mPortalTeardownPending = false;
        if (mState->mSnapshot.mWifiConnected && mState->mSharePhase == SharePhase::NONE) {
            mState->mSnapshot.mStatus = Status::ONLINE;
        }
        mState->mStatusDirty = true;
    }

    void openPortalSockets() FL_NO_EXCEPT {
        closePortalSockets();

        int dns_fd = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (dns_fd >= 0) {
            int reuse = 1;
            lwip_setsockopt(dns_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            setNonBlocking(dns_fd);
            struct sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(53u);
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
            if (lwip_bind(dns_fd, asSockaddr(&addr), sizeof(addr)) == 0) {
                mState->mDnsFd = dns_fd;
            } else {
                lwip_close(dns_fd);
            }
        }

        int http_fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (http_fd >= 0) {
            int reuse = 1;
            lwip_setsockopt(http_fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
            setNonBlocking(http_fd);
            struct sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_port = htons(80u);
            addr.sin_addr.s_addr = htonl(INADDR_ANY);
            if (lwip_bind(http_fd, asSockaddr(&addr), sizeof(addr)) == 0 &&
                lwip_listen(http_fd, 4) == 0) {
                mState->mHttpListenFd = http_fd;
            } else {
                lwip_close(http_fd);
            }
        }
    }

    void closePortalSockets() FL_NO_EXCEPT {
        closeSocket(mState->mDnsFd);
        closeSocket(mState->mHttpListenFd);
        for (size_t i = 0u; i < kMaxHttpClients; ++i) {
            mState->mClients[i].reset();
        }
    }

    // -----------------------------------------------------------------------
    // Non-Blocking DNS Responder (UDP/53 -> 192.168.4.1)
    // -----------------------------------------------------------------------

    void pollDnsServer() FL_NO_EXCEPT {
        if (mState->mDnsFd < 0) return;
        u8 rx[256];
        u8 tx[288];
        for (int iter = 0; iter < 4; ++iter) {
            struct sockaddr_in peer = {};
            socklen_t peer_len = sizeof(peer);
            const ssize_t n = lwip_recvfrom(
                mState->mDnsFd, rx, sizeof(rx), 0, asSockaddr(&peer), &peer_len);
            if (n <= 0) break;
            const size_t rlen = buildCaptiveDnsResponse(
                fl::span<const u8>(rx, static_cast<size_t>(n)),
                kPortalIpBe, fl::span<u8>(tx, sizeof(tx)));
            if (rlen > 0u) {
                lwip_sendto(mState->mDnsFd, tx, rlen, 0, asConstSockaddr(&peer), peer_len);
            }
        }
    }

    // -----------------------------------------------------------------------
    // Non-Blocking HTTP Captive Portal & Peer API Server (TCP/80)
    // -----------------------------------------------------------------------

    void pollHttpServer(u32 now) FL_NO_EXCEPT {
        if (mState->mHttpListenFd < 0) return;

        for (int acc = 0; acc < 2; ++acc) {
            struct sockaddr_in peer = {};
            socklen_t peer_len = sizeof(peer);
            int cfd = lwip_accept(mState->mHttpListenFd, asSockaddr(&peer), &peer_len);
            if (cfd < 0) break;
            setNonBlocking(cfd);

            size_t slot = kMaxHttpClients;
            for (size_t i = 0u; i < kMaxHttpClients; ++i) {
                if (mState->mClients[i].mFd < 0) {
                    slot = i;
                    break;
                }
            }
            if (slot >= kMaxHttpClients) {
                lwip_close(cfd);
            } else {
                mState->mClients[slot].reset();
                mState->mClients[slot].mFd = cfd;
                mState->mClients[slot].mLastActiveMs = now;
            }
        }

        for (size_t i = 0u; i < kMaxHttpClients; ++i) {
            HttpClientSlot& cl = mState->mClients[i];
            if (cl.mFd < 0) continue;

            if (static_cast<u32>(now - cl.mLastActiveMs) >= kHttpClientIdleMs) {
                cl.reset();
                continue;
            }

            if (!cl.mSending) {
                const size_t avail = sizeof(cl.mRx) - 1u - cl.mRxLen;
                if (avail > 0u) {
                    const ssize_t n = lwip_recv(cl.mFd, cl.mRx + cl.mRxLen, avail, 0);
                    if (n > 0) {
                        cl.mRxLen += static_cast<size_t>(n);
                        cl.mRx[cl.mRxLen] = '\0';
                        cl.mLastActiveMs = now;
                    } else if (n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
                        cl.reset();
                        continue;
                    }
                }

                HttpRequest req;
                if (parseHttpRequest(fl::span<const char>(cl.mRx, cl.mRxLen), req)) {
                    const size_t total_needed = req.mHeaderEnd + req.mContentLength;
                    if (total_needed >= sizeof(cl.mRx)) {
                        static const char kTooLarge[] = "{\"ok\":false,\"err\":\"payload too large\"}";
                        queueHttpResponse(cl, "413 Payload Too Large", "application/json",
                                          nullptr, kTooLarge, sizeof(kTooLarge) - 1u, false);
                    } else if (cl.mRxLen >= total_needed) {
                        {
                            fl::unique_lock<fl::mutex> lock(mState->mMutex);
                            mState->mLastHttpActivityMs = now;
                            mState->mHadHttpActivity = true;
                        }
                        handleHttpRequest(cl, req, now);
                    }
                } else if (cl.mRxLen >= sizeof(cl.mRx) - 1u) {
                    static const char kHdrTooLarge[] = "{\"ok\":false,\"err\":\"headers too large\"}";
                    queueHttpResponse(cl, "431 Request Header Fields Too Large", "application/json",
                                      nullptr, kHdrTooLarge, sizeof(kHdrTooLarge) - 1u, false);
                }
            }

            if (cl.mSending) {
                pumpHttpResponse(cl, now);
            }
        }
    }

    void queueHttpResponse(HttpClientSlot& cl, const char* status_line,
                           const char* content_type, const char* extra_hdr,
                           const char* body_ptr, size_t body_len,
                           bool copy_body) FL_NO_EXCEPT {
        cl.mTxHdrSent = 0u;
        cl.mTxBodySent = 0u;
        cl.mSending = true;
        if (copy_body && body_ptr && body_len > 0u) {
            const size_t c = body_len < sizeof(cl.mTxBodyBuf) ? body_len : sizeof(cl.mTxBodyBuf);
            fl::memcpy(cl.mTxBodyBuf, body_ptr, c);
            cl.mTxBodyPtr = cl.mTxBodyBuf;
            cl.mTxBodyLen = c;
        } else {
            cl.mTxBodyPtr = body_ptr;
            cl.mTxBodyLen = body_len;
        }
        const int hlen = fl::snprintf(
            cl.mTxHdr, sizeof(cl.mTxHdr),
            "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\n"
            "Cache-Control: no-store\r\nConnection: close\r\n%s\r\n",
            status_line, content_type, static_cast<unsigned>(cl.mTxBodyLen),
            extra_hdr ? extra_hdr : "");
        cl.mTxHdrLen = (hlen > 0 && static_cast<size_t>(hlen) < sizeof(cl.mTxHdr))
                           ? static_cast<size_t>(hlen)
                           : (sizeof(cl.mTxHdr) - 1u);
    }

    void pumpHttpResponse(HttpClientSlot& cl, u32 now) FL_NO_EXCEPT {
        if (cl.mTxHdrSent < cl.mTxHdrLen) {
            const ssize_t n = lwip_send(cl.mFd, cl.mTxHdr + cl.mTxHdrSent,
                                        cl.mTxHdrLen - cl.mTxHdrSent, 0);
            if (n > 0) {
                cl.mTxHdrSent += static_cast<size_t>(n);
                cl.mLastActiveMs = now;
            } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                cl.reset();
                return;
            }
            if (cl.mTxHdrSent < cl.mTxHdrLen) return;
        }

        if (cl.mTxBodyPtr && cl.mTxBodySent < cl.mTxBodyLen) {
            const size_t rem = cl.mTxBodyLen - cl.mTxBodySent;
            const size_t chunk = rem > 1024u ? 1024u : rem;
            const ssize_t n = lwip_send(cl.mFd, cl.mTxBodyPtr + cl.mTxBodySent, chunk, 0);
            if (n > 0) {
                cl.mTxBodySent += static_cast<size_t>(n);
                cl.mLastActiveMs = now;
            } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
                cl.reset();
                return;
            }
            if (cl.mTxBodySent < cl.mTxBodyLen) return;
        }

        cl.reset();
    }

    void handleHttpRequest(HttpClientSlot& cl, const HttpRequest& req, u32 now) FL_NO_EXCEPT {
        const bool is_get = (fl::strcmp(req.mMethod, "GET") == 0);
        const bool is_post = (fl::strcmp(req.mMethod, "POST") == 0);
        const u8* body = asBytesPtr(cl.mRx + req.mHeaderEnd);
        const size_t body_len = (cl.mRxLen > req.mHeaderEnd) ? (cl.mRxLen - req.mHeaderEnd) : 0u;

        if (is_get && (fl::strcmp(req.mPath, "/") == 0 || fl::strcmp(req.mPath, "/index.html") == 0)) {
            queueHttpResponse(cl, "200 OK", "text/html; charset=utf-8", nullptr,
                              portalHtml(), portalHtmlLen(), false);
            return;
        }

        if (is_get && fl::strcmp(req.mPath, "/api/status") == 0) {
            char buf[kStatusBufCap] = {};
            size_t len = 0u;
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                len = formatStatusJson(mState->mSnapshot, buf, sizeof(buf));
            }
            queueHttpResponse(cl, "200 OK", "application/json", nullptr, buf, len, true);
            return;
        }

        if (is_get && fl::strcmp(req.mPath, "/api/scan") == 0) {
            char buf[kScanBufCap] = {};
            size_t len = 0u;
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                if (!mState->mSnapshot.mScanning && !mState->mTxn.isActive() &&
                    mState->mSharePhase == SharePhase::NONE) {
                    mState->mReqScan = true;
                }
                len = formatScanJson(
                    mState->mSnapshot.mScanning,
                    fl::span<const ScanEntry>(mState->mScanNets, mState->mScanNetCount),
                    mState->mPeers, buf, sizeof(buf));
            }
            queueHttpResponse(cl, "200 OK", "application/json", nullptr, buf, len, true);
            return;
        }

        if (is_get && fl::strcmp(req.mPath, "/api/peers") == 0) {
            char buf[kPeersBufCap] = {};
            size_t len = 0u;
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                len = formatPeersJson(mState->mPeers, buf, sizeof(buf));
            }
            queueHttpResponse(cl, "200 OK", "application/json", nullptr, buf, len, true);
            return;
        }

        if (is_get && fl::strcmp(req.mPath, "/api/networks") == 0) {
            char buf[kNetworksBufCap] = {};
            size_t len = 0u;
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                len = formatSavedNetworksJson(mState->mCredTable, now, buf, sizeof(buf));
            }
            queueHttpResponse(cl, "200 OK", "application/json", nullptr, buf, len, true);
            return;
        }

        if (is_post && fl::strcmp(req.mPath, "/api/forget") == 0) {
            char ssid[33] = {};
            char err_msg[48] = {};
            if (!parseForgetPostJson(fl::span<const u8>(body, body_len),
                                     ssid, sizeof(ssid), err_msg, sizeof(err_msg))) {
                char resp[96] = {};
                const int n = fl::snprintf(resp, sizeof(resp),
                                           "{\"ok\":false,\"err\":\"%s\"}", err_msg);
                queueHttpResponse(cl, "400 Bad Request", "application/json", nullptr,
                                  resp, n > 0 ? static_cast<size_t>(n) : 0u, true);
                return;
            }
            const bool removed = removeNetwork(ssid);
            const char* resp = removed ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"not found\"}";
            queueHttpResponse(cl, removed ? "200 OK" : "404 Not Found", "application/json",
                              nullptr, resp, fl::strlen(resp), true);
            return;
        }

        if (is_post && fl::strcmp(req.mPath, "/api/wifi") == 0) {
            Credentials creds;
            char err_msg[48] = {};
            if (!parseWifiPostJson(fl::span<const u8>(body, body_len), creds,
                                   err_msg, sizeof(err_msg))) {
                char resp[96] = {};
                const int n = fl::snprintf(resp, sizeof(resp),
                                           "{\"ok\":false,\"err\":\"%s\"}", err_msg);
                queueHttpResponse(cl, "400 Bad Request", "application/json", nullptr,
                                  resp, n > 0 ? static_cast<size_t>(n) : 0u, true);
                return;
            }
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                creds.mGeneration = ++mState->mGenerationCounter;
                creds.mHopsLeft = creds.mShareWithPeers ? mState->mOptions.max_share_hops : 0u;
                creds.mIsRoamSwitch = false;
                mState->mCredTable.clearBackoff(creds.mSsid);
                mState->mQueuedCreds = creds;
                mState->mReqApplyCreds = true;
                mState->mSnapshot.mLastError[0] = '\0';
            }
            scrubBuffer(&creds, sizeof(creds));
            static const char kOk[] = "{\"ok\":true}";
            queueHttpResponse(cl, "200 OK", "application/json", nullptr,
                              kOk, sizeof(kOk) - 1u, false);
            return;
        }

        if (is_get && fl::strcmp(req.mPath, "/api/peer-challenge") == 0) {
            char client_str[kMaxChallengeClientLen + 1u] = {};
            if (!extractQueryParam(req.mQuery, "c", client_str, sizeof(client_str))) {
                if (!extractQueryParam(req.mQuery, "name", client_str, sizeof(client_str))) {
                    copyFixedStr(client_str, sizeof(client_str), "probe");
                }
            }
            u8 raw_nonce[kChallengeNonceHexLen / 2u] = {};
            fillRandomHexBytes(raw_nonce, sizeof(raw_nonce));
            char nonce_hex[kChallengeNonceHexLen + 1u] = {};
            bytesToLowerHex(fl::span<const u8>(raw_nonce, sizeof(raw_nonce)),
                            fl::span<char>(nonce_hex, sizeof(nonce_hex)));
            scrubBuffer(raw_nonce, sizeof(raw_nonce));

            char dev_name[25] = {};
            char proof_hex[kPeerProofHexLen + 1u] = {};
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                copyFixedStr(dev_name, sizeof(dev_name), mState->mSnapshot.mDeviceName);
                copyFixedStr(mState->mServerNonce, sizeof(mState->mServerNonce), nonce_hex);
                mState->mServerNonceIssuedMs = now;
                if (mState->mHasFleetKey) {
                    computeChallengeProof(
                        fl::span<const u8, kFleetKeyBytes>(mState->mFleetKey, kFleetKeyBytes),
                        dev_name, client_str,
                        fl::span<char, kPeerProofHexLen + 1u>(proof_hex));
                }
            }
            char buf[kChallengeBufCap] = {};
            const size_t len = formatPeerChallengeJson(
                dev_name, client_str, nonce_hex, proof_hex, buf, sizeof(buf));
            queueHttpResponse(cl, "200 OK", "application/json", nullptr, buf, len, true);
            return;
        }

        if (is_post && fl::strcmp(req.mPath, "/api/peer-wifi") == 0) {
            Credentials creds;
            char err_msg[48] = {};
            if (!parsePeerWifiJson(fl::span<const u8>(body, body_len), creds,
                                   err_msg, sizeof(err_msg))) {
                char resp[96] = {};
                const int n = fl::snprintf(resp, sizeof(resp),
                                           "{\"ok\":false,\"err\":\"%s\"}", err_msg);
                queueHttpResponse(cl, "400 Bad Request", "application/json", nullptr,
                                  resp, n > 0 ? static_cast<size_t>(n) : 0u, true);
                return;
            }
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                if (!mState->mOptions.enable_peer_sharing) {
                    static const char kDis[] = "{\"ok\":false,\"err\":\"peer sharing disabled\"}";
                    queueHttpResponse(cl, "403 Forbidden", "application/json", nullptr,
                                      kDis, sizeof(kDis) - 1u, false);
                    scrubBuffer(&creds, sizeof(creds));
                    return;
                }
                const PeerAuthMode mode = mState->mOptions.peer_auth_mode;
                const bool need_auth =
                    (mode == PeerAuthMode::REQUIRED) ||
                    (mode == PeerAuthMode::AUTO && mState->mHasFleetKey);
                if (need_auth) {
                    const bool nonce_fresh =
                        mState->mServerNonce[0] != '\0' &&
                        static_cast<u32>(now - mState->mServerNonceIssuedMs) <= kChallengeNonceTtlMs;
                    const bool nonce_match =
                        nonce_fresh &&
                        fl::strlen(creds.mNonce) == kChallengeNonceHexLen &&
                        constantTimeEquals(
                            fl::span<const u8>(asBytesPtr(creds.mNonce), kChallengeNonceHexLen),
                            fl::span<const u8>(asBytesPtr(mState->mServerNonce), kChallengeNonceHexLen));
                    // Single-use nonce: always consume on attempt to prevent replay
                    mState->mServerNonce[0] = '\0';
                    mState->mServerNonceIssuedMs = 0u;

                    const bool proof_ok =
                        mState->mHasFleetKey && nonce_match &&
                        verifyPeerWifiProof(
                            fl::span<const u8, kFleetKeyBytes>(mState->mFleetKey, kFleetKeyBytes),
                            creds.mFromPeer, creds.mNonce, creds.mSsid, creds.mPass, creds.mProof);
                    if (!proof_ok) {
                        static const char kUnauth[] = "{\"ok\":false,\"err\":\"auth failed\"}";
                        queueHttpResponse(cl, "401 Unauthorized", "application/json", nullptr,
                                          kUnauth, sizeof(kUnauth) - 1u, false);
                        scrubBuffer(&creds, sizeof(creds));
                        return;
                    }
                }
                if (creds.mGeneration == 0u) {
                    creds.mGeneration = ++mState->mGenerationCounter;
                }
                creds.mIsRoamSwitch = false;
                mState->mCredTable.clearBackoff(creds.mSsid);
                mState->mQueuedCreds = creds;
                mState->mReqApplyCreds = true;
                mState->mSnapshot.mLastError[0] = '\0';
            }
            FL_DBG("[WifiPortal] received peer Wi-Fi handoff from " << creds.mFromPeer
                                                                    << " ssid=" << creds.mSsid);
            scrubBuffer(&creds, sizeof(creds));
            static const char kOk[] = "{\"ok\":true}";
            queueHttpResponse(cl, "200 OK", "application/json", nullptr,
                              kOk, sizeof(kOk) - 1u, false);
            return;
        }

        if (is_post && fl::strcmp(req.mPath, "/api/share") == 0) {
            const bool ok = triggerPeerShare();
            const char* resp = ok ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"not online\"}";
            queueHttpResponse(cl, ok ? "200 OK" : "409 Conflict", "application/json", nullptr,
                              resp, fl::strlen(resp), true);
            return;
        }

        if (isCaptiveProbePath(req.mPath) || is_get) {
            static const char kRedirHdr[] = "Location: http://192.168.4.1/\r\n";
            static const char kRedirBody[] = "Redirecting to FastLED Setup...";
            queueHttpResponse(cl, "302 Found", "text/plain", kRedirHdr,
                              kRedirBody, sizeof(kRedirBody) - 1u, false);
            return;
        }

        static const char kNotFound[] = "{\"ok\":false,\"err\":\"not found\"}";
        queueHttpResponse(cl, "404 Not Found", "application/json", nullptr,
                          kNotFound, sizeof(kNotFound) - 1u, false);
    }

    // -----------------------------------------------------------------------
    // Event, Scan, Credential RAM-Test, and Rollback Processing
    // -----------------------------------------------------------------------

    void processWifiEvents(u32 now) FL_NO_EXCEPT {
        bool got_ip = false;
        bool disc = false;
        bool scan_done = false;
        u8 reason = 0u;
        char disc_ssid[33] = {};
        char conn_ssid[33] = {};
        char ip_str[16] = {};
        i8 rssi = 0;

        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            got_ip = mState->mEvtGotIp;
            disc = mState->mEvtDisconnected;
            scan_done = mState->mEvtScanDone;
            reason = mState->mLastDisconnectReason;
            copyFixedStr(disc_ssid, sizeof(disc_ssid), mState->mEvtDisconnectedSsid);
            copyFixedStr(conn_ssid, sizeof(conn_ssid), mState->mEvtConnectedSsid);
            copyFixedStr(ip_str, sizeof(ip_str), mState->mEvtIp);
            rssi = mState->mEvtRssi;
            mState->mEvtGotIp = false;
            mState->mEvtDisconnected = false;
            mState->mEvtScanDone = false;
        }

        if (scan_done) {
            harvestScanResults(now);
        }

        if (got_ip) {
            handleGotIp(conn_ssid, ip_str, rssi, now);
        }

        if (disc) {
            handleDisconnected(reason, disc_ssid, now);
        }
    }

    void harvestScanResults(u32 now) FL_NO_EXCEPT {
        u16 ap_count = kMaxScanApRecords;
        wifi_ap_record_t records[kMaxScanApRecords];
        if (esp_wifi_scan_get_ap_records(&ap_count, records) != ESP_OK) {
            ap_count = 0u;
        }

        bool run_roam_eval = false;
        NetworkRecord roam_target;
        bool start_roam_switch = false;

        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            mState->mSnapshot.mScanning = false;
            mState->mScanNetCount = 0u;
            const char* own_ap = mState->mSnapshot.mApSsid;

            for (u16 i = 0u; i < ap_count; ++i) {
                char ssid[33] = {};
                copySsidBytes(ssid, sizeof(ssid), records[i].ssid, sizeof(records[i].ssid));
                if (ssid[0] == '\0') continue;

                char peer_name[25] = {};
                if (parseSetupApSsid(ssid, peer_name, sizeof(peer_name))) {
                    if (!isSelfSetupAp(ssid, own_ap)) {
                        mState->mPeers.upsertSetupPeer(peer_name, ssid, records[i].rssi, now);
                    }
                    continue;
                }

                // Update CredentialTable observed RSSI & fast-recovery backoff clear
                mState->mCredTable.onScanObserved(ssid, records[i].rssi, now);

                bool dup = false;
                for (size_t j = 0u; j < mState->mScanNetCount; ++j) {
                    if (fl::strcmp(mState->mScanNets[j].mSsid, ssid) == 0) {
                        if (records[i].rssi > mState->mScanNets[j].mRssi) {
                            mState->mScanNets[j].mRssi = records[i].rssi;
                            mState->mScanNets[j].mChannel = records[i].primary;
                        }
                        dup = true;
                        break;
                    }
                }
                if (!dup && mState->mScanNetCount < kMaxScanEntries) {
                    ScanEntry& e = mState->mScanNets[mState->mScanNetCount++];
                    copyFixedStr(e.mSsid, sizeof(e.mSsid), ssid);
                    e.mRssi = records[i].rssi;
                    e.mChannel = records[i].primary;
                    e.mOpen = (records[i].authmode == WIFI_AUTH_OPEN);
                }
            }

            syncPeerCountersLocked();
            mState->mStatusDirty = true;

            if (mState->mSharePhase == SharePhase::WAIT_SCAN) {
                mState->mSharePhase = SharePhase::PICK_NEXT;
                mState->mSharePhaseStartMs = now;
            } else if (mState->mPendingRoamEval && mState->mSnapshot.mWifiConnected &&
                       !mState->mSnapshot.mPortalActive && !mState->mTxn.isActive() &&
                       mState->mSharePhase == SharePhase::NONE) {
                run_roam_eval = true;
            }
            mState->mPendingRoamEval = false;

            if (run_roam_eval) {
                start_roam_switch = mState->mRoam.evaluateProactiveSwitch(
                    mState->mCredTable,
                    mState->mSnapshot.mSsid,
                    fl::span<const ScanEntry>(mState->mScanNets, mState->mScanNetCount),
                    now,
                    mState->mOptions,
                    roam_target);
                mState->mSnapshot.mRoamingFrozen =
                    mState->mRoam.isInhibited() ||
                    mState->mRoam.isFlapBudgetExhausted(now,
                                                        mState->mOptions.max_switches_per_window,
                                                        mState->mOptions.switch_window_ms);
            }
        }

        if (start_roam_switch) {
            FL_DBG("[WifiPortal] proactive preferential switch -> " << roam_target.mSsid);
            Credentials rc;
            copyFixedStr(rc.mSsid, sizeof(rc.mSsid), roam_target.mSsid);
            copyFixedStr(rc.mPass, sizeof(rc.mPass), roam_target.mPass);
            rc.mPriority = roam_target.mPriority;
            rc.mShareWithPeers = false;
            rc.mIsRoamSwitch = true;
            beginCredentialTest(rc, now);
            scrubBuffer(&rc, sizeof(rc));
        }
        scrubBuffer(&roam_target, sizeof(roam_target));
    }

    void handleGotIp(const char* conn_ssid, const char* ip_str, i8 rssi, u32 now) FL_NO_EXCEPT {
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (mState->mSharePhase == SharePhase::JOIN_PEER) {
                if (fl::strcmp(conn_ssid, mState->mShareTarget.mApSsid) == 0) {
                    mState->mSharePhase = SharePhase::CHALLENGE_CONNECT;
                    mState->mSharePhaseStartMs = now;
                }
                return;
            }
            if (mState->mSharePhase == SharePhase::RESTORE_HOME) {
                char expected_home[33] = {};
                if (mState->mHasHomeWifiCfg) {
                    copySsidBytes(expected_home, sizeof(expected_home),
                                  mState->mHomeWifiCfg.sta.ssid,
                                  sizeof(mState->mHomeWifiCfg.sta.ssid));
                }
                if (expected_home[0] != '\0' && fl::strcmp(conn_ssid, expected_home) != 0) {
                    return;
                }
                mState->mSnapshot.mWifiConnected = true;
                mState->mSnapshot.mSharingPeers = false;
                mState->mSnapshot.mRssi = rssi;
                copyFixedStr(mState->mSnapshot.mSsid, sizeof(mState->mSnapshot.mSsid), conn_ssid);
                copyFixedStr(mState->mSnapshot.mIp, sizeof(mState->mSnapshot.mIp), ip_str);
                mState->mCredTable.markConnected(conn_ssid);
                mState->mRoam.onConnected(conn_ssid, rssi, now);
                mState->mSharePhase = SharePhase::NONE;
                mState->mPortalTeardownPending = true;
                mState->mPortalHoldUntilMs = now;
                mState->mSnapshot.mStatus = Status::ONLINE;
                mState->mStatusDirty = true;
                return;
            }
        }

        bool commit_txn = false;
        bool persist_table = false;
        Credentials committed;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (mState->mTxn.onWifiConnected(conn_ssid) == TxnAction::COMMIT) {
                commit_txn = true;
                committed = mState->mTxn.pending();
                mState->mTxn.markCommitted();
                if (committed.mIsRoamSwitch) {
                    mState->mRoam.recordSwitch(now);
                }
                mState->mCredTable.upsert(committed.mSsid, committed.mPass,
                                          committed.mPriority, true);
                mState->mSnapshot.mSavedNetworkCount =
                    static_cast<u8>(mState->mCredTable.count());
                persist_table = true;

                mState->mRoam.onConnected(conn_ssid, rssi, now);
                mState->mSnapshot.mTestingCredentials = false;
                mState->mSnapshot.mRolledBack = false;
                mState->mSnapshot.mWifiConnected = true;
                mState->mSnapshot.mRssi = rssi;
                mState->mSnapshot.mLastError[0] = '\0';
                copyFixedStr(mState->mSnapshot.mSsid, sizeof(mState->mSnapshot.mSsid), conn_ssid);
                copyFixedStr(mState->mSnapshot.mIp, sizeof(mState->mSnapshot.mIp), ip_str);
                copyFixedStr(mState->mSavedSsid, sizeof(mState->mSavedSsid), conn_ssid);
                mState->mSavedCallbackPending = !committed.mIsRoamSwitch;
                mState->mStatusDirty = true;
            } else if (!mState->mTxn.isActive()) {
                mState->mFailoverAttemptSsid[0] = '\0';
                mState->mSnapshot.mWifiConnected = true;
                mState->mSnapshot.mRssi = rssi;
                copyFixedStr(mState->mSnapshot.mSsid, sizeof(mState->mSnapshot.mSsid), conn_ssid);
                copyFixedStr(mState->mSnapshot.mIp, sizeof(mState->mSnapshot.mIp), ip_str);
                mState->mSnapshot.mLastError[0] = '\0';
                if (mState->mCredTable.markConnected(conn_ssid)) {
                    persist_table = true;
                }
                mState->mRoam.onConnected(conn_ssid, rssi, now);
                if (mState->mSnapshot.mPortalActive) {
                    mState->mPortalTeardownPending = true;
                    mState->mPortalHoldUntilMs = now + mState->mOptions.portal_hold_after_save_ms;
                } else {
                    mState->mSnapshot.mStatus = Status::ONLINE;
                }
                mState->mStatusDirty = true;
            }
        }

        if (commit_txn) {
            wifi_config_t flash_cfg = {};
            copyToWifiConfig(committed.mSsid, committed.mPass, flash_cfg);
            esp_wifi_set_storage(WIFI_STORAGE_FLASH);
            esp_wifi_set_config(WIFI_IF_STA, &flash_cfg);

            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mHomeWifiCfg = flash_cfg;
                mState->mHasHomeWifiCfg = true;
                if (mState->mSnapshot.mPortalActive) {
                    mState->mPortalTeardownPending = true;
                    mState->mPortalHoldUntilMs = now + mState->mOptions.portal_hold_after_save_ms;
                }
                if (mState->mOptions.enable_peer_sharing && committed.mShareWithPeers &&
                    committed.mHopsLeft > 0u && !committed.mIsRoamSwitch) {
                    mState->mShareCreds = committed;
                    mState->mPeers.resetSharedForGeneration(committed.mGeneration);
                    mState->mSharePhase = SharePhase::START_SCAN;
                    mState->mSharePhaseStartMs = now + mState->mOptions.portal_hold_after_save_ms;
                    mState->mShareAttempts = 0u;
                    mState->mSnapshot.mSharingPeers = true;
                    mState->mSnapshot.mStatus = Status::SHARING_PEERS;
                } else {
                    mState->mSnapshot.mStatus = Status::ONLINE;
                }
                mState->mStatusDirty = true;
            }
            scrubBuffer(&flash_cfg, sizeof(flash_cfg));
            scrubBuffer(&committed, sizeof(committed));
        }

        if (persist_table) {
            saveCredentialTableToNvs();
        }
    }

    void handleDisconnected(u8 reason, const char* disc_ssid, u32 now) FL_NO_EXCEPT {
        bool do_rollback = false;
        bool strict_auth = isStrictPasswordFailure(reason);
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (mState->mSharePhase == SharePhase::JOIN_PEER ||
                mState->mSharePhase == SharePhase::CHALLENGE_CONNECT ||
                mState->mSharePhase == SharePhase::CHALLENGE_SEND ||
                mState->mSharePhase == SharePhase::CHALLENGE_RECV ||
                mState->mSharePhase == SharePhase::CONNECT_HTTP ||
                mState->mSharePhase == SharePhase::SEND_HTTP ||
                mState->mSharePhase == SharePhase::RECV_HTTP) {
                return;
            }
            if (mState->mTxn.isActive()) {
                const bool ssid_matches =
                    (!disc_ssid || disc_ssid[0] == '\0' ||
                     fl::strcmp(disc_ssid, mState->mTxn.pending().mSsid) == 0);
                // Only fast-rollback on strict password/handshake failures for the
                // pending candidate; transient NO_AP_FOUND / AUTH_EXPIRE during APSTA
                // channel switches retries cleanly until connect_timeout_ms.
                if (ssid_matches && strict_auth &&
                    mState->mTxn.onAuthFailure() == TxnAction::ROLLBACK_AUTH_FAIL) {
                    do_rollback = true;
                }
            } else {
                if (mState->mSnapshot.mWifiConnected) {
                    mState->mDisconnectedSinceMs = now;
                    mState->mCredTable.recordFailure(mState->mSnapshot.mSsid, strict_auth, now,
                                                     mState->mOptions.backoff_base_ms,
                                                     mState->mOptions.backoff_max_ms);
                } else if (mState->mFailoverAttemptSsid[0] != '\0') {
                    // Failover attempt failed -> back off this candidate so next retry
                    // moves down the priority list instead of hammering a dead AP.
                    mState->mCredTable.recordFailure(mState->mFailoverAttemptSsid, strict_auth, now,
                                                     mState->mOptions.backoff_base_ms,
                                                     mState->mOptions.backoff_max_ms);
                    mState->mFailoverAttemptSsid[0] = '\0';
                }
                mState->mRoam.onDisconnected();
                mState->mSnapshot.mWifiConnected = false;
                mState->mSnapshot.mIp[0] = '\0';
                mState->mSnapshot.mRssi = 0;
                mState->mStatusDirty = true;
            }
        }
        if (do_rollback) {
            rollbackCredentials("Wi-Fi auth failed; rolled back", strict_auth, now);
        }
    }

    void processQueuedRequests(u32 now) FL_NO_EXCEPT {
        bool req_scan = false;
        bool req_apply = false;
        bool req_share = false;
        Credentials creds;

        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (mState->mReqApplyCreds && !mState->mTxn.isActive() &&
                mState->mSharePhase == SharePhase::NONE) {
                req_apply = true;
                creds = mState->mQueuedCreds;
                mState->mReqApplyCreds = false;
                scrubBuffer(&mState->mQueuedCreds, sizeof(mState->mQueuedCreds));
            } else if (mState->mReqScan && !mState->mSnapshot.mScanning &&
                       !mState->mTxn.isActive() && mState->mSharePhase == SharePhase::NONE) {
                req_scan = true;
                mState->mReqScan = false;
                mState->mSnapshot.mScanning = true;
            } else if (mState->mReqTriggerShare && mState->mSharePhase == SharePhase::NONE &&
                       !mState->mTxn.isActive()) {
                req_share = true;
                mState->mReqTriggerShare = false;
            }
        }

        if (req_apply) {
            beginCredentialTest(creds, now);
            scrubBuffer(&creds, sizeof(creds));
            return;
        }

        if (req_scan) {
            wifi_scan_config_t sc = {};
            sc.show_hidden = false;
            if (esp_wifi_scan_start(&sc, false) != ESP_OK) {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mSnapshot.mScanning = false;
            }
            return;
        }

        if (req_share) {
            wifi_config_t cur = {};
            if (esp_wifi_get_config(WIFI_IF_STA, &cur) == ESP_OK && cur.sta.ssid[0] != 0u) {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mHomeWifiCfg = cur;
                mState->mHasHomeWifiCfg = true;
                mState->mShareCreds = Credentials{};
                copySsidBytes(mState->mShareCreds.mSsid, sizeof(mState->mShareCreds.mSsid),
                              cur.sta.ssid, sizeof(cur.sta.ssid));
                copySsidBytes(mState->mShareCreds.mPass, sizeof(mState->mShareCreds.mPass),
                              cur.sta.password, sizeof(cur.sta.password));
                mState->mShareCreds.mGeneration = ++mState->mGenerationCounter;
                mState->mShareCreds.mHopsLeft = mState->mOptions.max_share_hops;
                mState->mShareCreds.mShareWithPeers = true;
                mState->mPeers.resetSharedForGeneration(mState->mShareCreds.mGeneration);
                mState->mSharePhase = SharePhase::START_SCAN;
                mState->mSharePhaseStartMs = now;
                mState->mShareAttempts = 0u;
                mState->mSnapshot.mSharingPeers = true;
                mState->mSnapshot.mStatus = Status::SHARING_PEERS;
                mState->mStatusDirty = true;
            }
            scrubBuffer(&cur, sizeof(cur));
        }
    }

    static void copyToWifiConfig(const char* ssid, const char* pass,
                                 wifi_config_t& cfg) FL_NO_EXCEPT {
        fl::memset(&cfg, 0, sizeof(cfg));
        const size_t slen = fl::strlen(ssid);
        const size_t sc = slen < sizeof(cfg.sta.ssid) ? slen : sizeof(cfg.sta.ssid);
        fl::memcpy(cfg.sta.ssid, ssid, sc);
        const size_t plen = fl::strlen(pass);
        const size_t pc = plen < sizeof(cfg.sta.password) ? plen : sizeof(cfg.sta.password);
        fl::memcpy(cfg.sta.password, pass, pc);
        cfg.sta.threshold.authmode = (plen == 0u) ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA_WPA2_PSK;
    }

    void beginCredentialTest(const Credentials& creds, u32 now) FL_NO_EXCEPT {
        esp_wifi_scan_stop();

        wifi_config_t cand = {};
        copyToWifiConfig(creds.mSsid, creds.mPass, cand);

        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            // Anti-brick rollback source: ALWAYS prefer verified mHomeWifiCfg
            // so an in-flight RAM failover config can never overwrite flash.
            if (mState->mHasHomeWifiCfg) {
                mState->mPrevWifiCfg = mState->mHomeWifiCfg;
                mState->mHadPrevWifiCfg = true;
            } else {
                mState->mHadPrevWifiCfg = false;
            }
            mState->mEvtGotIp = false;
            mState->mEvtDisconnected = false;
            mState->mFailoverAttemptSsid[0] = '\0';
            mState->mTxn.start(creds, now, mState->mOptions.connect_timeout_ms);
            mState->mLastTxnRetryMs = now;
            mState->mSnapshot.mTestingCredentials = true;
            mState->mSnapshot.mRolledBack = false;
            mState->mSnapshot.mScanning = false;
            mState->mSnapshot.mStatus = Status::TESTING_WIFI;
            mState->mSnapshot.mLastError[0] = '\0';
            mState->mStatusDirty = true;
        }

        esp_wifi_disconnect();
        esp_wifi_set_storage(WIFI_STORAGE_RAM);
        esp_wifi_set_config(WIFI_IF_STA, &cand);
        esp_wifi_connect();

        scrubBuffer(&cand, sizeof(cand));
    }

    void rollbackCredentials(const char* err_msg, bool auth_failed, u32 now) FL_NO_EXCEPT {
        bool had_prev = false;
        wifi_config_t prev = {};
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            const char* failed_ssid = mState->mTxn.pending().mSsid;
            if (failed_ssid[0] != '\0') {
                mState->mCredTable.recordFailure(failed_ssid, auth_failed, now,
                                                 mState->mOptions.backoff_base_ms,
                                                 mState->mOptions.backoff_max_ms);
            }
            had_prev = mState->mOptions.rollback_on_failure && mState->mHadPrevWifiCfg;
            if (had_prev) {
                prev = mState->mPrevWifiCfg;
            }
            mState->mTxn.cancel();
            mState->mLastRoamScanMs = now;
            mState->mSnapshot.mTestingCredentials = false;
            mState->mSnapshot.mRolledBack = true;
            mState->mSnapshot.mStatus = mState->mSnapshot.mPortalActive
                                            ? Status::ROLLED_BACK
                                            : Status::ERROR;
            copyFixedStr(mState->mSnapshot.mLastError, sizeof(mState->mSnapshot.mLastError),
                         err_msg);
            mState->mStatusDirty = true;
        }

        esp_wifi_disconnect();
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);
        if (had_prev) {
            esp_wifi_set_config(WIFI_IF_STA, &prev);
            esp_wifi_connect();
        }
        scrubBuffer(&prev, sizeof(prev));
    }

    void pollCredentialTxn(u32 now) FL_NO_EXCEPT {
        bool timed_out = false;
        bool retry_connect = false;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (!mState->mTxn.isActive()) return;
            if (mState->mTxn.pollTimeout(now) == TxnAction::ROLLBACK_TIMEOUT) {
                timed_out = true;
            } else if (static_cast<u32>(now - mState->mLastTxnRetryMs) >= kTxnRetryIntervalMs) {
                mState->mLastTxnRetryMs = now;
                retry_connect = true;
            }
        }
        if (timed_out) {
            rollbackCredentials("Wi-Fi connect timed out; rolled back", false, now);
        } else if (retry_connect) {
            esp_wifi_connect();
        }
    }

    // -----------------------------------------------------------------------
    // Non-Blocking Multi-Hop Sibling Credential Sharing State Machine
    // -----------------------------------------------------------------------

    void pollPeerSharing(u32 now) FL_NO_EXCEPT {
        SharePhase phase = SharePhase::NONE;
        u32 start_ms = 0u;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            phase = mState->mSharePhase;
            start_ms = mState->mSharePhaseStartMs;
        }
        if (phase == SharePhase::NONE) return;

        if (phase == SharePhase::START_SCAN) {
            if (static_cast<i32>(now - start_ms) < 0) return;
            if (isPortalActive()) {
                stopSetupPortal();
            }
            wifi_scan_config_t sc = {};
            sc.show_hidden = false;
            if (esp_wifi_scan_start(&sc, false) == ESP_OK) {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mSnapshot.mScanning = true;
                mState->mSharePhase = SharePhase::WAIT_SCAN;
                mState->mSharePhaseStartMs = now;
            } else {
                finishPeerSharing(now);
            }
            return;
        }

        if (phase == SharePhase::WAIT_SCAN) {
            if (static_cast<u32>(now - start_ms) >= 6000u) {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mSharePhase = SharePhase::PICK_NEXT;
                mState->mSharePhaseStartMs = now;
            }
            return;
        }

        if (phase == SharePhase::PICK_NEXT) {
            PeerInfo next_peer;
            bool found = false;
            bool any_attempts = false;
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                if (mState->mShareAttempts < kMaxShareAttemptsPerPass) {
                    found = mState->mPeers.nextUnsharedSetupPeer(next_peer);
                }
                any_attempts = (mState->mShareAttempts > 0u);
                if (found) {
                    mState->mShareTarget = next_peer;
                    ++mState->mShareAttempts;
                    mState->mSnapshot.mWifiConnected = false;
                    mState->mSnapshot.mIp[0] = '\0';
                    mState->mSharePhase = SharePhase::JOIN_PEER;
                    mState->mSharePhaseStartMs = now;
                } else if (any_attempts) {
                    mState->mSharePhase = SharePhase::RESTORE_HOME;
                    mState->mSharePhaseStartMs = now;
                }
            }
            if (found) {
                FL_DBG("[WifiPortal] sharing Wi-Fi with sibling AP " << next_peer.mApSsid);
                wifi_config_t peer_cfg = {};
                copyToWifiConfig(next_peer.mApSsid, "", peer_cfg);
                esp_wifi_disconnect();
                esp_wifi_set_storage(WIFI_STORAGE_RAM);
                esp_wifi_set_config(WIFI_IF_STA, &peer_cfg);
                esp_wifi_connect();
            } else if (any_attempts) {
                restoreHomeSta(now);
            } else {
                // Zero siblings needed help -> never disconnect already-online Home STA!
                finishPeerSharing(now);
            }
            return;
        }

        if (phase == SharePhase::JOIN_PEER) {
            if (static_cast<u32>(now - start_ms) >= kPeerJoinTimeoutMs) {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mPeers.markShared(mState->mShareTarget.mApSsid,
                                          mState->mShareCreds.mGeneration);
                mState->mSharePhase = SharePhase::PICK_NEXT;
                mState->mSharePhaseStartMs = now;
            }
            return;
        }

        if (phase == SharePhase::CHALLENGE_CONNECT) {
            closeSocket(mState->mShareFd);
            int fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (fd < 0) {
                advanceAfterPeerPost(false, now);
                return;
            }
            setNonBlocking(fd);

            u8 rand_bytes[8] = {};
            fillRandomHexBytes(rand_bytes, sizeof(rand_bytes));
            char rand_hex[17] = {};
            bytesToLowerHex(fl::span<const u8>(rand_bytes, sizeof(rand_bytes)),
                            fl::span<char>(rand_hex, sizeof(rand_hex)));
            char dev_name[25] = {};
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                copyFixedStr(dev_name, sizeof(dev_name), mState->mSnapshot.mDeviceName);
                mState->mSharePeerNonce[0] = '\0';
            }
            fl::snprintf(mState->mShareClientStr, sizeof(mState->mShareClientStr),
                         "%s-%s", dev_name, rand_hex);
            const int total = fl::snprintf(
                mState->mShareTx, sizeof(mState->mShareTx),
                "GET /api/peer-challenge?c=%s HTTP/1.1\r\n"
                "Host: 192.168.4.1\r\n"
                "Connection: close\r\n\r\n",
                mState->mShareClientStr);
            mState->mShareTxLen = (total > 0 && static_cast<size_t>(total) < sizeof(mState->mShareTx))
                                      ? static_cast<size_t>(total)
                                      : 0u;
            mState->mShareTxSent = 0u;
            mState->mShareRxLen = 0u;
            mState->mShareRx[0] = '\0';
            if (mState->mShareTxLen == 0u) {
                lwip_close(fd);
                advanceAfterPeerPost(false, now);
                return;
            }

            struct sockaddr_in dst = {};
            dst.sin_family = AF_INET;
            dst.sin_port = htons(80u);
            dst.sin_addr.s_addr = htonl(kPortalIpBe);
            const int rc = lwip_connect(fd, asSockaddr(&dst), sizeof(dst));
            if (rc == 0 || errno == EINPROGRESS) {
                mState->mShareFd = fd;
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mSharePhase = SharePhase::CHALLENGE_SEND;
                mState->mSharePhaseStartMs = now;
            } else {
                lwip_close(fd);
                advanceAfterPeerPost(false, now);
            }
            return;
        }

        if (phase == SharePhase::CHALLENGE_SEND) {
            if (static_cast<u32>(now - start_ms) >= kPeerHttpTimeoutMs || mState->mShareFd < 0) {
                advanceAfterPeerPost(false, now);
                return;
            }
            const ssize_t n = lwip_send(mState->mShareFd,
                                        mState->mShareTx + mState->mShareTxSent,
                                        mState->mShareTxLen - mState->mShareTxSent, 0);
            if (n > 0) {
                mState->mShareTxSent += static_cast<size_t>(n);
                if (mState->mShareTxSent >= mState->mShareTxLen) {
                    fl::unique_lock<fl::mutex> lock(mState->mMutex);
                    mState->mSharePhase = SharePhase::CHALLENGE_RECV;
                    mState->mSharePhaseStartMs = now;
                }
            } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINPROGRESS &&
                       errno != ENOTCONN) {
                advanceAfterPeerPost(false, now);
            }
            return;
        }

        if (phase == SharePhase::CHALLENGE_RECV) {
            bool done = false;
            if (static_cast<u32>(now - start_ms) >= kPeerHttpTimeoutMs) {
                done = true;
            } else {
                const size_t avail = sizeof(mState->mShareRx) - 1u - mState->mShareRxLen;
                if (avail > 0u) {
                    const ssize_t n = lwip_recv(mState->mShareFd,
                                                mState->mShareRx + mState->mShareRxLen, avail, 0);
                    if (n > 0) {
                        mState->mShareRxLen += static_cast<size_t>(n);
                        mState->mShareRx[mState->mShareRxLen] = '\0';
                    } else if (n == 0) {
                        done = true;
                    } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                        done = true;
                    }
                } else {
                    done = true;
                }
            }
            if (!done) return;

            closeSocket(mState->mShareFd);
            bool allow_post = false;
            char peer_nonce[kChallengeNonceHexLen + 1u] = {};
            const char* body_sep = fl::strstr(mState->mShareRx, "\r\n\r\n");
            PeerChallengeResponse chal;
            bool parsed = false;
            if (body_sep != nullptr && isHttp200Response(mState->mShareRx)) {
                const char* body_ptr = body_sep + 4u;
                const size_t blen = fl::strlen(body_ptr);
                parsed = parsePeerChallengeJson(
                    fl::span<const u8>(asBytesPtr(body_ptr), blen), chal);
            }
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                const PeerAuthMode mode = mState->mOptions.peer_auth_mode;
                const bool need_auth =
                    (mode == PeerAuthMode::REQUIRED) ||
                    (mode == PeerAuthMode::AUTO && mState->mHasFleetKey);
                if (need_auth) {
                    if (mState->mHasFleetKey && parsed && chal.mHasAuth &&
                        verifyChallengeProof(
                            fl::span<const u8, kFleetKeyBytes>(mState->mFleetKey, kFleetKeyBytes),
                            chal.mName, mState->mShareClientStr, chal.mProof)) {
                        allow_post = true;
                        copyFixedStr(peer_nonce, sizeof(peer_nonce), chal.mNonce);
                    }
                } else {
                    allow_post = true;
                    if (parsed) {
                        copyFixedStr(peer_nonce, sizeof(peer_nonce), chal.mNonce);
                    }
                }
                if (allow_post) {
                    copyFixedStr(mState->mSharePeerNonce, sizeof(mState->mSharePeerNonce),
                                 peer_nonce);
                    mState->mSharePhase = SharePhase::CONNECT_HTTP;
                    mState->mSharePhaseStartMs = now;
                }
            }
            if (!allow_post) {
                FL_WARN("[WifiPortal] sibling AP failed challenge-response; skipping "
                        << mState->mShareTarget.mApSsid);
                advanceAfterPeerPost(false, now);
            }
            return;
        }

        if (phase == SharePhase::CONNECT_HTTP) {
            closeSocket(mState->mShareFd);
            int fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            if (fd < 0) {
                advanceAfterPeerPost(false, now);
                return;
            }
            setNonBlocking(fd);

            char body[kPeerPostBufCap] = {};
            size_t body_len = 0u;
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                const u8 next_hops = (mState->mShareCreds.mHopsLeft > 0u)
                                         ? static_cast<u8>(mState->mShareCreds.mHopsLeft - 1u)
                                         : 0u;
                Credentials out_creds = mState->mShareCreds;
                copyFixedStr(out_creds.mNonce, sizeof(out_creds.mNonce), mState->mSharePeerNonce);
                out_creds.mProof[0] = '\0';
                if (mState->mHasFleetKey && out_creds.mNonce[0] != '\0') {
                    computePeerWifiProof(
                        fl::span<const u8, kFleetKeyBytes>(mState->mFleetKey, kFleetKeyBytes),
                        mState->mSnapshot.mDeviceName,
                        out_creds.mNonce,
                        out_creds.mSsid,
                        out_creds.mPass,
                        fl::span<char, kPeerProofHexLen + 1u>(out_creds.mProof));
                }
                body_len = formatPeerWifiJson(out_creds,
                                              mState->mSnapshot.mDeviceName,
                                              next_hops, body, sizeof(body));
                scrubBuffer(&out_creds, sizeof(out_creds));
            }
            const int total = fl::snprintf(
                mState->mShareTx, sizeof(mState->mShareTx),
                "POST /api/peer-wifi HTTP/1.1\r\n"
                "Host: 192.168.4.1\r\n"
                "Content-Type: application/json\r\n"
                "Content-Length: %u\r\n"
                "Connection: close\r\n\r\n%s",
                static_cast<unsigned>(body_len), body);
            scrubBuffer(body, sizeof(body));

            mState->mShareTxLen = (total > 0 && static_cast<size_t>(total) < sizeof(mState->mShareTx))
                                      ? static_cast<size_t>(total)
                                      : 0u;
            mState->mShareTxSent = 0u;
            mState->mShareRxLen = 0u;
            if (mState->mShareTxLen == 0u) {
                lwip_close(fd);
                advanceAfterPeerPost(false, now);
                return;
            }

            struct sockaddr_in dst = {};
            dst.sin_family = AF_INET;
            dst.sin_port = htons(80u);
            dst.sin_addr.s_addr = htonl(kPortalIpBe);
            const int rc = lwip_connect(fd, asSockaddr(&dst), sizeof(dst));
            if (rc == 0 || errno == EINPROGRESS) {
                mState->mShareFd = fd;
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mSharePhase = SharePhase::SEND_HTTP;
                mState->mSharePhaseStartMs = now;
            } else {
                lwip_close(fd);
                advanceAfterPeerPost(false, now);
            }
            return;
        }

        if (phase == SharePhase::SEND_HTTP) {
            if (static_cast<u32>(now - start_ms) >= kPeerHttpTimeoutMs || mState->mShareFd < 0) {
                advanceAfterPeerPost(false, now);
                return;
            }
            const ssize_t n = lwip_send(mState->mShareFd,
                                        mState->mShareTx + mState->mShareTxSent,
                                        mState->mShareTxLen - mState->mShareTxSent, 0);
            if (n > 0) {
                mState->mShareTxSent += static_cast<size_t>(n);
                if (mState->mShareTxSent >= mState->mShareTxLen) {
                    scrubBuffer(mState->mShareTx, sizeof(mState->mShareTx));
                    fl::unique_lock<fl::mutex> lock(mState->mMutex);
                    mState->mSharePhase = SharePhase::RECV_HTTP;
                    mState->mSharePhaseStartMs = now;
                }
            } else if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK && errno != EINPROGRESS &&
                       errno != ENOTCONN) {
                advanceAfterPeerPost(false, now);
            }
            return;
        }

        if (phase == SharePhase::RECV_HTTP) {
            if (static_cast<u32>(now - start_ms) >= kPeerHttpTimeoutMs) {
                advanceAfterPeerPost(false, now);
                return;
            }
            const size_t avail = sizeof(mState->mShareRx) - 1u - mState->mShareRxLen;
            if (avail > 0u) {
                const ssize_t n = lwip_recv(mState->mShareFd,
                                            mState->mShareRx + mState->mShareRxLen, avail, 0);
                if (n > 0) {
                    mState->mShareRxLen += static_cast<size_t>(n);
                    mState->mShareRx[mState->mShareRxLen] = '\0';
                    if (isHttp200Response(mState->mShareRx)) {
                        advanceAfterPeerPost(true, now);
                    }
                } else if (n == 0) {
                    advanceAfterPeerPost(isHttp200Response(mState->mShareRx), now);
                } else if (errno != EAGAIN && errno != EWOULDBLOCK) {
                    advanceAfterPeerPost(false, now);
                }
            } else {
                advanceAfterPeerPost(isHttp200Response(mState->mShareRx), now);
            }
            return;
        }

        if (phase == SharePhase::RESTORE_HOME) {
            if (static_cast<u32>(now - start_ms) >= 12000u) {
                finishPeerSharing(now);
            }
        }
    }

    void advanceAfterPeerPost(bool delivered, u32 now) FL_NO_EXCEPT {
        closeSocket(mState->mShareFd);
        scrubBuffer(mState->mShareTx, sizeof(mState->mShareTx));
        fl::unique_lock<fl::mutex> lock(mState->mMutex);
        mState->mPeers.markShared(mState->mShareTarget.mApSsid, mState->mShareCreds.mGeneration);
        if (delivered) {
            ++mState->mSnapshot.mPeersSharedCount;
        }
        syncPeerCountersLocked();
        mState->mSharePhase = SharePhase::PICK_NEXT;
        mState->mSharePhaseStartMs = now;
        mState->mStatusDirty = true;
    }

    void restoreHomeSta(u32 now) FL_NO_EXCEPT {
        wifi_config_t home = {};
        bool has_home = false;
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            has_home = mState->mHasHomeWifiCfg;
            if (has_home) {
                home = mState->mHomeWifiCfg;
            }
            scrubBuffer(&mState->mShareCreds, sizeof(mState->mShareCreds));
            mState->mSharePhaseStartMs = now;
        }
        esp_wifi_disconnect();
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);
        if (has_home) {
            esp_wifi_set_config(WIFI_IF_STA, &home);
            esp_wifi_connect();
        }
        scrubBuffer(&home, sizeof(home));
    }

    void finishPeerSharing(u32 now) FL_NO_EXCEPT {
        closeSocket(mState->mShareFd);
        scrubBuffer(mState->mShareTx, sizeof(mState->mShareTx));
        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            scrubBuffer(&mState->mShareCreds, sizeof(mState->mShareCreds));
            mState->mSharePhase = SharePhase::NONE;
            mState->mSnapshot.mSharingPeers = false;
            mState->mSnapshot.mStatus = mState->mSnapshot.mWifiConnected
                                            ? Status::ONLINE
                                            : (mState->mSnapshot.mPortalActive
                                                   ? Status::PORTAL_ACTIVE
                                                   : Status::IDLE);
            mState->mDisconnectedSinceMs = now;
            mState->mStatusDirty = true;
        }
    }

    // -----------------------------------------------------------------------
    // Auto-AP Fallback, Multi-Wi-Fi Failover & Anti-Hysteresis Roam Lifecycle
    // -----------------------------------------------------------------------

    void pollAutoPortalAndRoam(u32 now) FL_NO_EXCEPT {
        bool should_start_portal = false;
        bool should_stop_portal = false;
        bool should_try_failover = false;
        bool should_try_legacy_connect = false;
        bool should_sample_rssi = false;
        bool should_roam_scan = false;
        NetworkRecord failover_cand;

        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            mState->mCredTable.expireBackoffs(now);
            if (mState->mTxn.isActive() || mState->mSharePhase != SharePhase::NONE) {
                return;
            }
            if (mState->mSnapshot.mWifiConnected) {
                if (mState->mSnapshot.mPortalActive && mState->mPortalTeardownPending &&
                    static_cast<i32>(now - mState->mPortalHoldUntilMs) >= 0) {
                    should_stop_portal = true;
                } else if (!mState->mSnapshot.mPortalActive && mState->mOptions.enable_multi_wifi) {
                    if (static_cast<u32>(now - mState->mLastRssiSampleMs) >= kRssiSampleIntervalMs) {
                        mState->mLastRssiSampleMs = now;
                        should_sample_rssi = true;
                    }
                    // Only trigger periodic background roam scans when we have >1 saved
                    // network AND either a higher-priority AP exists or current EWMA RSSI
                    // is below the sticky comfort floor (-67 dBm), AND not inhibited/frozen.
                    const bool frozen =
                        mState->mRoam.isInhibited() ||
                        mState->mRoam.isFlapBudgetExhausted(
                            now, mState->mOptions.max_switches_per_window,
                            mState->mOptions.switch_window_ms);
                    mState->mSnapshot.mRoamingFrozen = frozen;
                    if (!frozen && !mState->mSnapshot.mScanning &&
                        mState->mCredTable.count() > 1u &&
                        static_cast<u32>(now - mState->mLastRoamScanMs) >=
                            mState->mOptions.roam_scan_interval_ms) {
                        const bool wants_promotion =
                            mState->mCredTable.hasHigherPriorityThan(mState->mSnapshot.mSsid);
                        const bool weak_link =
                            mState->mRoam.ewmaRssi() < mState->mOptions.sticky_rssi_dbm;
                        if (wants_promotion || weak_link) {
                            mState->mLastRoamScanMs = now;
                            mState->mPendingRoamEval = true;
                            mState->mReqScan = true;
                            should_roam_scan = true;
                        }
                    }
                }
            } else {
                if (!mState->mSnapshot.mPortalActive) {
                    if (static_cast<u32>(now - mState->mDisconnectedSinceMs) >=
                        mState->mOptions.offline_grace_ms) {
                        should_start_portal = true;
                    }
                }
                // Anti-wedge safeguard: while a phone is actively interacting with the
                // captive portal (within 30 s of last HTTP request), pause STA failover
                // channel-hopping so the user is NEVER kicked off the Setup AP!
                const bool portal_busy =
                    mState->mSnapshot.mPortalActive && mState->mHadHttpActivity &&
                    static_cast<u32>(now - mState->mLastHttpActivityMs) < kPortalHttpQuietMs;
                if (!should_start_portal && !portal_busy &&
                    static_cast<u32>(now - mState->mLastStaRetryMs) >= kStaRetryIntervalMs) {
                    mState->mLastStaRetryMs = now;
                    if (mState->mOptions.enable_multi_wifi && mState->mCredTable.count() > 0u) {
                        should_try_failover = mState->mCredTable.selectFailoverCandidate(
                            now,
                            fl::span<const ScanEntry>(mState->mScanNets, mState->mScanNetCount),
                            failover_cand);
                    } else if (!mState->mOptions.enable_multi_wifi) {
                        should_try_legacy_connect = true;
                    }
                }
            }
        }

        if (should_sample_rssi) {
            wifi_ap_record_t ap = {};
            if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                mState->mRoam.updateCurrentRssi(ap.rssi);
                mState->mSnapshot.mRssi = mState->mRoam.ewmaRssi();
            }
        }

        (void)should_roam_scan;

        if (should_start_portal) {
            startSetupPortal(now);
        } else if (should_stop_portal) {
            stopSetupPortal();
        } else if (should_try_failover) {
            {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                copyFixedStr(mState->mFailoverAttemptSsid,
                             sizeof(mState->mFailoverAttemptSsid), failover_cand.mSsid);
            }
            // Try the highest-priority non-backed-off saved network safely in RAM
            wifi_config_t cfg = {};
            copyToWifiConfig(failover_cand.mSsid, failover_cand.mPass, cfg);
            esp_wifi_set_storage(WIFI_STORAGE_RAM);
            esp_wifi_set_config(WIFI_IF_STA, &cfg);
            esp_wifi_set_storage(WIFI_STORAGE_FLASH);
            esp_wifi_connect();
            scrubBuffer(&cfg, sizeof(cfg));
        } else if (should_try_legacy_connect && hasSavedStaSsid()) {
            esp_wifi_connect();
        }
        scrubBuffer(&failover_cand, sizeof(failover_cand));
    }

    // -----------------------------------------------------------------------
    // LAN UDP Fleet Discovery Beacons (port 41927)
    // -----------------------------------------------------------------------

    void pollFleetBeacons(u32 now) FL_NO_EXCEPT {
        bool online = false;
        u16 port = 41927u;
        u32 interval = 10000u;
        char dev_name[25] = {};
        char ip_str[16] = {};
        i8 rssi = 0;
        bool send_due = false;
        bool prune_due = false;
        bool refresh_key_due = false;

        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            online = mState->mSnapshot.mWifiConnected && mState->mSharePhase == SharePhase::NONE;
            port = mState->mOptions.beacon_port;
            interval = mState->mOptions.beacon_interval_ms;
            copyFixedStr(dev_name, sizeof(dev_name), mState->mSnapshot.mDeviceName);
            copyFixedStr(ip_str, sizeof(ip_str), mState->mSnapshot.mIp);
            rssi = mState->mSnapshot.mRssi;
            if (online && (mState->mLastBeaconMs == 0u ||
                           static_cast<u32>(now - mState->mLastBeaconMs) >= interval)) {
                mState->mLastBeaconMs = now;
                send_due = true;
            }
            if (static_cast<u32>(now - mState->mLastPruneMs) >= kPeerPruneIntervalMs) {
                mState->mLastPruneMs = now;
                prune_due = true;
            }
            if (online && !mState->mHasFleetKey &&
                static_cast<u32>(now - mState->mLastFleetKeyRefreshMs) >= kFleetKeyRefreshIntervalMs) {
                mState->mLastFleetKeyRefreshMs = now;
                refresh_key_due = true;
            }
        }

        if (refresh_key_due) {
            loadFleetKeyFromNvs(nullptr);
        }

        if (prune_due) {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            mState->mPeers.pruneExpired(now);
            syncPeerCountersLocked();
        }

        if (!online) {
            closeSocket(mState->mBeaconFd);
            return;
        }

        if (mState->mBeaconFd < 0) {
            int fd = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
            if (fd >= 0) {
                int one = 1;
                lwip_setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
                lwip_setsockopt(fd, SOL_SOCKET, SO_BROADCAST, &one, sizeof(one));
                setNonBlocking(fd);
                struct sockaddr_in bind_addr = {};
                bind_addr.sin_family = AF_INET;
                bind_addr.sin_port = htons(port);
                bind_addr.sin_addr.s_addr = htonl(INADDR_ANY);
                if (lwip_bind(fd, asSockaddr(&bind_addr), sizeof(bind_addr)) == 0) {
                    mState->mBeaconFd = fd;
                } else {
                    lwip_close(fd);
                }
            }
        }
        if (mState->mBeaconFd < 0) return;

        if (send_due && ip_str[0] != '\0') {
            char bbuf[kBeaconBufCap] = {};
            const size_t blen = formatBeaconJson(dev_name, ip_str, rssi, bbuf, sizeof(bbuf));
            if (blen > 0u) {
                struct sockaddr_in bcast = {};
                bcast.sin_family = AF_INET;
                bcast.sin_port = htons(port);
                bcast.sin_addr.s_addr = htonl(INADDR_BROADCAST);
                lwip_sendto(mState->mBeaconFd, bbuf, blen, 0,
                            asConstSockaddr(&bcast), sizeof(bcast));
            }
        }

        u8 rx[kBeaconBufCap];
        for (int iter = 0; iter < 4; ++iter) {
            const ssize_t n = lwip_recv(mState->mBeaconFd, rx, sizeof(rx), 0);
            if (n <= 0) break;
            BeaconMessage msg;
            if (parseBeaconJson(fl::span<const u8>(rx, static_cast<size_t>(n)), msg)) {
                fl::unique_lock<fl::mutex> lock(mState->mMutex);
                if (fl::strcmp(msg.mName, mState->mSnapshot.mDeviceName) != 0) {
                    mState->mPeers.upsertOnlinePeer(msg.mName, msg.mIp, msg.mRssi, now);
                    syncPeerCountersLocked();
                }
            }
        }
    }

    void syncPeerCountersLocked() FL_NO_EXCEPT {
        mState->mSnapshot.mPeerCount = static_cast<u8>(mState->mPeers.count());
        mState->mSnapshot.mPeersNeedingWifi = mState->mPeers.countNeedingWifi();
    }

    void dispatchCallbacks() FL_NO_EXCEPT {
        fl::net::WifiPortal::StatusCallback status_cb;
        fl::net::WifiPortal::CredentialsSavedCallback saved_cb;
        Snapshot snap;
        char saved_ssid[33] = {};
        bool fire_status = false;
        bool fire_saved = false;

        {
            fl::unique_lock<fl::mutex> lock(mState->mMutex);
            if (mState->mStatusDirty && mState->mStatusCb) {
                fire_status = true;
                snap = mState->mSnapshot;
                status_cb = mState->mStatusCb;
                mState->mStatusDirty = false;
            }
            if (mState->mSavedCallbackPending && mState->mSavedCb) {
                fire_saved = true;
                copyFixedStr(saved_ssid, sizeof(saved_ssid), mState->mSavedSsid);
                saved_cb = mState->mSavedCb;
                mState->mSavedCallbackPending = false;
            }
        }

        if (fire_status && status_cb) {
            status_cb(snap);
        }
        if (fire_saved && saved_cb) {
            saved_cb(saved_ssid);
        }
    }
};

}  // namespace

fl::shared_ptr<IWifiPortal> platform_create_wifi_portal() FL_NO_EXCEPT {
    return fl::make_shared<Esp32WifiPortal>();
}

fl::shared_ptr<IWifiPortal> IWifiPortal::create() FL_NO_EXCEPT {
    return platform_create_wifi_portal();
}

}  // namespace platforms
}  // namespace fl

#endif  // FL_WIFI_PORTAL_HAS_PLATFORM_IMPL
