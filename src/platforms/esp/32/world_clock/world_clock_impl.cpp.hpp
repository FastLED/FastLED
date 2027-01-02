// IWYU pragma: private

/// @file platforms/esp/32/world_clock/world_clock_impl.cpp.hpp
/// @brief Pure ESP-IDF fl::net::WorldClock implementation:
///        - Coordinates SNTP with fl::net::Link via esp32_sntp
///        - Performs one-shot HTTPS IP geolocation with shared ~4.5 KB CA bundle
///        - Persists microdegree coordinates & POSIX TZ in dedicated NVS ("fl_time")
///        - Self-deleting FreeRTOS worker frees stack RAM once synced & cached.

#include "platforms/esp/32/fastled_root_certs.h"
#include "platforms/esp/32/sntp_lock.h"
#include "platforms/world_clock.h"

#ifdef FL_WORLD_CLOCK_HAS_PLATFORM_IMPL

#include "platforms/esp/32/net/wifi_sta_config.hpp"

// Pure ESP-IDF headers (never include Arduino.h in src/platforms/esp/)
// IWYU pragma: begin_keep
#include <esp_event.h>
#include <esp_http_client.h>
#include <esp_idf_version.h>
#include <esp_netif.h>
#include <esp_sntp.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <time.h>
// IWYU pragma: end_keep

#include "fl/log/log.h"
#include "fl/net/world_clock/protocol.h"
#include "fl/net/world_clock/world_clock.h"
#include "fl/stl/atomic.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/cstring.h"
#include "fl/stl/move.h"
#include "fl/stl/mutex.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/unique_ptr.h"
#include "fl/stl/vector.h"
#include "fl/time/calendar.h"
#include "fl/time/wall_clock.h"
#include "platforms/esp/32/net/netif_ip.h"

