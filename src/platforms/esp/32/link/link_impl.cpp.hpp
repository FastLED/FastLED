// IWYU pragma: private

/// @file platforms/esp/32/link/link_impl.cpp.hpp
/// @brief Pure ESP-IDF FastLED Link implementation (zero Arduino/cJSON/sprintf/crt_bundle bloat).

#include "platforms/link.h"

#if FL_LINK_HAS_PLATFORM_IMPL

// Pure ESP-IDF headers (never include Arduino.h in src/platforms/esp/)
// IWYU pragma: begin_keep
#include <esp_event.h>
#include <esp_http_client.h>
#include <esp_idf_version.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <esp_sntp.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <time.h>
// IWYU pragma: end_keep

#include "fl/log/log.h"
#include "fl/net/link/link.h"
#include "fl/net/link/protocol.h"
#include "fl/stl/atomic.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/cstring.h"
#include "fl/stl/move.h"
#include "fl/stl/mutex.h"
#include "fl/stl/span.h"
#include "fl/stl/string.h"
#include "fl/stl/vector.h"
#include "platforms/esp/32/link/root_certs.h"

namespace fl {
namespace platforms {

namespace {

constexpr time_t kMinValidEpoch = 1700000000;  // 2023-11-14 UTC
constexpr size_t kChunkBytes = 2048;
constexpr u32 kWorkerStackBytes = 12288;
constexpr UBaseType_t kWorkerPriority = 1;
constexpr u8 kEsp32ImageMagic = 0xE9u;
constexpr u32 kInitialWifiRetryMs = 2000;
constexpr u32 kStopJoinTimeoutMs = 3000;

inline int sha256Starts(mbedtls_sha256_context* ctx) FL_NO_EXCEPT {
#if defined(MBEDTLS_VERSION_MAJOR) && MBEDTLS_VERSION_MAJOR >= 3
    return mbedtls_sha256_starts(ctx, 0);
#else
    return mbedtls_sha256_starts_ret(ctx, 0);
#endif
}

inline int sha256Update(mbedtls_sha256_context* ctx, const void* data,
                        size_t len) FL_NO_EXCEPT {
    const unsigned char* bytes = static_cast<const unsigned char*>(data);
#if defined(MBEDTLS_VERSION_MAJOR) && MBEDTLS_VERSION_MAJOR >= 3
    return mbedtls_sha256_update(ctx, bytes, len);
#else
    return mbedtls_sha256_update_ret(ctx, bytes, len);
#endif
}

inline int sha256Finish(mbedtls_sha256_context* ctx,
                        fl::span<u8, 32> out) FL_NO_EXCEPT {
#if defined(MBEDTLS_VERSION_MAJOR) && MBEDTLS_VERSION_MAJOR >= 3
    return mbedtls_sha256_finish(ctx, out.data());
#else
    return mbedtls_sha256_finish_ret(ctx, out.data());
#endif
}

inline void startSntp() FL_NO_EXCEPT {
#if defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0))
    if (esp_sntp_enabled()) {
        esp_sntp_stop();
    }
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "time.google.com");
    esp_sntp_setservername(1, "time.cloudflare.com");
    esp_sntp_setservername(2, "pool.ntp.org");
    esp_sntp_init();
#else
    if (sntp_enabled()) {
        sntp_stop();
    }
    sntp_setoperatingmode(SNTP_OPMODE_POLL);
    sntp_setservername(0, "time.google.com");
    sntp_setservername(1, "time.cloudflare.com");
    sntp_setservername(2, "pool.ntp.org");
    sntp_init();
#endif
}

inline u64 nowMs() FL_NO_EXCEPT {
    return static_cast<u64>(esp_timer_get_time() / 1000LL);
}

inline void fillRandomHex32(fl::span<char, fl::net::link::kKeyHexLen + 1> out) FL_NO_EXCEPT {
    u8 raw[16];
    esp_fill_random(raw, sizeof(raw));
    fl::net::link::bytesToHex(fl::span<const u8>(raw, sizeof(raw)),
                              out.data(), out.size());
}

inline bool joinUrl(char* out, size_t cap, const char* base,
                    const char* suffix) FL_NO_EXCEPT {
    if (!out || cap == 0 || !base || !suffix) {
        return false;
    }
    size_t pos = 0;
    for (const char* p = base; *p != '\0'; ++p) {
        if (pos + 1 >= cap) {
            out[0] = '\0';
            return false;
        }
        out[pos++] = *p;
    }
    for (const char* p = suffix; *p != '\0'; ++p) {
        if (pos + 1 >= cap) {
            out[0] = '\0';
            return false;
        }
        out[pos++] = *p;
    }
    out[pos] = '\0';
    return true;
}

/// Thread-safe callback holder shared between ESP32Link and its worker context.
struct CallbackSet {
    fl::mutex mu;
    fl::function<void(size_t, size_t)> progress;
    fl::function<void(const char*)> error;
    fl::function<void(fl::net::link::Status)> status;
    fl::function<void()> before_reboot;
};

class ScopedHttpClient {
public:
    ScopedHttpClient(const char* url, bool use_tls, const char* root_cert_pem,
                     const char* bearer_header, int timeout_ms) FL_NO_EXCEPT
        : mHandle(nullptr) {
        esp_http_client_config_t cfg = {};
        cfg.url = url;
        cfg.timeout_ms = timeout_ms;
        cfg.disable_auto_redirect = true;
        if (use_tls) {
            cfg.cert_pem = root_cert_pem ? root_cert_pem
                                         : link_detail::defaultRootCertPem();
        }
        mHandle = esp_http_client_init(&cfg);
        if (mHandle && bearer_header && bearer_header[0] != '\0') {
            esp_http_client_set_header(mHandle, "Authorization", bearer_header);
        }
    }