namespace fl {
namespace platforms {

namespace {

constexpr u32 kWorkerStackBytes = 12288u;
constexpr UBaseType_t kWorkerPriority = 1;
constexpr u32 kStopJoinTimeoutMs = 3000u;
constexpr u32 kWifiRetryIntervalMs = 5000u;
constexpr size_t kMaxGeoBodyBytes = 2048u;

inline u64 nowMs() FL_NO_EXCEPT {
    return static_cast<u64>(esp_timer_get_time() / 1000LL);
}

inline bool copyStr(fl::vector<char>& dst, const char* src) FL_NO_EXCEPT {
    dst.clear();
    if (!src || src[0] == '\0') {
        return true;
    }
    const size_t len = fl::strlen(src);
    dst.resize(len + 1);
    if (dst.size() != len + 1) {
        dst.clear();
        return false;
    }
    fl::memcpy(dst.data(), src, len);
    dst[len] = '\0';
    return true;
}

inline void copyFixedStr(char* dst, size_t cap, const char* src) FL_NO_EXCEPT {
    if (!dst || cap == 0) {
        return;
    }
    dst[0] = '\0';
    if (!src || src[0] == '\0') {
        return;
    }
    const size_t len = fl::strlen(src);
    const size_t n = len < (cap - 1) ? len : (cap - 1);
    fl::memcpy(dst, src, n);
    dst[n] = '\0';
}

inline const char* cStrOrNull(const fl::vector<char>& buf) FL_NO_EXCEPT {
    return (buf.empty() || buf[0] == '\0') ? nullptr : buf.data();
}

inline bool startsWith(const char* s, const char* prefix) FL_NO_EXCEPT {
    if (!s || !prefix) {
        return false;
    }
    const size_t plen = fl::strlen(prefix);
    return fl::strncmp(s, prefix, plen) == 0;
}

// Persistent static buffers for lwIP SNTP server hostnames.
// lwIP's esp_sntp_setservername() stores the raw const char* pointer without
// copying and dereferences it on every periodic poll in the TCPIP task, so
// hostnames MUST outlive WorkerContext / ESP32WorldClock destruction.
struct SntpHostnameStore {
    char mServers[3][64];
};

SntpHostnameStore& sntpHostnameStore() FL_NO_EXCEPT {
    static SntpHostnameStore sStore = {};
    return sStore;
}

// Must only be called while holding the esp32_sntp lock!
inline void startSntpServers(const char* s0, const char* s1,
                             const char* s2) FL_NO_EXCEPT {
    SntpHostnameStore& store = sntpHostnameStore();
#if defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0))
    if (esp_sntp_enabled()) {
        esp_sntp_stop();
    }
    copyFixedStr(store.mServers[0], sizeof(store.mServers[0]),
                 (s0 && s0[0] != '\0') ? s0 : "time.google.com");
    copyFixedStr(store.mServers[1], sizeof(store.mServers[1]),
                 (s1 && s1[0] != '\0') ? s1 : "time.cloudflare.com");
    copyFixedStr(store.mServers[2], sizeof(store.mServers[2]),
                 (s2 && s2[0] != '\0') ? s2 : "pool.ntp.org");
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, store.mServers[0]);
    esp_sntp_setservername(1, store.mServers[1]);
    esp_sntp_setservername(2, store.mServers[2]);
    esp_sntp_init();
#else
    if (sntp_enabled()) {
        sntp_stop();
    }
    copyFixedStr(store.mServers[0], sizeof(store.mServers[0]),
                 (s0 && s0[0] != '\0') ? s0 : "time.google.com");
    copyFixedStr(store.mServers[1], sizeof(store.mServers[1]),
                 (s1 && s1[0] != '\0') ? s1 : "time.cloudflare.com");
    copyFixedStr(store.mServers[2], sizeof(store.mServers[2]),
                 (s2 && s2[0] != '\0') ? s2 : "pool.ntp.org");
    sntp_setoperatingmode(SNTP_OPMODE_POLL);
    sntp_setservername(0, store.mServers[0]);
    sntp_setservername(1, store.mServers[1]);
    sntp_setservername(2, store.mServers[2]);
    sntp_init();
#endif
}

inline bool ensureNvsReady() FL_NO_EXCEPT {
    // Safety rule (mirrors Link): NEVER call nvs_flash_erase() on
    // ESP_ERR_NVS_NO_FREE_PAGES / ESP_ERR_NVS_NEW_VERSION_FOUND — doing so
    // would wipe fl_link pairing keys and saved Wi-Fi credentials.
    const esp_err_t err = nvs_flash_init();
    return err == ESP_OK;
}

inline bool loadNvsRecord(const char* ns,
                          fl::net::world_clock::NvsRecord& out) FL_NO_EXCEPT {
    out = fl::net::world_clock::NvsRecord();
    if (!ns || ns[0] == '\0' || !ensureNvsReady()) {
        return false;
    }
    nvs_handle_t h = 0;
    if (nvs_open(ns, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    u8 ver = 0u;
    u8 src = 0u;
    i32 lat_e6 = 0;
    i32 lon_e6 = 0;
    i32 tz_off = 0;
    i64 ts = 0;
    u32 ssid_h = 0u;

    const bool ok =
        nvs_get_u8(h, "ver", &ver) == ESP_OK &&
        nvs_get_i32(h, "lat_e6", &lat_e6) == ESP_OK &&
        nvs_get_i32(h, "lon_e6", &lon_e6) == ESP_OK &&
        nvs_get_u8(h, "src", &src) == ESP_OK;

    if (ok) {
        (void)nvs_get_i32(h, "tz_off", &tz_off);
        (void)nvs_get_i64(h, "ts", &ts);
        (void)nvs_get_u32(h, "ssid_h", &ssid_h);
        size_t tz_len = sizeof(out.mPosixTz);
        if (nvs_get_str(h, "tz", out.mPosixTz, &tz_len) != ESP_OK) {
            out.mPosixTz[0] = '\0';
        }
        out.mVersion = ver;
        out.mLatE6 = lat_e6;
        out.mLonE6 = lon_e6;
        out.mUtcOffsetSec = tz_off;
        out.mSource = static_cast<fl::net::world_clock::Source>(src);
        out.mTimestampUtc = ts;
        out.mSsidHash = ssid_h;
    }
    nvs_close(h);
    return ok && fl::net::world_clock::isValidNvsRecord(out);
}

inline bool saveNvsRecord(const char* ns,
                          const fl::net::world_clock::NvsRecord& rec) FL_NO_EXCEPT {
    if (!ns || ns[0] == '\0' || !fl::net::world_clock::isValidNvsRecord(rec) ||
        !ensureNvsReady()) {
        return false;
    }
    nvs_handle_t h = 0;
    if (nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) {
        return false;
    }
    const bool ok =
        nvs_set_u8(h, "ver", rec.mVersion) == ESP_OK &&
        nvs_set_i32(h, "lat_e6", rec.mLatE6) == ESP_OK &&
        nvs_set_i32(h, "lon_e6", rec.mLonE6) == ESP_OK &&
        nvs_set_i32(h, "tz_off", rec.mUtcOffsetSec) == ESP_OK &&
        nvs_set_u8(h, "src", static_cast<u8>(rec.mSource)) == ESP_OK &&
        nvs_set_i64(h, "ts", rec.mTimestampUtc) == ESP_OK &&
        nvs_set_u32(h, "ssid_h", rec.mSsidHash) == ESP_OK &&
        nvs_set_str(h, "tz", rec.mPosixTz) == ESP_OK &&
        nvs_commit(h) == ESP_OK;
    nvs_close(h);
    return ok;
}

inline void applyPosixTzToLibc(const char* posix_tz, i32 utc_offset_sec) FL_NO_EXCEPT {
    char formatted[32] = {};
    const char* tz_to_set = nullptr;
    if (posix_tz && posix_tz[0] != '\0') {
        tz_to_set = posix_tz;
    } else if (fl::net::world_clock::formatFixedOffsetPosixTz(
                   utc_offset_sec, formatted, sizeof(formatted))) {
        tz_to_set = formatted;
    }
    if (tz_to_set) {
        (void)setenv("TZ", tz_to_set, 1);
        tzset();
    }
}

inline bool staHasIp() FL_NO_EXCEPT {
    return netifHasUsableIp("WIFI_STA_DEF");
}

inline u32 currentStaSsidHash() FL_NO_EXCEPT {
    wifi_ap_record_t ap = {};
    if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) {
        return 0u;
    }
    char ssid[33] = {};
    fl::memcpy(ssid, ap.ssid, 32);
    ssid[32] = '\0';
    return fl::net::world_clock::hashSsidFnv1a(ssid);
}

inline bool ensureWifiStaStarted(const char* ssid,
                                 const char* pass) FL_NO_EXCEPT {
    const bool alreadyConnected = staHasIp();
    if (alreadyConnected && ssid && ssid[0] != '\0') { return true; }
    if (!ensureNvsReady()) {
        return false;
    }
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return false;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return false;
    }
    if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF")) {
        (void)esp_netif_create_default_wifi_sta();
    }
    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return false;
    }
    wifi_mode_t mode = WIFI_MODE_NULL;
    if (esp_wifi_get_mode(&mode) != ESP_OK ||
        (mode != WIFI_MODE_STA && mode != WIFI_MODE_APSTA)) {
        const wifi_mode_t target =
            (mode == WIFI_MODE_AP) ? WIFI_MODE_APSTA : WIFI_MODE_STA;
        if (esp_wifi_set_mode(target) != ESP_OK) {
            return false;
        }
    }
    if (ssid && ssid[0] != '\0') {
        wifi_config_t cfg = {};
        preferStrongestWifiAp(cfg.sta);
        const size_t slen = fl::strlen(ssid);
        const size_t scopy = slen < sizeof(cfg.sta.ssid) ? slen : sizeof(cfg.sta.ssid);
        fl::memcpy(cfg.sta.ssid, ssid, scopy);
        if (pass && pass[0] != '\0') {
            const size_t plen = fl::strlen(pass);
            const size_t pcopy =
                plen < sizeof(cfg.sta.password) ? plen : sizeof(cfg.sta.password);
            fl::memcpy(cfg.sta.password, pass, pcopy);
        }
        const esp_err_t configError = esp_wifi_set_config(WIFI_IF_STA, &cfg);
        volatile u8 *bytes = reinterpret_cast<volatile u8 *>(&cfg); // ok reinterpret cast - scrub credential copy
        for (size_t i = 0; i < sizeof(cfg); ++i) { bytes[i] = 0; }
        if (configError != ESP_OK) { return false; }
    } else {
        wifi_config_t saved = {};
        esp_err_t configError = esp_wifi_get_config(WIFI_IF_STA, &saved);
        if (configError == ESP_OK) {
            const bool changed = saved.sta.scan_method != WIFI_ALL_CHANNEL_SCAN ||
                                 saved.sta.sort_method != WIFI_CONNECT_AP_BY_SIGNAL;
            preferStrongestWifiAp(saved.sta);
            if (changed) { configError = esp_wifi_set_config(WIFI_IF_STA, &saved); }
        }
        volatile u8 *bytes = reinterpret_cast<volatile u8 *>(&saved); // ok reinterpret cast - scrub credential copy
        for (size_t i = 0; i < sizeof(saved); ++i) { bytes[i] = 0; }
        if (configError != ESP_OK) { return false; }
    }
    if (alreadyConnected) { return true; }
    u16 inactive_seconds = 0;
    const bool station_was_stopped =
        esp_wifi_get_inactive_time(WIFI_IF_STA, &inactive_seconds) == ESP_ERR_WIFI_NOT_STARTED;
    err = esp_wifi_start();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return false;
    }
    if (station_was_stopped && err == ESP_OK) {
        applyWifiStationPowerDefault();
    }
    (void)esp_wifi_connect();
    return true;
}

// Non-inlined with heap-backed body buffer so the 2 KB response buffer does
// not stack-overlap with mbedTLS's TLS handshake stack frame.
FL_NO_INLINE bool fetchGeoUrl(const char* url, const char* root_cert_pem,
                              bool allow_insecure_http,
                              fl::net::world_clock::GeoPayload& out) FL_NO_EXCEPT {
    if (!url || url[0] == '\0') {
        return false;
    }
    const bool is_https = startsWith(url, "https://");
    const bool is_http = startsWith(url, "http://");
    if (!is_https && !(is_http && allow_insecure_http)) {
        return false;
    }

    fl::vector<char> body(kMaxGeoBodyBytes + 1, '\0');
    if (body.size() != kMaxGeoBodyBytes + 1) {
        return false;
    }

    esp_http_client_config_t cfg = {};
    cfg.url = url;
    cfg.method = HTTP_METHOD_GET;
    cfg.timeout_ms = 8000;
    cfg.buffer_size = 1024;
    cfg.buffer_size_tx = 512;
    cfg.disable_auto_redirect = true;  // Never allow silent HTTPS->HTTP redirect downgrade
    if (is_https) {
        cfg.cert_pem = (root_cert_pem && root_cert_pem[0] != '\0')
                           ? root_cert_pem
                           : esp32_root_certs::defaultRootCertPem();
    }

    esp_http_client_handle_t client = esp_http_client_init(&cfg);
    if (!client) {
        return false;
    }
    (void)esp_http_client_set_header(client, "Accept", "application/json");
    (void)esp_http_client_set_header(client, "User-Agent", "FastLED-WorldClock/1");

    bool parsed = false;
    if (esp_http_client_open(client, 0) == ESP_OK) {
        const i64 content_len = esp_http_client_fetch_headers(client);
        const int status = esp_http_client_get_status_code(client);
        const bool is_chunked = esp_http_client_is_chunked_response(client);
        // Reject fetch_headers errors (< 0) and oversized Content-Length payloads.
        const bool header_ok =
            content_len >= 0 && status == 200 &&
            (is_chunked ||
             static_cast<size_t>(content_len) <= kMaxGeoBodyBytes);

        if (header_ok) {
            size_t total = 0;
            bool read_err = false;
            while (true) {
                const size_t avail = kMaxGeoBodyBytes - total;
                if (avail == 0) {
                    char extra = 0;
                    if (esp_http_client_read(client, &extra, 1) > 0) {
                        read_err = true;
                    }
                    break;
                }
                const int n = esp_http_client_read(
                    client, body.data() + total, static_cast<i32>(avail));
                if (n < 0) {
                    read_err = true;
                    break;
                }
                if (n == 0) {
                    break;
                }
                total += static_cast<size_t>(n);
            }
            const bool complete =
                !read_err && total > 0 &&
                (is_chunked
                     ? esp_http_client_is_complete_data_received(client)
                     : (content_len == 0 ||
                        total == static_cast<size_t>(content_len)));
            if (complete) {
                body[total] = '\0';
                parsed = fl::net::world_clock::parseGeoResponse(
                    body.data(), total, out);
            }
        }
        (void)esp_http_client_close(client);
    }
    (void)esp_http_client_cleanup(client);
    return parsed;
}

inline bool isProtectedLocationSource(
    fl::net::world_clock::Source src) FL_NO_EXCEPT {
    return src == fl::net::world_clock::Source::MANUAL ||
           src == fl::net::world_clock::Source::PROVISIONED;
}