    ~ScopedHttpClient() FL_NO_EXCEPT {
        if (mHandle) {
            esp_http_client_cleanup(mHandle);
        }
    }

    ScopedHttpClient(const ScopedHttpClient&) = delete;
    ScopedHttpClient& operator=(const ScopedHttpClient&) = delete;

    esp_http_client_handle_t handle() const FL_NO_EXCEPT { return mHandle; }

    int postJson(const char* body, size_t body_len, char* reply, size_t reply_cap,
                 size_t& out_reply_len) FL_NO_EXCEPT {
        out_reply_len = 0;
        if (!mHandle || !body || !reply || reply_cap == 0) {
            return -1;
        }
        reply[0] = '\0';
        esp_http_client_set_method(mHandle, HTTP_METHOD_POST);
        esp_http_client_set_header(mHandle, "Content-Type", "application/json");
        if (esp_http_client_open(mHandle, static_cast<i32>(body_len)) != ESP_OK) {
            return -1;
        }
        if (body_len > 0) {
            int written = esp_http_client_write(mHandle, body, static_cast<i32>(body_len));
            if (written != static_cast<i32>(body_len)) {
                return -1;
            }
        }
        i64 header_len = esp_http_client_fetch_headers(mHandle);
        if (header_len < 0) {
            return -1;
        }
        const int status_code = esp_http_client_get_status_code(mHandle);

        // Return non-200 status codes (e.g., 401 Unauthorized) immediately;
        // ~ScopedHttpClient() closes the single-use socket without draining
        // potentially huge proxy error bodies.
        if (status_code != 200) {
            return status_code;
        }

        const bool is_chunked = esp_http_client_is_chunked_response(mHandle);
        if (!is_chunked && static_cast<size_t>(header_len) >= reply_cap) {
            return -1;
        }
        int actual = esp_http_client_read_response(mHandle, reply,
                                                   static_cast<i32>(reply_cap - 1));
        if (actual < 0 || static_cast<size_t>(actual) >= reply_cap) {
            return -1;
        }
        if (!is_chunked && header_len > 0 && actual != header_len) {
            return -1;
        }
        // Reject silently truncated chunked 200 responses.
        if (is_chunked && !esp_http_client_is_complete_data_received(mHandle)) {
            char extra = 0;
            if (esp_http_client_read(mHandle, &extra, 1) > 0 ||
                !esp_http_client_is_complete_data_received(mHandle)) {
                return -1;
            }
        }
        reply[actual] = '\0';
        out_reply_len = static_cast<size_t>(actual);
        return status_code;
    }

private:
    esp_http_client_handle_t mHandle;
};

/// Reference-counted worker state owned jointly by ESP32Link and its FreeRTOS
/// task. Guarantees zero use-after-free even if ESP32Link is stopped or
/// destroyed while a blocking socket call is winding down.
struct WorkerContext {
    explicit WorkerContext(fl::shared_ptr<CallbackSet> cbs) FL_NO_EXCEPT
        : callbacks(fl::move(cbs)),
          staNetif(nullptr),
          nvsHandle(0),
          nvsOpen(false),
          manageWifi(false),
          usesTls(true),
          allowLan(true),
          rollbackConfirmed(false),
          pollIntervalMs(12000),
          networkRetryMs(15000),
          sntpRetryMs(30000),
          exitSem(xSemaphoreCreateBinary()),
          stopRequested(false),
          connected(false),
          claimed(false),
          status(static_cast<u8>(fl::net::link::Status::IDLE)) {
        bearer[0] = '\0';
    }