struct WorkerContext {
    // Lock ordering (strictly enforced to prevent deadlock):
    //   1. Never hold ESP32WorldClock::mLock while acquiring mCommitMutex or mMutex.
    //   2. Always acquire mCommitMutex BEFORE mMutex when both are needed.
    // mCommitMutex serializes location commits (NVS write + libc TZ + snapshot)
    // between the background worker and setLocation() without blocking fast
    // poll()/location()/snapshot() readers on flash I/O.
    fl::mutex mCommitMutex;
    fl::mutex mMutex;
    fl::net::world_clock::Snapshot mSnapshot;
    fl::net::world_clock::NvsRecord mCachedNvs;
    bool mHasNvsRecord = false;
    fl::net::world_clock::Status mStatus = fl::net::world_clock::Status::IDLE;

    // Pending main-thread callback events dispatched from poll()
    bool mReadyPending = false;
    bool mStatusPending = false;
    fl::net::world_clock::Status mPendingStatus =
        fl::net::world_clock::Status::IDLE;
    bool mErrorPending = false;
    char mErrorMsg[96] = {};

    // Copied immutable config for worker execution
    fl::vector<char> mGeoUrl;
    fl::vector<char> mFallbackGeoUrl;
    fl::vector<char> mRootCertPem;
    fl::vector<char> mNvsNamespace;
    fl::vector<char> mNtp0;
    fl::vector<char> mNtp1;
    fl::vector<char> mNtp2;
    fl::vector<char> mSsid;
    fl::vector<char> mWifiPass;
    bool mManageWifi = false;
    u32 mSntpRetryMs = 30000u;
    u32 mGeoRefreshSec = 86400u;
    bool mSyncTime = true;
    bool mDiscoverLocation = true;
    bool mApplyPosixTz = true;
    bool mAllowInsecureHttp = false;

    fl::atomic<bool> mStopRequested{false};
    fl::atomic<bool> mWorkerRunning{false};
    fl::atomic<bool> mForceGeoRefresh{false};

    void setStatus(fl::net::world_clock::Status st) FL_NO_EXCEPT {
        fl::lock_guard<fl::mutex> lock{mMutex};
        if (mStopRequested.load(fl::memory_order_acquire)) {
            return;
        }
        if (mStatus != st) {
            mStatus = st;
            mPendingStatus = st;
            mStatusPending = true;
        }
    }

    void setError(const char* msg) FL_NO_EXCEPT {
        fl::lock_guard<fl::mutex> lock{mMutex};
        if (mStopRequested.load(fl::memory_order_acquire)) {
            return;
        }
        mStatus = fl::net::world_clock::Status::ERROR;
        mPendingStatus = mStatus;
        mStatusPending = true;
        copyFixedStr(mErrorMsg, sizeof(mErrorMsg), msg);
        mErrorPending = true;
    }
};

void workerEntry(void* arg) FL_NO_EXCEPT {
    fl::unique_ptr<fl::shared_ptr<WorkerContext>> holder{
        static_cast<fl::shared_ptr<WorkerContext>*>(arg)};
    fl::shared_ptr<WorkerContext> ctx = *holder;
    holder.reset();

    const TickType_t kWaitTicks =
        pdMS_TO_TICKS(250) > 0 ? pdMS_TO_TICKS(250) : 1;

    while (!ctx->mStopRequested.load(fl::memory_order_acquire)) {
        // 1. Wait for Wi-Fi / STA IP address (with periodic retry if managing Wi-Fi).
        ctx->setStatus(fl::net::world_clock::Status::WAITING_NETWORK);
        u64 last_wifi_try_ms = 0ULL;
        bool wifi_tried = false;
        while (!ctx->mStopRequested.load(fl::memory_order_acquire) &&
               !staHasIp()) {
            const u64 now = nowMs();
            if (ctx->mManageWifi &&
                (!wifi_tried || (now - last_wifi_try_ms) >= kWifiRetryIntervalMs)) {
                (void)ensureWifiStaStarted(cStrOrNull(ctx->mSsid),
                                           cStrOrNull(ctx->mWifiPass));
                wifi_tried = true;
                last_wifi_try_ms = now;
            }
            vTaskDelay(kWaitTicks);
        }
        if (ctx->mStopRequested.load(fl::memory_order_acquire)) {
            break;
        }

        // 2. Sync UTC time via coordinated SNTP (never races fl::net::Link).
        if (ctx->mSyncTime) {
            ctx->setStatus(fl::net::world_clock::Status::SYNCING_TIME);
            u64 last_attempt_ms = 0ULL;
            bool attempted = false;
            while (!ctx->mStopRequested.load(fl::memory_order_acquire) &&
                   ::time(nullptr) <
                       static_cast<::time_t>(fl::kMinValidUtcEpoch)) {
                const u64 now = nowMs();
                if (!attempted || (now - last_attempt_ms) >= ctx->mSntpRetryMs) {
                    if (esp32_sntp::tryAcquire(ctx->mSntpRetryMs)) {
                        startSntpServers(cStrOrNull(ctx->mNtp0),
                                         cStrOrNull(ctx->mNtp1),
                                         cStrOrNull(ctx->mNtp2));
                        esp32_sntp::release(true);
                    }
                    attempted = true;
                    last_attempt_ms = now;
                }
                vTaskDelay(kWaitTicks);
            }
            if (ctx->mStopRequested.load(fl::memory_order_acquire)) {
                break;
            }
            if (::time(nullptr) >= static_cast<::time_t>(fl::kMinValidUtcEpoch)) {
                fl::clearSeededUtcEpoch();
            }
        }

        // 3. Discover location via IP geolocation when cache is missing/stale/SSID changed.
        if (ctx->mDiscoverLocation) {
            const i64 now_utc = static_cast<i64>(::time(nullptr));
            const u32 ssid_hash = currentStaSsidHash();
            const bool force =
                ctx->mForceGeoRefresh.exchange(false, fl::memory_order_acq_rel);

            fl::net::world_clock::NvsRecord cached;
            bool has_cached = false;
            {
                fl::lock_guard<fl::mutex> lock{ctx->mMutex};
                cached = ctx->mCachedNvs;
                has_cached = ctx->mHasNvsRecord;
            }

            const bool need_fetch =
                force
                    ? !(has_cached && isProtectedLocationSource(cached.mSource))
                    : (!has_cached ||
                       fl::net::world_clock::shouldRefreshGeoCache(
                           cached, now_utc, ssid_hash, ctx->mGeoRefreshSec));

            if (need_fetch) {
                ctx->setStatus(
                    fl::net::world_clock::Status::DISCOVERING_LOCATION);
                fl::net::world_clock::GeoPayload payload;
                const char* primary = cStrOrNull(ctx->mGeoUrl);
                const char* fallback = cStrOrNull(ctx->mFallbackGeoUrl);
                const char* cert = cStrOrNull(ctx->mRootCertPem);

                bool got_geo =
                    fetchGeoUrl(primary, cert, ctx->mAllowInsecureHttp, payload);
                if (!got_geo && fallback &&
                    !ctx->mStopRequested.load(fl::memory_order_acquire)) {
                    got_geo = fetchGeoUrl(fallback, cert,
                                          ctx->mAllowInsecureHttp, payload);
                }

                // Abort immediately if stop() was called while HTTP was in flight
                // so no post-stop NVS/TZ/snapshot/callback side effects occur.
                if (ctx->mStopRequested.load(fl::memory_order_acquire)) {
                    break;
                }

                if (got_geo) {
                    fl::net::world_clock::NvsRecord rec;
                    rec.mVersion = fl::net::world_clock::kNvsRecordVersion;
                    rec.mLatE6 = fl::net::world_clock::encodeMicroDegrees(
                        payload.mLocation.mLatitude);
                    rec.mLonE6 = fl::net::world_clock::encodeMicroDegrees(
                        payload.mLocation.mLongitude);
                    rec.mUtcOffsetSec =
                        payload.mHasUtcOffset ? payload.mUtcOffsetSec : 0;
                    if (payload.mPosixTz[0] != '\0') {
                        copyFixedStr(rec.mPosixTz, sizeof(rec.mPosixTz),
                                     payload.mPosixTz);
                    } else if (payload.mHasUtcOffset) {
                        (void)fl::net::world_clock::formatFixedOffsetPosixTz(
                            rec.mUtcOffsetSec, rec.mPosixTz,
                            sizeof(rec.mPosixTz));
                    }
                    rec.mSource = fl::net::world_clock::Source::IP_GEO;
                    rec.mTimestampUtc =
                        now_utc >= fl::kMinValidUtcEpoch ? now_utc : 0;
                    rec.mSsidHash = ssid_hash;

                    // Serialize the full snapshot + NVS + libc TZ commit against
                    // concurrent setLocation() calls so an in-flight IP_GEO lookup
                    // can never overwrite a MANUAL or PROVISIONED record in NVS/TZ.
                    {
                        fl::lock_guard<fl::mutex> commit_lock{ctx->mCommitMutex};
                        bool apply_discovered = false;
                        {
                            fl::lock_guard<fl::mutex> lock{ctx->mMutex};
                            if (!ctx->mStopRequested.load(
                                    fl::memory_order_acquire) &&
                                (!ctx->mSnapshot.mLocationValid ||
                                 !isProtectedLocationSource(
                                     ctx->mSnapshot.mLocationSource))) {
                                ctx->mCachedNvs = rec;
                                ctx->mHasNvsRecord = true;
                                ctx->mSnapshot.mLocation = payload.mLocation;
                                ctx->mSnapshot.mLocationValid = true;
                                ctx->mSnapshot.mLocationSource =
                                    fl::net::world_clock::Source::IP_GEO;
                                ctx->mSnapshot.mUtcOffsetSec = rec.mUtcOffsetSec;
                                copyFixedStr(ctx->mSnapshot.mPosixTz,
                                             sizeof(ctx->mSnapshot.mPosixTz),
                                             rec.mPosixTz);
                                apply_discovered = true;
                            }
                        }
                        if (apply_discovered) {
                            (void)saveNvsRecord(cStrOrNull(ctx->mNvsNamespace),
                                                rec);
                            if (ctx->mApplyPosixTz) {
                                applyPosixTzToLibc(rec.mPosixTz,
                                                   rec.mUtcOffsetSec);
                            }
                        }
                    }
                } else if (!has_cached) {
                    ctx->setError("IP geolocation failed");
                }
            }
        }

        // 4. Mark READY and check if another refreshLocation() arrived before
        //    we exit (prevents dropped refresh races). Never call
        //    vTaskDelete(nullptr) while holding any lock_guard (FreeRTOS task
        //    deletion does not unwind stack destructors!).
        bool finished = false;
        {
            fl::lock_guard<fl::mutex> lock{ctx->mMutex};
            if (ctx->mStopRequested.load(fl::memory_order_acquire)) {
                break;
            }
            const i64 now_utc = fl::utcEpoch();
            ctx->mSnapshot.mUtcEpoch = now_utc;
            ctx->mSnapshot.mTimeValid = now_utc >= fl::kMinValidUtcEpoch;
            if (ctx->mStatus != fl::net::world_clock::Status::ERROR) {
                ctx->mStatus = fl::net::world_clock::Status::READY;
                ctx->mPendingStatus = ctx->mStatus;
                ctx->mStatusPending = true;
                ctx->mReadyPending = true;
            }
            if (!ctx->mDiscoverLocation) {
                ctx->mForceGeoRefresh.store(false, fl::memory_order_release);
            }
            if (!ctx->mForceGeoRefresh.load(fl::memory_order_acquire)) {
                // Clear mWorkerRunning under mMutex so refreshLocation() never
                // observes a window where mWorkerRunning is true yet we exit.
                ctx->mWorkerRunning.store(false, fl::memory_order_release);
                finished = true;
            }
        }
        if (finished) {
            ctx.reset();
            vTaskDelete(nullptr);
            return;
        }
    }

    {
        fl::lock_guard<fl::mutex> lock{ctx->mMutex};
        ctx->mWorkerRunning.store(false, fl::memory_order_release);
    }
    ctx.reset();
    vTaskDelete(nullptr);
}