    ~WorkerContext() FL_NO_EXCEPT {
        if (nvsOpen) {
            nvs_close(nvsHandle);
            nvsHandle = 0;
            nvsOpen = false;
        }
        if (exitSem) {
            vSemaphoreDelete(exitSem);
            exitSem = nullptr;
        }
    }

    void setStatus(fl::net::link::Status st) FL_NO_EXCEPT {
        if (stopRequested.load()) {
            return;
        }
        const u8 raw = static_cast<u8>(st);
        if (status.exchange(raw) == raw || !callbacks) {
            return;
        }
        fl::function<void(fl::net::link::Status)> cb;
        {
            fl::lock_guard<fl::mutex> lock{callbacks->mu};
            cb = callbacks->status;
        }
        if (cb && !stopRequested.load()) {
            cb(st);
        }
    }

    void reportError(const char* msg) FL_NO_EXCEPT {
        if (stopRequested.load()) {
            return;
        }
        setStatus(fl::net::link::Status::ERROR);
        if (!callbacks) {
            return;
        }
        fl::function<void(const char*)> cb;
        {
            fl::lock_guard<fl::mutex> lock{callbacks->mu};
            cb = callbacks->error;
        }
        if (cb && !stopRequested.load()) {
            cb(msg);
        }
    }

    void reportProgress(size_t written, size_t total) FL_NO_EXCEPT {
        if (stopRequested.load() || !callbacks) {
            return;
        }
        fl::function<void(size_t, size_t)> cb;
        {
            fl::lock_guard<fl::mutex> lock{callbacks->mu};
            cb = callbacks->progress;
        }
        if (cb && !stopRequested.load()) {
            cb(written, total);
        }
    }

    void invokeBeforeReboot() FL_NO_EXCEPT {
        if (stopRequested.load() || !callbacks) {
            return;
        }
        fl::function<void()> cb;
        {
            fl::lock_guard<fl::mutex> lock{callbacks->mu};
            cb = callbacks->before_reboot;
        }
        if (cb && !stopRequested.load()) {
            cb();
        }
    }

    bool hashRunningPartition(const esp_partition_t* part, u32 len,
                              fl::span<char, fl::net::link::kSha256HexLen + 1> out_hex) FL_NO_EXCEPT {
        fl::vector<u8> block;
        block.resize(kChunkBytes);
        if (block.size() < kChunkBytes) {
            reportError("Out of memory hashing running firmware");
            return false;
        }
        mbedtls_sha256_context ctx;
        mbedtls_sha256_init(&ctx);
        if (sha256Starts(&ctx) != 0) {
            mbedtls_sha256_free(&ctx);
            return false;
        }
        u32 pos = 0;
        while (pos < len) {
            const size_t chunk = (len - pos) < kChunkBytes ? static_cast<size_t>(len - pos)
                                                           : kChunkBytes;
            if (esp_partition_read(part, pos, block.data(), chunk) != ESP_OK ||
                sha256Update(&ctx, block.data(), chunk) != 0) {
                mbedtls_sha256_free(&ctx);
                return false;
            }
            pos += static_cast<u32>(chunk);
        }
        u8 digest[32];
        const int rc = sha256Finish(&ctx, fl::span<u8, 32>(digest));
        mbedtls_sha256_free(&ctx);
        if (rc != 0) {
            return false;
        }
        return fl::net::link::bytesToHex(fl::span<const u8>(digest, sizeof(digest)),
                                         out_hex.data(), out_hex.size()) ==
               fl::net::link::kSha256HexLen;
    }

    bool initNvsAndIdentity() FL_NO_EXCEPT {
        esp_err_t err = nvs_flash_init();
        if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
            FL_WARN("FastLED Link: NVS partition needs recovery; refusing automatic erase");
            reportError("NVS init failed");
            return false;
        }
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            reportError("NVS init failed");
            return false;
        }

        const char* ns = nvsNamespace.empty() ? "fl_link" : nvsNamespace.c_str();
        if (nvs_open(ns, NVS_READWRITE, &nvsHandle) != ESP_OK) {
            reportError("NVS open failed");
            return false;
        }
        nvsOpen = true;

        char boot_hex[fl::net::link::kBootNonceHexLen + 1];
        fillRandomHex32(fl::span<char, fl::net::link::kBootNonceHexLen + 1>(boot_hex));
        state.setBootNonce(boot_hex);