class ESP32WorldClock : public IWorldClock {
  public:
    ESP32WorldClock() FL_NO_EXCEPT = default;
    ~ESP32WorldClock() FL_NO_EXCEPT override { stop(); }

    bool begin(const fl::net::world_clock::Options& options) FL_NO_EXCEPT override {
        return startInternal(false, nullptr, nullptr, options);
    }

    bool beginWiFi(const char* ssid, const char* wifi_pass,
                   const fl::net::world_clock::Options& options) FL_NO_EXCEPT override {
        return startInternal(true, ssid, wifi_pass, options);
    }

    void stop() FL_NO_EXCEPT override {
        fl::shared_ptr<WorkerContext> ctx;
        {
            fl::lock_guard<fl::mutex> lock{mLock};
            ctx = mCtx;
            mStarted = false;
        }
        if (ctx) {
            ctx->mStopRequested.store(true, fl::memory_order_release);
            {
                fl::lock_guard<fl::mutex> lock{ctx->mMutex};
                ctx->mStatus = fl::net::world_clock::Status::IDLE;
                ctx->mReadyPending = false;
                ctx->mStatusPending = false;
                ctx->mErrorPending = false;
            }
            const u64 t0 = nowMs();
            while (ctx->mWorkerRunning.load(fl::memory_order_acquire) &&
                   (nowMs() - t0) < kStopJoinTimeoutMs) {
                vTaskDelay(pdMS_TO_TICKS(10) > 0 ? pdMS_TO_TICKS(10) : 1);
            }
        }
    }

    void poll() FL_NO_EXCEPT override {
        fl::shared_ptr<WorkerContext> ctx;
        fl::net::WorldClock::ReadyCallback ready_cb;
        fl::net::WorldClock::StatusCallback status_cb;
        fl::net::WorldClock::ErrorCallback error_cb;
        {
            fl::lock_guard<fl::mutex> lock{mLock};
            if (!mStarted) {
                return;
            }
            ctx = mCtx;
            ready_cb = mReadyCb;
            status_cb = mStatusCb;
            error_cb = mErrorCb;
        }
        if (!ctx) {
            return;
        }

        bool fire_status = false;
        fl::net::world_clock::Status st = fl::net::world_clock::Status::IDLE;
        bool fire_error = false;
        char err_buf[96] = {};
        bool fire_ready = false;
        fl::net::world_clock::Snapshot snap;

        {
            fl::lock_guard<fl::mutex> lock{ctx->mMutex};
            if (ctx->mStopRequested.load(fl::memory_order_acquire)) {
                return;
            }
            if (ctx->mStatusPending) {
                fire_status = true;
                st = ctx->mPendingStatus;
                ctx->mStatusPending = false;
            }
            if (ctx->mErrorPending) {
                fire_error = true;
                copyFixedStr(err_buf, sizeof(err_buf), ctx->mErrorMsg);
                ctx->mErrorPending = false;
            }
            if (ctx->mReadyPending) {
                fire_ready = true;
                snap = ctx->mSnapshot;
                snap.mUtcEpoch = fl::utcEpoch();
                snap.mTimeValid = snap.mUtcEpoch >= fl::kMinValidUtcEpoch;
                ctx->mReadyPending = false;
            }
        }

        if (fire_status && status_cb) {
            status_cb(st);
        }
        if (fire_error && error_cb) {
            error_cb(err_buf);
        }
        if (fire_ready && ready_cb) {
            ready_cb(snap);
        }
    }

    bool isTimeValid() const FL_NO_EXCEPT override {
        return fl::isUtcValid();
    }

    bool hasLocation() const FL_NO_EXCEPT override {
        fl::shared_ptr<WorkerContext> ctx;
        {
            fl::lock_guard<fl::mutex> lock{mLock};
            if (!mCtx) {
                return mManualSnapshot.mLocationValid;
            }
            ctx = mCtx;
        }
        fl::lock_guard<fl::mutex> lock{ctx->mMutex};
        return ctx->mSnapshot.mLocationValid;
    }

    i64 utcEpoch() const FL_NO_EXCEPT override {
        return fl::utcEpoch();
    }

    fl::GeoLocation location() const FL_NO_EXCEPT override {
        fl::shared_ptr<WorkerContext> ctx;
        {
            fl::lock_guard<fl::mutex> lock{mLock};
            if (!mCtx) {
                return mManualSnapshot.mLocation;
            }
            ctx = mCtx;
        }
        fl::lock_guard<fl::mutex> lock{ctx->mMutex};
        return ctx->mSnapshot.mLocation;
    }

    fl::net::world_clock::Snapshot snapshot() const FL_NO_EXCEPT override {
        fl::net::world_clock::Snapshot out;
        fl::shared_ptr<WorkerContext> ctx;
        {
            fl::lock_guard<fl::mutex> lock{mLock};
            if (!mCtx) {
                out = mManualSnapshot;
                out.mUtcEpoch = fl::utcEpoch();
                out.mTimeValid = out.mUtcEpoch >= fl::kMinValidUtcEpoch;
                return out;
            }
            ctx = mCtx;
        }
        {
            fl::lock_guard<fl::mutex> lock{ctx->mMutex};
            out = ctx->mSnapshot;
        }
        out.mUtcEpoch = fl::utcEpoch();
        out.mTimeValid = out.mUtcEpoch >= fl::kMinValidUtcEpoch;
        return out;
    }

    fl::net::world_clock::Status status() const FL_NO_EXCEPT override {
        fl::shared_ptr<WorkerContext> ctx;
        {
            fl::lock_guard<fl::mutex> lock{mLock};
            if (!mStarted || !mCtx) {
                return fl::net::world_clock::Status::IDLE;
            }
            ctx = mCtx;
        }
        fl::lock_guard<fl::mutex> lock{ctx->mMutex};
        return ctx->mStatus;
    }