        char key_hex[fl::net::link::kKeyHexLen + 1];
        size_t key_len = sizeof(key_hex);
        if (nvs_get_str(nvsHandle, "key", key_hex, &key_len) != ESP_OK ||
            !fl::net::link::isLowerHex(key_hex, fl::net::link::kKeyHexLen)) {
            fillRandomHex32(fl::span<char, fl::net::link::kKeyHexLen + 1>(key_hex));
            if (nvs_set_str(nvsHandle, "key", key_hex) != ESP_OK ||
                nvs_commit(nvsHandle) != ESP_OK) {
                reportError("Failed to persist device key");
                return false;
            }
        }
        fl::memcpy(bearer, "Bearer ", 7);
        fl::memcpy(bearer + 7, key_hex, fl::net::link::kKeyHexLen + 1);

        char last_id[fl::net::link::kJobIdHexLen + 1];
        size_t id_len = sizeof(last_id);
        u32 app_len = 0;
        const esp_partition_t* running = esp_ota_get_running_partition();
        if (running &&
            nvs_get_str(nvsHandle, "id", last_id, &id_len) == ESP_OK &&
            fl::net::link::isLowerHex(last_id, fl::net::link::kJobIdHexLen) &&
            nvs_get_u32(nvsHandle, "len", &app_len) == ESP_OK &&
            app_len > 0 && app_len <= running->size) {
            char sha_hex[fl::net::link::kSha256HexLen + 1];
            if (hashRunningPartition(running, app_len,
                                     fl::span<char, fl::net::link::kSha256HexLen + 1>(sha_hex))) {
                state.setAppliedJob(last_id, sha_hex);
            }
        }
        return true;
    }