    bool setLocation(fl::GeoLocation loc, const char* posix_tz,
                     i32 utc_offset_sec, bool persist) FL_NO_EXCEPT override {
        if (!loc.isValid() ||
            utc_offset_sec < fl::net::world_clock::kMinUtcOffsetSec ||
            utc_offset_sec > fl::net::world_clock::kMaxUtcOffsetSec) {
            return false;
        }
        fl::net::world_clock::NvsRecord rec;
        rec.mVersion = fl::net::world_clock::kNvsRecordVersion;
        rec.mLatE6 = fl::net::world_clock::encodeMicroDegrees(loc.mLatitude);
        rec.mLonE6 = fl::net::world_clock::encodeMicroDegrees(loc.mLongitude);
        rec.mUtcOffsetSec = utc_offset_sec;
        copyFixedStr(rec.mPosixTz, sizeof(rec.mPosixTz), posix_tz);
        rec.mSource = fl::net::world_clock::Source::MANUAL;
        const i64 now_utc = fl::utcEpoch();
        rec.mTimestampUtc = now_utc >= fl::kMinValidUtcEpoch ? now_utc : 0;
        rec.mSsidHash = 0u;

        // Serialize concurrent setLocation() calls so mManualSnapshot, active
        // snapshot, NVS, and libc TZ are always committed in the same order.
        // Lock order: mSetLocationLock -> mLock (released) -> mCommitMutex -> mMutex.
        fl::lock_guard<fl::mutex> call_lock{mSetLocationLock};

        fl::shared_ptr<WorkerContext> ctx;
        {
            fl::lock_guard<fl::mutex> lock{mLock};
            // Always update mManualSnapshot so subsequent begin() preserves
            // in-memory MANUAL overrides even when persist == false.
            mManualSnapshot.mLocation = loc;
            mManualSnapshot.mLocationValid = true;
            mManualSnapshot.mLocationSource = fl::net::world_clock::Source::MANUAL;
            mManualSnapshot.mUtcOffsetSec = utc_offset_sec;
            copyFixedStr(mManualSnapshot.mPosixTz,
                         sizeof(mManualSnapshot.mPosixTz), rec.mPosixTz);
            ctx = mCtx;
        }

        const char* ns = "fl_time";
        bool apply_tz = true;
        bool persisted_ok = true;
        if (ctx) {
            fl::lock_guard<fl::mutex> commit_lock{ctx->mCommitMutex};
            {
                fl::lock_guard<fl::mutex> lock{ctx->mMutex};
                ctx->mCachedNvs = rec;
                ctx->mHasNvsRecord = true;
                ctx->mSnapshot.mLocation = loc;
                ctx->mSnapshot.mLocationValid = true;
                ctx->mSnapshot.mLocationSource =
                    fl::net::world_clock::Source::MANUAL;
                ctx->mSnapshot.mUtcOffsetSec = utc_offset_sec;
                copyFixedStr(ctx->mSnapshot.mPosixTz,
                             sizeof(ctx->mSnapshot.mPosixTz), rec.mPosixTz);
                if (cStrOrNull(ctx->mNvsNamespace)) {
                    ns = cStrOrNull(ctx->mNvsNamespace);
                }
                apply_tz = ctx->mApplyPosixTz;
            }
            if (apply_tz) {
                applyPosixTzToLibc(rec.mPosixTz, rec.mUtcOffsetSec);
            }
            if (persist) {
                persisted_ok = saveNvsRecord(ns, rec);
                if (!persisted_ok) {
                    FL_WARN("WorldClock: failed to persist manual location to NVS");
                }
            }
        } else {
            if (apply_tz) {
                applyPosixTzToLibc(rec.mPosixTz, rec.mUtcOffsetSec);
            }
            if (persist) {
                persisted_ok = saveNvsRecord(ns, rec);
                if (!persisted_ok) {
                    FL_WARN("WorldClock: failed to persist manual location to NVS");
                }
            }
        }
        return persisted_ok;
    }

    void refreshLocation() FL_NO_EXCEPT override {
        fl::lock_guard<fl::mutex> lock{mLock};
        if (!mStarted || !mCtx || !mCtx->mDiscoverLocation ||
            mCtx->mStopRequested.load(fl::memory_order_acquire)) {
            return;
        }
        // Set mForceGeoRefresh and check mWorkerRunning under ctx->mMutex so
        // an exiting worker either picks up the refresh or has already cleared
        // mWorkerRunning so we spawn a fresh worker cleanly.
        bool need_spawn = false;
        {
            fl::lock_guard<fl::mutex> ctx_lock{mCtx->mMutex};
            mCtx->mForceGeoRefresh.store(true, fl::memory_order_release);
            if (!mCtx->mWorkerRunning.load(fl::memory_order_acquire)) {
                need_spawn = true;
            }
        }
        if (need_spawn) {
            (void)spawnWorkerIfIdle(mCtx);
        }
    }

    void onReady(fl::net::WorldClock::ReadyCallback cb) FL_NO_EXCEPT override {
        fl::lock_guard<fl::mutex> lock{mLock};
        mReadyCb = fl::move(cb);
    }

    void onStatus(fl::net::WorldClock::StatusCallback cb) FL_NO_EXCEPT override {
        fl::lock_guard<fl::mutex> lock{mLock};
        mStatusCb = fl::move(cb);
    }

    void onError(fl::net::WorldClock::ErrorCallback cb) FL_NO_EXCEPT override {
        fl::lock_guard<fl::mutex> lock{mLock};
        mErrorCb = fl::move(cb);
    }