    bool initWifiSta(const char* ssid, const char* wifi_pass,
                     const char* hostname) FL_NO_EXCEPT {
        esp_err_t err = esp_netif_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        staNetif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (!staNetif) {
            staNetif = esp_netif_create_default_wifi_sta();
        }
        if (!staNetif) {
            return false;
        }
        wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
        err = esp_wifi_init(&cfg);
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        wifi_mode_t mode = WIFI_MODE_NULL;
        if (esp_wifi_get_mode(&mode) != ESP_OK || mode == WIFI_MODE_NULL) {
            if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {
                return false;
            }
        } else if (mode == WIFI_MODE_AP) {
            if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) {
                return false;
            }
        }
        if (hostname && hostname[0] != '\0') {
            esp_netif_set_hostname(staNetif, hostname);
        }
        if (ssid && ssid[0] != '\0') {
            wifi_config_t wifi_cfg = {};
            const size_t ssid_len = fl::strlen(ssid);
            const size_t copy_ssid = ssid_len < sizeof(wifi_cfg.sta.ssid)
                                         ? ssid_len
                                         : sizeof(wifi_cfg.sta.ssid);
            fl::memcpy(wifi_cfg.sta.ssid, ssid, copy_ssid);
            if (wifi_pass && wifi_pass[0] != '\0') {
                const size_t pass_len = fl::strlen(wifi_pass);
                const size_t copy_pass = pass_len < sizeof(wifi_cfg.sta.password)
                                             ? pass_len
                                             : sizeof(wifi_cfg.sta.password);
                fl::memcpy(wifi_cfg.sta.password, wifi_pass, copy_pass);
            }
            if (esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg) != ESP_OK) {
                return false;
            }
        }
        err = esp_wifi_start();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        esp_wifi_connect();
        return true;
    }

    bool hasIpAddress() FL_NO_EXCEPT {
        esp_netif_t* netif = staNetif;
        if (!netif) {
            netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
            if (netif) {
                staNetif = netif;
            }
        }
        if (netif) {
            esp_netif_ip_info_t ip = {};
            if (esp_netif_get_ip_info(netif, &ip) == ESP_OK && ip.ip.addr != 0) {
                return true;
            }
        }
        // For externally configured networks (e.g., Ethernet), fall back to the
        // default netif when WIFI_STA_DEF has no IP.
        if (!manageWifi) {
            esp_netif_t* def = esp_netif_get_default_netif();
            if (def && def != netif) {
                esp_netif_ip_info_t ip = {};
                if (esp_netif_get_ip_info(def, &ip) == ESP_OK && ip.ip.addr != 0) {
                    return true;
                }
            }
        }
        return false;
    }

    const char* customCertOrNull() const FL_NO_EXCEPT {
        return rootCertPem.empty() ? nullptr : rootCertPem.c_str();
    }

    void confirmOtaRollbackIfPending() FL_NO_EXCEPT {
        if (rollbackConfirmed) {
            return;
        }
        const esp_partition_t* running = esp_ota_get_running_partition();
        if (!running) {
            rollbackConfirmed = true;
            return;
        }
        esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
        esp_err_t err = esp_ota_get_state_partition(running, &ota_state);
        if (err == ESP_ERR_NOT_SUPPORTED || err == ESP_ERR_NOT_FOUND) {
            rollbackConfirmed = true;
            return;
        }
        if (err != ESP_OK) {
            return;
        }
        if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
            if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
                rollbackConfirmed = true;
            }
        } else {
            rollbackConfirmed = true;
        }
    }

    /// Isolated in a non-inlined frame so poll_url/body/reply stack buffers
    /// unwind completely before applyFirmware() starts a TLS handshake.
    FL_NO_INLINE bool fetchPollJob(fl::net::link::PollJob& out_job) FL_NO_EXCEPT {
        out_job = fl::net::link::PollJob{};
        char poll_url[256];
        if (!joinUrl(poll_url, sizeof(poll_url), baseUrl.c_str(), "poll")) {
            return false;
        }

        char body[256];
        const size_t body_len = fl::net::link::buildPollRequest(
            body, sizeof(body), state.makePollReport());
        if (body_len == 0) {
            return false;
        }

        char reply[512];
        size_t reply_len = 0;
        int http_status = ScopedHttpClient(poll_url, usesTls,
                                           customCertOrNull(), bearer, 8000)
                              .postJson(body, body_len, reply, sizeof(reply), reply_len);

        if (stopRequested.load()) {
            return false;
        }

        if (http_status == 401) {
            claimed.store(false);
            if (fl::net::link::isLowerHex(inviteCode.c_str(), fl::net::link::kKeyHexLen)) {
                setStatus(fl::net::link::Status::CLAIMING);
                char claim_url[256];
                if (joinUrl(claim_url, sizeof(claim_url), baseUrl.c_str(), "claim")) {
                    char claim_body[96];
                    const size_t claim_len = fl::net::link::buildClaimRequest(
                        claim_body, sizeof(claim_body), inviteCode.c_str());
                    if (claim_len > 0) {
                        size_t claim_reply_len = 0;
                        int claim_status =
                            ScopedHttpClient(claim_url, usesTls,
                                             customCertOrNull(), bearer, 8000)
                                .postJson(claim_body, claim_len, reply, sizeof(reply),
                                          claim_reply_len);
                        if (claim_status == 200) {
                            // Single-use invite consumed; clear from RAM.
                            inviteCode.clear();
                        } else if (claim_status == 400 || claim_status == 401) {
                            // Permanently invalid/expired/reused invite code.
                            inviteCode.clear();
                            reportError("Link invite code rejected or expired");
                        }
                    }
                }
            }
            return false;
        }

        if (http_status != 200) {
            return false;
        }

        claimed.store(true);
        confirmOtaRollbackIfPending();
        setStatus(fl::net::link::Status::POLLING);

        if (!fl::net::link::parsePollResponse(reply, reply_len, out_job)) {
            return false;
        }
        return true;
    }

    FL_NO_INLINE bool applyFirmware(const fl::net::link::PollJob& job,
                                    bool use_lan) FL_NO_EXCEPT {
        if (stopRequested.load()) {
            return false;
        }
        const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
        if (!part || job.size == 0 || job.size > part->size) {
            reportError("Firmware does not fit OTA partition");
            return false;
        }

        char download_url[256];
        const char* url = nullptr;
        bool use_tls = false;
        const char* auth = nullptr;
        int timeout_ms = 12000;

        if (use_lan) {
            if (!fl::net::link::isValidLanUrl(job.lan)) {
                return false;
            }
            url = job.lan;
            use_tls = false;
            auth = nullptr;  // Security rule: never send device key to LAN peer!
            timeout_ms = 3000;
        } else {
            if (!joinUrl(download_url, sizeof(download_url), baseUrl.c_str(), "download")) {
                return false;
            }
            url = download_url;
            use_tls = usesTls;
            auth = bearer;
            timeout_ms = 12000;
        }

        setStatus(fl::net::link::Status::DOWNLOADING);
        ScopedHttpClient http{url, use_tls, customCertOrNull(), auth, timeout_ms};
        if (!http.handle()) {
            return false;
        }
        if (!use_lan) {
            esp_http_client_set_header(http.handle(), "x-link-job", job.id);
        }
        if (esp_http_client_open(http.handle(), 0) != ESP_OK) {
            return false;
        }
        i64 content_len = esp_http_client_fetch_headers(http.handle());
        const bool is_chunked = esp_http_client_is_chunked_response(http.handle());
        if (content_len < 0 ||
            (!is_chunked && content_len != static_cast<i64>(job.size)) ||
            esp_http_client_get_status_code(http.handle()) != 200) {
            return false;
        }

        fl::vector<char> block;
        block.resize(kChunkBytes);
        if (block.size() < kChunkBytes) {
            reportError("Out of memory allocating OTA buffer");
            return false;
        }

        mbedtls_sha256_context hash_ctx;
        mbedtls_sha256_init(&hash_ctx);
        if (sha256Starts(&hash_ctx) != 0) {
            mbedtls_sha256_free(&hash_ctx);
            return false;
        }

        esp_ota_handle_t slot = 0;
        bool ota_started = false;
        u32 remaining = job.size;
        u32 written_total = 0;
        bool ok = true;

        while (remaining > 0 && !stopRequested.load()) {
            const i32 to_read = static_cast<i32>(remaining < kChunkBytes ? remaining : kChunkBytes);
            int got = esp_http_client_read(http.handle(), block.data(), to_read);
            if (got <= 0 || got > to_read) {
                ok = false;
                break;
            }
            if (!ota_started) {
                if (static_cast<u8>(block[0]) != kEsp32ImageMagic) {
                    reportError("Invalid ESP32 firmware magic byte");
                    ok = false;
                    break;
                }
#ifdef OTA_WITH_SEQUENTIAL_WRITES
                const size_t ota_begin_size = OTA_WITH_SEQUENTIAL_WRITES;
#else
                const size_t ota_begin_size = job.size;
#endif
                if (esp_ota_begin(part, ota_begin_size, &slot) != ESP_OK) {
                    reportError("esp_ota_begin failed");
                    ok = false;
                    break;
                }
                ota_started = true;
            }
            if (esp_ota_write(slot, block.data(), static_cast<size_t>(got)) != ESP_OK ||
                sha256Update(&hash_ctx, block.data(), static_cast<size_t>(got)) != 0) {
                ok = false;
                break;
            }
            remaining -= static_cast<u32>(got);
            written_total += static_cast<u32>(got);
            reportProgress(written_total, job.size);
        }

        // For chunked streams, reject oversized payloads carrying trailing bytes.
        if (ok && remaining == 0 && is_chunked) {
            char extra = 0;
            int trailing = esp_http_client_read(http.handle(), &extra, 1);
            if (trailing > 0 || !esp_http_client_is_complete_data_received(http.handle())) {
                ok = false;
            }
        }

        u8 digest[32];
        const bool hash_ok = (sha256Finish(&hash_ctx, fl::span<u8, 32>(digest)) == 0);
        mbedtls_sha256_free(&hash_ctx);

        if (!ok || !ota_started || !hash_ok || remaining != 0 || stopRequested.load()) {
            if (ota_started) {
                esp_ota_abort(slot);
            }
            return false;
        }

        setStatus(fl::net::link::Status::VERIFYING);
        char actual_hex[fl::net::link::kSha256HexLen + 1];
        fl::net::link::bytesToHex(fl::span<const u8>(digest, sizeof(digest)),
                                  actual_hex, sizeof(actual_hex));
        if (fl::strcmp(actual_hex, job.sha) != 0) {
            esp_ota_abort(slot);
            reportError("Firmware SHA-256 mismatch");
            return false;
        }

        if (esp_ota_end(slot) != ESP_OK) {
            reportError("esp_ota_end failed");
            return false;
        }

        if (nvs_set_str(nvsHandle, "id", job.id) != ESP_OK ||
            nvs_set_u32(nvsHandle, "len", job.size) != ESP_OK ||
            nvs_commit(nvsHandle) != ESP_OK) {
            reportError("Failed to record job state in NVS");
            return false;
        }

        if (esp_ota_set_boot_partition(part) != ESP_OK) {
            reportError("Failed to set OTA boot partition");
            return false;
        }

        setStatus(fl::net::link::Status::REBOOTING);
        invokeBeforeReboot();
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_restart();
        return true;
    }

    void pollBrokerOnce() FL_NO_EXCEPT {
        fl::net::link::PollJob job;
        if (!fetchPollJob(job)) {
            return;
        }
        if (!job.has_job) {
            state.markIdle();
            return;
        }

        const fl::net::link::JobAction action = state.evaluateJob(job, allowLan);
        if (action == fl::net::link::JobAction::APPLY_LAN) {
            if (!applyFirmware(job, true)) {
                state.markLanFailed(job.id);
            }
        } else if (action == fl::net::link::JobAction::APPLY_RELAY) {
            applyFirmware(job, false);
        }
    }

    void workerLoop() FL_NO_EXCEPT {
        bool sntp_started = false;
        bool wifi_retried_once = false;
        u64 last_wifi_retry_ms = nowMs();
        u64 last_sntp_retry_ms = 0;
        u64 last_poll_ms = 0;

        while (!stopRequested.load()) {
            const u64 now = nowMs();

            if (!hasIpAddress()) {
                connected.store(false);
                setStatus(fl::net::link::Status::WAITING_NETWORK);
                const u32 retry_wait = wifi_retried_once ? networkRetryMs : kInitialWifiRetryMs;
                if (manageWifi && (now - last_wifi_retry_ms) >= retry_wait) {
                    last_wifi_retry_ms = now;
                    wifi_retried_once = true;
                    esp_wifi_connect();
                }
                vTaskDelay(pdMS_TO_TICKS(250));
                continue;
            }

            connected.store(true);
            wifi_retried_once = false;

            if (usesTls && ::time(nullptr) < kMinValidEpoch) {
                setStatus(fl::net::link::Status::SYNCING_TIME);
                if (!sntp_started || (now - last_sntp_retry_ms) >= sntpRetryMs) {
                    startSntp();
                    sntp_started = true;
                    last_sntp_retry_ms = now;
                }
                vTaskDelay(pdMS_TO_TICKS(250));
                continue;
            }

            const u32 interval = state.relayFallback()
                                     ? (pollIntervalMs < 1500 ? pollIntervalMs : 1500)
                                     : pollIntervalMs;
            if (last_poll_ms == 0 || (now - last_poll_ms) >= interval) {
                last_poll_ms = now;
                pollBrokerOnce();
            }

            vTaskDelay(pdMS_TO_TICKS(250));
        }
    }

    static void workerTaskEntry(void* arg) FL_NO_EXCEPT {
        WorkerContext* raw = static_cast<WorkerContext*>(arg);
        // Adopt the worker's ownership reference and clear the bootstrap slot
        // immediately so no reference cycle exists.
        fl::shared_ptr<WorkerContext> self = fl::move(raw->selfKeepAlive);
        if (self) {
            self->workerLoop();
            if (self->exitSem) {
                xSemaphoreGive(self->exitSem);
            }
            // Drop the worker's shared_ptr BEFORE vTaskDelete(nullptr) since
            // FreeRTOS does not unwind stack locals on self-deletion.
            self.reset();
        }
        vTaskDelete(nullptr);
    }

    // Bootstrap keep-alive slot: populated on caller thread before xTaskCreate,
    // immediately moved into stack-local `self` inside workerTaskEntry.
    fl::shared_ptr<WorkerContext> selfKeepAlive;
    fl::shared_ptr<CallbackSet> callbacks;

    esp_netif_t* staNetif;
    nvs_handle_t nvsHandle;
    bool nvsOpen;
    bool manageWifi;
    bool usesTls;
    bool allowLan;
    bool rollbackConfirmed;
    u32 pollIntervalMs;
    u32 networkRetryMs;
    u32 sntpRetryMs;

    fl::string baseUrl;
    fl::string inviteCode;
    fl::string rootCertPem;
    fl::string nvsNamespace;
    char bearer[7 + fl::net::link::kKeyHexLen + 1];

    fl::net::link::LinkState state;
    SemaphoreHandle_t exitSem;

    fl::atomic<bool> stopRequested;
    fl::atomic<bool> connected;
    fl::atomic<bool> claimed;
    fl::atomic<u8> status;
};

}  // namespace

class ESP32Link : public ILink {
public:
    ESP32Link() FL_NO_EXCEPT : mCallbacks(fl::make_shared<CallbackSet>()) {}

    ~ESP32Link() FL_NO_EXCEPT override {
        stop();
    }

    bool begin(const fl::net::link::Options& options) FL_NO_EXCEPT override {
        return startInternal(false, nullptr, nullptr, options);
    }

    bool beginWiFi(const char* ssid, const char* wifi_pass,
                   const fl::net::link::Options& options) FL_NO_EXCEPT override {
        return startInternal(true, ssid, wifi_pass, options);
    }

    void stop() FL_NO_EXCEPT override {
        fl::shared_ptr<WorkerContext> worker = fl::move(mActiveWorker);
        if (!worker) {
            return;
        }
        worker->stopRequested.store(true);
        if (worker->exitSem) {
            xSemaphoreTake(worker->exitSem, pdMS_TO_TICKS(kStopJoinTimeoutMs));
        }
        const u8 idle = static_cast<u8>(fl::net::link::Status::IDLE);
        if (worker->status.exchange(idle) != idle && mCallbacks) {
            fl::function<void(fl::net::link::Status)> cb;
            {
                fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
                cb = mCallbacks->status;
            }
            if (cb) {
                cb(fl::net::link::Status::IDLE);
            }
        }
    }