  private:
    bool spawnWorkerIfIdle(const fl::shared_ptr<WorkerContext>& ctx) FL_NO_EXCEPT {
        bool expected = false;
        if (!ctx->mWorkerRunning.compare_exchange_strong(
                expected, true, fl::memory_order_acq_rel)) {
            return true;  // already running
        }
        auto holder = fl::make_unique<fl::shared_ptr<WorkerContext>>(ctx);
        if (!holder) {
            ctx->mWorkerRunning.store(false, fl::memory_order_release);
            return false;
        }
        TaskHandle_t task = nullptr;
        if (xTaskCreate(workerEntry, "fl_wclock", kWorkerStackBytes,
                        holder.get(), kWorkerPriority, &task) != pdPASS) {
            ctx->mWorkerRunning.store(false, fl::memory_order_release);
            return false;
        }
        (void)holder.release();
        return true;
    }

    bool startInternal(bool manage_wifi, const char* ssid, const char* pass,
                       const fl::net::world_clock::Options& options) FL_NO_EXCEPT {
        stop();

        auto ctx = fl::make_shared<WorkerContext>();
        if (!ctx) {
            return false;
        }

        const char* ns = (options.nvs_namespace && options.nvs_namespace[0] != '\0')
                             ? options.nvs_namespace
                             : "fl_time";
        if (!copyStr(ctx->mGeoUrl, options.geo_url) ||
            !copyStr(ctx->mFallbackGeoUrl, options.fallback_geo_url) ||
            !copyStr(ctx->mRootCertPem, options.root_cert_pem) ||
            !copyStr(ctx->mNvsNamespace, ns) ||
            !copyStr(ctx->mNtp0, options.ntp_server_0) ||
            !copyStr(ctx->mNtp1, options.ntp_server_1) ||
            !copyStr(ctx->mNtp2, options.ntp_server_2) ||
            !copyStr(ctx->mSsid, ssid) ||
            !copyStr(ctx->mWifiPass, pass)) {
            return false;
        }

        ctx->mManageWifi = manage_wifi;
        ctx->mSntpRetryMs =
            options.sntp_retry_ms > 0u ? options.sntp_retry_ms : 30000u;
        ctx->mGeoRefreshSec = options.geo_refresh_sec;
        ctx->mSyncTime = options.sync_time;
        ctx->mDiscoverLocation = options.discover_location;
        ctx->mApplyPosixTz = options.apply_posix_tz;
        ctx->mAllowInsecureHttp = options.allow_insecure_http;

        // Apply any MANUAL location set before begin(), otherwise synchronously
        // load cached/provisioned NVS location so hasLocation() is true on Frame 1.
        {
            fl::lock_guard<fl::mutex> lock{mLock};
            if (mManualSnapshot.mLocationValid) {
                ctx->mSnapshot = mManualSnapshot;
                ctx->mCachedNvs.mVersion = fl::net::world_clock::kNvsRecordVersion;
                ctx->mCachedNvs.mLatE6 = fl::net::world_clock::encodeMicroDegrees(
                    mManualSnapshot.mLocation.mLatitude);
                ctx->mCachedNvs.mLonE6 = fl::net::world_clock::encodeMicroDegrees(
                    mManualSnapshot.mLocation.mLongitude);
                ctx->mCachedNvs.mUtcOffsetSec = mManualSnapshot.mUtcOffsetSec;
                copyFixedStr(ctx->mCachedNvs.mPosixTz,
                             sizeof(ctx->mCachedNvs.mPosixTz),
                             mManualSnapshot.mPosixTz);
                ctx->mCachedNvs.mSource = fl::net::world_clock::Source::MANUAL;
                ctx->mHasNvsRecord = true;
            }
        }

        if (!ctx->mHasNvsRecord) {
            fl::net::world_clock::NvsRecord rec;
            if (loadNvsRecord(ns, rec)) {
                ctx->mCachedNvs = rec;
                ctx->mHasNvsRecord = true;
                ctx->mSnapshot.mLocation = fl::GeoLocation(
                    fl::net::world_clock::decodeMicroDegrees(rec.mLatE6),
                    fl::net::world_clock::decodeMicroDegrees(rec.mLonE6));
                ctx->mSnapshot.mLocationValid = ctx->mSnapshot.mLocation.isValid();
                ctx->mSnapshot.mLocationSource = rec.mSource;
                ctx->mSnapshot.mUtcOffsetSec = rec.mUtcOffsetSec;
                copyFixedStr(ctx->mSnapshot.mPosixTz,
                             sizeof(ctx->mSnapshot.mPosixTz), rec.mPosixTz);
                if (ctx->mApplyPosixTz) {
                    applyPosixTzToLibc(rec.mPosixTz, rec.mUtcOffsetSec);
                }
            }
        }

        {
            fl::lock_guard<fl::mutex> lock{mLock};
            mCtx = ctx;
            mStarted = true;
            if (!spawnWorkerIfIdle(ctx)) {
                mStarted = false;
                FL_WARN("WorldClock: failed to create background worker task");
                ctx->setError("Worker task creation failed");
                return false;
            }
        }
        return true;
    }

    fl::mutex mSetLocationLock;
    mutable fl::mutex mLock;
    fl::shared_ptr<WorkerContext> mCtx;
    fl::net::world_clock::Snapshot mManualSnapshot;
    fl::net::WorldClock::ReadyCallback mReadyCb;
    fl::net::WorldClock::StatusCallback mStatusCb;
    fl::net::WorldClock::ErrorCallback mErrorCb;
    bool mStarted = false;
};

}  // namespace

fl::shared_ptr<IWorldClock> platform_create_world_clock() FL_NO_EXCEPT {
    return fl::make_shared<ESP32WorldClock>();
}

fl::shared_ptr<IWorldClock> IWorldClock::create() FL_NO_EXCEPT {
    return platform_create_world_clock();
}

}  // namespace platforms
}  // namespace fl

#endif  // FL_WORLD_CLOCK_HAS_PLATFORM_IMPL