    void poll() FL_NO_EXCEPT override {
        // Network polling and OTA transfer run in the background worker task
        // so LED animations in loop() never stall.
    }

    void onProgress(fl::function<void(size_t, size_t)> callback) FL_NO_EXCEPT override {
        fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
        mCallbacks->progress = fl::move(callback);
    }

    void onError(fl::function<void(const char*)> callback) FL_NO_EXCEPT override {
        fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
        mCallbacks->error = fl::move(callback);
    }

    void onStatus(fl::function<void(fl::net::link::Status)> callback) FL_NO_EXCEPT override {
        fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
        mCallbacks->status = fl::move(callback);
    }

    void onBeforeReboot(fl::function<void()> callback) FL_NO_EXCEPT override {
        fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
        mCallbacks->before_reboot = fl::move(callback);
    }

    bool isConnected() const FL_NO_EXCEPT override {
        return mActiveWorker ? mActiveWorker->connected.load() : false;
    }

    bool isClaimed() const FL_NO_EXCEPT override {
        return mActiveWorker ? mActiveWorker->claimed.load() : false;
    }

    fl::net::link::Status status() const FL_NO_EXCEPT override {
        return mActiveWorker
                   ? static_cast<fl::net::link::Status>(mActiveWorker->status.load())
                   : fl::net::link::Status::IDLE;
    }

private:
    bool startInternal(bool manage_wifi, const char* ssid, const char* wifi_pass,
                       const fl::net::link::Options& options) FL_NO_EXCEPT {
        stop();

        fl::shared_ptr<WorkerContext> ctx = fl::make_shared<WorkerContext>(mCallbacks);
        if (!ctx || !ctx->exitSem) {
            return false;
        }

        const char* base = options.base_url ? options.base_url : "https://fastled.dev/api/link/";
        if (!fl::net::link::isValidBaseUrl(base, options.allow_insecure_http)) {
            ctx->reportError("Invalid FastLED Link base URL");
            return false;
        }

        ctx->manageWifi = manage_wifi;
        ctx->baseUrl = base;
        ctx->usesTls = (fl::strncmp(base, "https://", 8u) == 0);
        ctx->inviteCode = options.invite_code ? options.invite_code : "";
        ctx->rootCertPem = options.root_cert_pem ? options.root_cert_pem : "";
        ctx->nvsNamespace = options.nvs_namespace ? options.nvs_namespace : "fl_link";
        ctx->allowLan = options.allow_lan;
        ctx->pollIntervalMs = options.poll_interval_ms >= 1000 ? options.poll_interval_ms : 1000;
        ctx->networkRetryMs = options.network_retry_ms >= 2000 ? options.network_retry_ms : 2000;
        ctx->sntpRetryMs = options.sntp_retry_ms >= 5000 ? options.sntp_retry_ms : 5000;

        // Initialize NVS BEFORE esp_wifi_init() so pure ESP-IDF builds with
        // CONFIG_ESP_WIFI_NVS_ENABLED=y succeed on first boot.
        if (!ctx->initNvsAndIdentity()) {
            return false;
        }

        if (manage_wifi) {
            if (!ctx->initWifiSta(ssid, wifi_pass, options.hostname)) {
                ctx->reportError("Wi-Fi initialization failed");
                return false;
            }
        } else {
            ctx->staNetif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        }

        ctx->setStatus(fl::net::link::Status::WAITING_NETWORK);
        ctx->selfKeepAlive = ctx;

        BaseType_t ok = xTaskCreate(
            WorkerContext::workerTaskEntry,
            "fl_link",
            kWorkerStackBytes,
            ctx.get(),
            kWorkerPriority,
            nullptr);
        if (ok != pdPASS) {
            ctx->selfKeepAlive.reset();
            ctx->reportError("Failed to start Link worker task");
            return false;
        }

        mActiveWorker = fl::move(ctx);
        return true;
    }

    fl::shared_ptr<CallbackSet> mCallbacks;
    fl::shared_ptr<WorkerContext> mActiveWorker;
};

fl::shared_ptr<ILink> platform_create_link() FL_NO_EXCEPT {
    return fl::make_shared<ESP32Link>();
}

fl::shared_ptr<ILink> ILink::create() FL_NO_EXCEPT {
    return platform_create_link();
}

}  // namespace platforms
}  // namespace fl

#endif  // FL_LINK_HAS_PLATFORM_IMPL
