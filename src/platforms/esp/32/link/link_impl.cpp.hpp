// IWYU pragma: private

/// @file platforms/esp/32/link/link_impl.cpp.hpp
/// @brief Pure ESP-IDF FastLED Link implementation (zero Arduino/cJSON/sprintf/crt_bundle bloat).

#include "platforms/esp/32/ota_slot_lock.h"
#include "platforms/esp/32/sntp_lock.h"
#include "platforms/esp/32/wifi_sta_lock.h"
#include "platforms/link.h"

#ifdef FL_LINK_HAS_PLATFORM_IMPL

// Pure ESP-IDF headers (never include Arduino.h in src/platforms/esp/)
// IWYU pragma: begin_keep
#if FL_HAS_INCLUDE("bootloader_random.h")
#include <bootloader_random.h>
#endif
#include <esp_attr.h>
#include <esp_event.h>
#include <esp_heap_caps.h>
#include <esp_http_client.h>
#include <esp_idf_version.h>
#include <esp_netif.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#if FL_HAS_INCLUDE("esp_random.h")
#include <esp_random.h>
#endif
#include <esp_sntp.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <fcntl.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <lwip/sockets.h>
#include <mbedtls/sha256.h>
#include <mbedtls/version.h>
#if (defined(CONFIG_IDF_TARGET_ESP32C3) || defined(CONFIG_IDF_TARGET_ESP32C6) || \
     defined(CONFIG_IDF_TARGET_ESP32S3)) && FL_HAS_INCLUDE(<miniz.h>)
#include <miniz.h>
#define FL_LINK_HAS_ROM_TINFL
#endif
#include <nvs.h>
#include <nvs_flash.h>
#include <sys/time.h>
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
#include "fl/stl/vector.h"
#include "fl/system/engine_events.h"
#include "platforms/esp/32/link/root_certs.h"
#include "platforms/esp/32/net/netif_ip.h"

namespace fl {
namespace platforms {

namespace {

constexpr const char* kDefaultBaseUrl = "https://fastled.dev/api/link/";
constexpr time_t kMinValidEpoch = 1700000000;  // 2023-11-14 UTC
constexpr size_t kChunkBytes = 4096;  // Minimum OTA fallback chunk
constexpr size_t kBootHashChunkBytes = 16384;  // 4x fewer SPI reads hashing running slot
constexpr size_t kMaxHttpRxBufBytes = 32768;  // TCP RX buffer matching 32 KB LAN OTA chunks
constexpr u32 kPreEraseBlockBytes = 65536u;  // 64 KB hardware SPI flash block erase
constexpr u32 kDefaultPreEraseBytes = 1572864u;  // 1.5 MiB default pre-erase window
constexpr u32 kMinLanWakeGapMs = 2000;  // Rate-limit UDP wake nudges to protect broker
constexpr u32 kWorkerStackBytes = 12288;
constexpr UBaseType_t kWorkerPriority = 1;
constexpr u8 kEsp32ImageMagic = 0xE9u;
constexpr u32 kInitialWifiRetryMs = 2000;
constexpr u32 kStopJoinTimeoutMs = 3000;

/// Soft-reboot wall-clock carry-over stored in uninitialized RTC slow RAM (FastLED#5900).
RTC_NOINIT_ATTR static fl::net::link::RtcClockCarryover sRtcClockCarryover;

inline bool restoreRtcClockOnSoftReset() FL_NO_EXCEPT {
    const fl::net::link::RtcClockCarryover snapshot = sRtcClockCarryover;
    // Always clear immediately so crash loops or later resets never reuse stale time.
    sRtcClockCarryover.magic = 0;
    sRtcClockCarryover.epoch_sec = 0;
    sRtcClockCarryover.crc32 = 0;
    const esp_reset_reason_t reason = esp_reset_reason();
    const time_t cur_time = ::time(nullptr);
    if (reason != ESP_RST_SW) {
        return false;
    }
    if (cur_time >= kMinValidEpoch) {
        FL_WARN("[Link] Soft-reboot RTC clock already valid ("
                << static_cast<u32>(cur_time)
                << "); enabling background SNTP");
        return true;
    }
    i64 restored_epoch = 0;
    if (!fl::net::link::decodeRtcClockCarryover(snapshot, restored_epoch)) {
        return false;
    }
    struct timeval tv = {};
    tv.tv_sec = static_cast<time_t>(restored_epoch);
    tv.tv_usec = 0;
    if (settimeofday(&tv, nullptr) != 0) {
        return false;
    }
    FL_WARN("[Link] Restored soft-reboot RTC clock ("
            << static_cast<u32>(restored_epoch)
            << "); skipping blocking SNTP wait");
    return true;
}

inline void saveRtcClockForSoftReset() FL_NO_EXCEPT {
    const i64 now_epoch = static_cast<i64>(::time(nullptr));
    if (!fl::net::link::encodeRtcClockCarryover(now_epoch, sRtcClockCarryover)) {
        sRtcClockCarryover.magic = 0;
        sRtcClockCarryover.epoch_sec = 0;
        sRtcClockCarryover.crc32 = 0;
    }
}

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

inline bool hashStringSha256(
    const char* s,
    fl::span<char, fl::net::link::kSha256HexLen + 1> out_hex) FL_NO_EXCEPT {
    if (!s) {
        return false;
    }
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    if (sha256Starts(&ctx) != 0 ||
        sha256Update(&ctx, s, fl::strlen(s)) != 0) {
        mbedtls_sha256_free(&ctx);
        return false;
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

inline bool computeHmacSha256Hex(
    const char* key, size_t key_len, const char* msg, size_t msg_len,
    fl::span<char, fl::net::link::kSha256HexLen + 1> out_hex) FL_NO_EXCEPT {
    if (!key || !msg) {
        return false;
    }
    u8 k_block[64] = {};
    if (key_len > sizeof(k_block)) {
        mbedtls_sha256_context kctx;
        mbedtls_sha256_init(&kctx);
        const bool ok = (sha256Starts(&kctx) == 0 &&
                         sha256Update(&kctx, key, key_len) == 0 &&
                         sha256Finish(&kctx, fl::span<u8, 32>(k_block, 32u)) == 0);
        mbedtls_sha256_free(&kctx);
        if (!ok) {
            return false;
        }
    } else if (key_len > 0) {
        fl::memcpy(k_block, key, key_len);
    }

    u8 ipad[64];
    u8 opad[64];
    for (size_t i = 0; i < sizeof(k_block); ++i) {
        ipad[i] = static_cast<u8>(k_block[i] ^ 0x36u);
        opad[i] = static_cast<u8>(k_block[i] ^ 0x5cu);
    }

    u8 inner[32];
    u8 outer[32];
    bool ok = false;
    mbedtls_sha256_context ctx;
    mbedtls_sha256_init(&ctx);
    if (sha256Starts(&ctx) == 0 &&
        sha256Update(&ctx, ipad, sizeof(ipad)) == 0 &&
        sha256Update(&ctx, msg, msg_len) == 0 &&
        sha256Finish(&ctx, fl::span<u8, 32>(inner)) == 0 &&
        sha256Starts(&ctx) == 0 &&
        sha256Update(&ctx, opad, sizeof(opad)) == 0 &&
        sha256Update(&ctx, inner, sizeof(inner)) == 0 &&
        sha256Finish(&ctx, fl::span<u8, 32>(outer)) == 0) {
        ok = (fl::net::link::bytesToHex(fl::span<const u8>(outer, sizeof(outer)),
                                        out_hex.data(), out_hex.size()) ==
              fl::net::link::kSha256HexLen);
    }
    mbedtls_sha256_free(&ctx);

    volatile u8* vp = k_block;
    for (size_t i = 0; i < sizeof(k_block); ++i) vp[i] = 0;
    vp = ipad;
    for (size_t i = 0; i < sizeof(ipad); ++i) vp[i] = 0;
    vp = opad;
    for (size_t i = 0; i < sizeof(opad); ++i) vp[i] = 0;
    vp = inner;
    for (size_t i = 0; i < sizeof(inner); ++i) vp[i] = 0;
    return ok;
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

inline bool copyCString(fl::vector<char>& dst, const char* src) FL_NO_EXCEPT {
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

inline const char* cStrOrEmpty(const fl::vector<char>& buf) FL_NO_EXCEPT {
    return buf.empty() ? "" : buf.data();
}

/// Thread-safe callback holder shared between ESP32Link and its worker context.
struct CallbackSet {
    fl::mutex mu;
    fl::function<void(size_t, size_t)> progress;
    fl::function<void(const char*)> error;
    fl::function<void(fl::net::link::Status)> status;
    fl::function<void()> before_reboot;
};

// Coordinates SPI flash writes (esp_ota_begin/write/end, nvs_commit) with
// FastLED.show() so flash cache lockouts NEVER fire mid-frame while RMT/PARLIO/SPI
// is actively shifting pixels onto the LED strip.
//
// Registered on the main render thread at priority -100 so ChannelManager::onBeginFrame()
// (priority 0) ALWAYS drains all async LED buses to 100% READY first.
// Fast path when no flash write is pending: 1 relaxed/acquire atomic load (~2 instructions).
class LedIdleFlashGate : public fl::EngineEvents::Listener {
  public:
    LedIdleFlashGate() FL_NO_EXCEPT
        : mLedsIdleSem(xSemaphoreCreateBinary()),
          mFlashDoneSem(xSemaphoreCreateBinary()) {}

    ~LedIdleFlashGate() FL_NO_EXCEPT override {
        detachListener();
        if (mLedsIdleSem) {
            vSemaphoreDelete(mLedsIdleSem);
            mLedsIdleSem = nullptr;
        }
        if (mFlashDoneSem) {
            vSemaphoreDelete(mFlashDoneSem);
            mFlashDoneSem = nullptr;
        }
    }

    // Must be called from the main render thread (setup/loop).
    void attachListener() FL_NO_EXCEPT {
        if (!mAttached) {
            fl::EngineEvents::addListener(this, -100);
            mAttached = true;
        }
    }

    // Must be called from the main render thread after worker shutdown.
    void detachListener() FL_NO_EXCEPT {
        if (mAttached) {
            fl::EngineEvents::removeListener(this);
            mAttached = false;
        }
        bool wake_led = false;
        {
            fl::lock_guard<fl::mutex> lock{mMu};
            mHasRequest.store(false, fl::memory_order_release);
            if (mState == GateState::PARKED) {
                mState = GateState::IDLE;
                wake_led = true;
            } else {
                mState = GateState::IDLE;
            }
        }
        if (wake_led && mFlashDoneSem) {
            xSemaphoreGive(mFlashDoneSem);
        }
    }

    // Runs on the render thread inside CFastLED::show() AFTER ChannelManager drained LEDs.
    void onBeginFrame() FL_NO_EXCEPT override {
        if (!mHasRequest.load(fl::memory_order_acquire)) {
            return;
        }
        if (!mLedsIdleSem || !mFlashDoneSem) {
            return;
        }
        {
            fl::lock_guard<fl::mutex> lock{mMu};
            if (mState != GateState::REQUESTED) {
                return;
            }
            mState = GateState::PARKED;
        }
        xSemaphoreGive(mLedsIdleSem);
        xSemaphoreTake(mFlashDoneSem, pdMS_TO_TICKS(kMaxFlashHoldMs));
        {
            fl::lock_guard<fl::mutex> lock{mMu};
            if (mState == GateState::PARKED) {
                mState = GateState::IDLE;
            }
        }
    }

    // Called from the OTA worker task before any SPI flash erase/write.
    // Returns true if synchronized with an active FastLED.show() loop, or false
    // if no animation is running (times out cleanly after 80 ms so headless OTA
    // proceeds at full speed).
    bool enter() FL_NO_EXCEPT {
        if (!mLedsIdleSem || !mFlashDoneSem) {
            return false;
        }
        {
            fl::lock_guard<fl::mutex> lock{mMu};
            xSemaphoreTake(mLedsIdleSem, 0);
            xSemaphoreTake(mFlashDoneSem, 0);
            mState = GateState::REQUESTED;
            mHasRequest.store(true, fl::memory_order_release);
        }
        if (xSemaphoreTake(mLedsIdleSem, pdMS_TO_TICKS(kWaitForFrameMs)) == pdTRUE) {
            return true;
        }
        bool late_parked = false;
        {
            fl::lock_guard<fl::mutex> lock{mMu};
            mHasRequest.store(false, fl::memory_order_release);
            if (mState == GateState::REQUESTED) {
                mState = GateState::IDLE;
                return false;
            }
            late_parked = (mState == GateState::PARKED);
        }
        if (late_parked) {
            xSemaphoreTake(mLedsIdleSem, pdMS_TO_TICKS(50));
            return true;
        }
        return false;
    }

    void leave(bool synced) FL_NO_EXCEPT {
        {
            fl::lock_guard<fl::mutex> lock{mMu};
            mHasRequest.store(false, fl::memory_order_release);
            if (synced) {
                mState = GateState::IDLE;
            }
        }
        if (synced && mFlashDoneSem) {
            xSemaphoreGive(mFlashDoneSem);
        }
    }

  private:
    enum class GateState : u8 { IDLE = 0, REQUESTED = 1, PARKED = 2 };
    static constexpr u32 kWaitForFrameMs = 80;
    static constexpr u32 kMaxFlashHoldMs = 12000;

    fl::mutex mMu;
    fl::atomic<bool> mHasRequest{false};
    GateState mState = GateState::IDLE;
    bool mAttached = false;
    SemaphoreHandle_t mLedsIdleSem = nullptr;
    SemaphoreHandle_t mFlashDoneSem = nullptr;
};

class ScopedFlashGate {
  public:
    explicit ScopedFlashGate(LedIdleFlashGate* gate, bool acquire_now = true) FL_NO_EXCEPT
        : mGate(gate), mHeld(false), mSynced(false) {
        if (acquire_now) {
            acquire();
        }
    }

    ~ScopedFlashGate() FL_NO_EXCEPT { release(); }

    void acquire() FL_NO_EXCEPT {
        if (mGate && !mHeld) {
            mSynced = mGate->enter();
            mHeld = true;
        }
    }

    void release() FL_NO_EXCEPT {
        if (mGate && mHeld) {
            mGate->leave(mSynced);
            mHeld = false;
            mSynced = false;
        }
    }

    bool isHeld() const FL_NO_EXCEPT { return mHeld; }
    bool wasSynced() const FL_NO_EXCEPT { return mSynced; }

    ScopedFlashGate(const ScopedFlashGate&) = delete;
    ScopedFlashGate& operator=(const ScopedFlashGate&) = delete;

  private:
    LedIdleFlashGate* mGate;
    bool mHeld;
    bool mSynced;
};

struct HttpResponseMeta {
    bool is_deflate = false;
};

inline bool asciiEqualsIgnoreCase(const char* a, const char* b) FL_NO_EXCEPT {
    if (!a || !b) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        char ca = *a++;
        char cb = *b++;
        if (ca >= 'A' && ca <= 'Z') ca = static_cast<char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z') cb = static_cast<char>(cb - 'A' + 'a');
        if (ca != cb) {
            return false;
        }
    }
    return *a == '\0' && *b == '\0';
}

inline esp_err_t httpResponseHeaderHandler(esp_http_client_event_t* evt) FL_NO_EXCEPT {
    if (evt && evt->event_id == HTTP_EVENT_ON_HEADER && evt->user_data &&
        evt->header_key && evt->header_value) {
        if (asciiEqualsIgnoreCase(evt->header_key, "Content-Encoding") &&
            asciiEqualsIgnoreCase(evt->header_value, "deflate")) {
            HttpResponseMeta* meta = static_cast<HttpResponseMeta*>(evt->user_data);
            meta->is_deflate = true;
        }
    }
    return ESP_OK;
}

class ScopedHttpClient {
public:
    ScopedHttpClient(const char* url, bool use_tls, const char* root_cert_pem,
                     const char* bearer_header, int timeout_ms,
                     int rx_buffer_size = 0,
                     HttpResponseMeta* response_meta = nullptr) FL_NO_EXCEPT
        : mHandle(nullptr) {
        esp_http_client_config_t cfg = {};
        cfg.url = url;
        cfg.timeout_ms = timeout_ms;
        cfg.disable_auto_redirect = true;
        if (rx_buffer_size > 0) {
            cfg.buffer_size = rx_buffer_size;
        }
        if (response_meta) {
            cfg.event_handler = httpResponseHeaderHandler;
            cfg.user_data = response_meta;
        }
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

/// Persistent HTTP/1.1 Keep-Alive client for steady-state /poll requests so
/// wake-triggered polls reuse the existing TLS 1.3 connection (~40 ms vs ~1.1 s).
/// Always reset() before applyFirmware() to keep full heap headroom for OTA.
class PersistentPollClient {
public:
    PersistentPollClient() FL_NO_EXCEPT : mHandle(nullptr) {}

    ~PersistentPollClient() FL_NO_EXCEPT { reset(); }

    PersistentPollClient(const PersistentPollClient&) = delete;
    PersistentPollClient& operator=(const PersistentPollClient&) = delete;

    void reset() FL_NO_EXCEPT {
        if (mHandle) {
            esp_http_client_cleanup(mHandle);
            mHandle = nullptr;
        }
    }

    int postJson(const char* url, bool use_tls, const char* root_cert_pem,
                 const char* bearer_header, int timeout_ms,
                 const char* body, size_t body_len,
                 char* reply, size_t reply_cap,
                 size_t& out_reply_len,
                 const fl::atomic<bool>& stop_requested) FL_NO_EXCEPT {
        out_reply_len = 0;
        if (!url || !body || !reply || reply_cap == 0) {
            return -1;
        }
        const bool was_reused = (mHandle != nullptr);
        int status = attemptPost(url, use_tls, root_cert_pem, bearer_header,
                                 timeout_ms, body, body_len, reply, reply_cap,
                                 out_reply_len);
        if (status <= 0 && was_reused && !stop_requested.load()) {
            // Server closed idle keep-alive socket; reconnect once cleanly.
            reset();
            status = attemptPost(url, use_tls, root_cert_pem, bearer_header,
                                 timeout_ms, body, body_len, reply, reply_cap,
                                 out_reply_len);
        }
        if (status != 200) {
            // Never leave an un-drained error body or broken stream on the handle.
            reset();
        }
        return status;
    }

private:
    int attemptPost(const char* url, bool use_tls, const char* root_cert_pem,
                    const char* bearer_header, int timeout_ms,
                    const char* body, size_t body_len,
                    char* reply, size_t reply_cap,
                    size_t& out_reply_len) FL_NO_EXCEPT {
        out_reply_len = 0;
        reply[0] = '\0';
        if (!mHandle) {
            esp_http_client_config_t cfg = {};
            cfg.url = url;
            cfg.timeout_ms = timeout_ms;
            cfg.disable_auto_redirect = true;
            cfg.keep_alive_enable = true;
            cfg.keep_alive_idle = 30;
            cfg.keep_alive_interval = 5;
            cfg.keep_alive_count = 3;
            if (use_tls) {
                cfg.cert_pem = root_cert_pem ? root_cert_pem
                                             : link_detail::defaultRootCertPem();
            }
            mHandle = esp_http_client_init(&cfg);
            if (!mHandle) {
                return -1;
            }
            if (bearer_header && bearer_header[0] != '\0') {
                esp_http_client_set_header(mHandle, "Authorization", bearer_header);
            }
        }
        esp_http_client_set_method(mHandle, HTTP_METHOD_POST);
        esp_http_client_set_header(mHandle, "Content-Type", "application/json");
        esp_http_client_set_header(mHandle, "Connection", "keep-alive");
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

    esp_http_client_handle_t mHandle;
};

/// Reference-counted worker state owned jointly by ESP32Link and its FreeRTOS
/// task. Guarantees zero use-after-free even if ESP32Link is stopped or
/// destroyed while a blocking socket call is winding down.
/// Temporarily raises the current FreeRTOS task's priority by 1 during active
/// OTA download/flash so single-core ESP32s (C3/C6/S2) do not starve TCP/HTTP
/// reads behind a busy priority-1 render loop, while staying well below lwIP
/// (18) and Wi-Fi (23) system tasks. Always restores original priority on exit.
class ScopedTaskPriorityBoost {
  public:
    ScopedTaskPriorityBoost() FL_NO_EXCEPT
        : mOriginalPriority(uxTaskPriorityGet(nullptr)),
          mBoosted(false) {
        constexpr UBaseType_t kMaxBoostPriority = 3;
        if (mOriginalPriority < kMaxBoostPriority) {
            vTaskPrioritySet(nullptr, mOriginalPriority + 1);
            mBoosted = true;
        }
    }

    ~ScopedTaskPriorityBoost() FL_NO_EXCEPT {
        if (mBoosted) {
            vTaskPrioritySet(nullptr, mOriginalPriority);
        }
    }

    ScopedTaskPriorityBoost(const ScopedTaskPriorityBoost&) = delete;
    ScopedTaskPriorityBoost& operator=(const ScopedTaskPriorityBoost&) = delete;

  private:
    UBaseType_t mOriginalPriority;
    bool mBoosted;
};

/// Temporarily disables Wi-Fi modem power-save during active OTA transfer so
/// DTIM beacon sleep never stalls TCP ACKs (restores previous mode on exit).
class ScopedWifiNoSleep {
  public:
    ScopedWifiNoSleep() FL_NO_EXCEPT : mPrev(WIFI_PS_NONE), mChanged(false) {
        if (esp_wifi_get_ps(&mPrev) == ESP_OK && mPrev != WIFI_PS_NONE) {
            if (esp_wifi_set_ps(WIFI_PS_NONE) == ESP_OK) {
                mChanged = true;
            }
        }
    }

    ~ScopedWifiNoSleep() FL_NO_EXCEPT {
        if (mChanged) {
            (void)esp_wifi_set_ps(mPrev);
        }
    }

    ScopedWifiNoSleep(const ScopedWifiNoSleep&) = delete;
    ScopedWifiNoSleep& operator=(const ScopedWifiNoSleep&) = delete;

  private:
    wifi_ps_type_t mPrev;
    bool mChanged;
};

struct WorkerContext {
    explicit WorkerContext(fl::shared_ptr<CallbackSet> cbs) FL_NO_EXCEPT
        : mCallbacks(fl::move(cbs)),
          mNvsHandle(0),
          mNvsOpen(false),
          mManageWifi(false),
          mUsesTls(true),
          mAllowLan(true),
          mEnableLanWake(true),
          mHasCustomRootCert(false),
          mRollbackConfirmed(false),
          mPendingPromotion(false),
          mPendingHashUnresolved(false),
          mCommitting(false),
          mDeferredStop(false),
          mPendingJobLen(0),
          mPollIntervalMs(12000),
          mNetworkRetryMs(15000),
          mSntpRetryMs(30000),
          mOtaYieldMs(8),
          mWakeSock(-1),
          mPreErasedPart(nullptr),
          mPreErasedBytes(0),
          mPreEraseGeneration(0),
          mPreEraseDoneThisBoot(false),
          mNeedBgSntp(false),
          mExitSem(xSemaphoreCreateBinary()),
          mTaskHandle(nullptr),
          mTaskStarted(false),
          mStopRequested(false),
          mConnected(false),
          mClaimed(false),
          mStatus(static_cast<u8>(fl::net::link::Status::IDLE)) {
        mBearer[0] = '\0';
        mPendingJobId[0] = '\0';
        mPendingJobSha[0] = '\0';
    }

    ~WorkerContext() FL_NO_EXCEPT {
        mPollClient.reset();
        closeLanWakeSocket();
        if (mNvsOpen) {
            nvs_close(mNvsHandle);
            mNvsHandle = 0;
            mNvsOpen = false;
        }
        if (mExitSem) {
            vSemaphoreDelete(mExitSem);
            mExitSem = nullptr;
        }
    }

    void setStatus(fl::net::link::Status st) FL_NO_EXCEPT {
        if (mStopRequested.load()) {
            return;
        }
        const u8 raw = static_cast<u8>(st);
        if (mStatus.exchange(raw) == raw || !mCallbacks) {
            return;
        }
        fl::function<void(fl::net::link::Status)> cb;
        {
            fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
            cb = mCallbacks->status;
        }
        if (cb && !mStopRequested.load()) {
            cb(st);
        }
    }

    void reportError(const char* msg) FL_NO_EXCEPT {
        if (mStopRequested.load()) {
            return;
        }
        setStatus(fl::net::link::Status::ERROR);
        if (!mCallbacks) {
            return;
        }
        fl::function<void(const char*)> cb;
        {
            fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
            cb = mCallbacks->error;
        }
        if (cb && !mStopRequested.load()) {
            cb(msg);
        }
    }

    void reportProgress(size_t written, size_t total) FL_NO_EXCEPT {
        if (mStopRequested.load() || !mCallbacks) {
            return;
        }
        fl::function<void(size_t, size_t)> cb;
        {
            fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
            cb = mCallbacks->progress;
        }
        if (cb && !mStopRequested.load()) {
            cb(written, total);
        }
    }

    void setStatusUnconditional(fl::net::link::Status st) FL_NO_EXCEPT {
        const u8 raw = static_cast<u8>(st);
        if (mStatus.exchange(raw) == raw || !mCallbacks) {
            return;
        }
        fl::function<void(fl::net::link::Status)> cb;
        {
            fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
            cb = mCallbacks->status;
        }
        if (cb) {
            cb(st);
        }
    }

    void invokeBeforeReboot() FL_NO_EXCEPT {
        if (!mCallbacks) {
            return;
        }
        fl::function<void()> cb;
        {
            fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
            cb = mCallbacks->before_reboot;
        }
        if (cb) {
            cb();
        }
    }

    void erasePendingJobNvs() FL_NO_EXCEPT {
        if (!mNvsOpen) {
            return;
        }
        nvs_erase_key(mNvsHandle, "pid");
        nvs_erase_key(mNvsHandle, "plen");
        nvs_erase_key(mNvsHandle, "psha");
        nvs_commit(mNvsHandle);
    }

    void promotePendingJobIfNeeded() FL_NO_EXCEPT {
        if (!mPendingPromotion || !mNvsOpen) {
            return;
        }
        esp32_ota_slot::ScopedSlotLock slot_lock;
        if (!slot_lock.acquired()) {
            return;
        }
        if (nvs_set_str(mNvsHandle, "id", mPendingJobId) == ESP_OK &&
            nvs_set_u32(mNvsHandle, "len", mPendingJobLen) == ESP_OK &&
            nvs_set_str(mNvsHandle, "sha", mPendingJobSha) == ESP_OK &&
            nvs_commit(mNvsHandle) == ESP_OK) {
            char cur_pid[fl::net::link::kJobIdHexLen + 1];
            size_t cur_pid_len = sizeof(cur_pid);
            if (nvs_get_str(mNvsHandle, "pid", cur_pid, &cur_pid_len) == ESP_OK &&
                fl::strcmp(cur_pid, mPendingJobId) == 0) {
                erasePendingJobNvs();
            }
            mPendingPromotion = false;
        }
    }

    void eraseStalePendingJobIfUnowned(const char* observed_pid,
                                       u32 observed_plen,
                                       const char* observed_psha,
                                       bool had_valid_pending,
                                       u32 running_size) FL_NO_EXCEPT {
        esp32_ota_slot::ScopedSlotLock slot_lock;
        if (!slot_lock.acquired()) {
            // Another OTA writer holds the slot or has armed a reboot: leave
            // pending NVS metadata intact.
            return;
        }
        char cur_pid[fl::net::link::kJobIdHexLen + 1];
        char cur_psha[fl::net::link::kSha256HexLen + 1];
        size_t cur_pid_len = sizeof(cur_pid);
        size_t cur_psha_len = sizeof(cur_psha);
        u32 cur_plen = 0;
        const bool cur_valid =
            (nvs_get_str(mNvsHandle, "pid", cur_pid, &cur_pid_len) == ESP_OK &&
             fl::net::link::isLowerHex(cur_pid, fl::net::link::kJobIdHexLen) &&
             nvs_get_str(mNvsHandle, "psha", cur_psha, &cur_psha_len) == ESP_OK &&
             fl::net::link::isLowerHex(cur_psha, fl::net::link::kSha256HexLen) &&
             nvs_get_u32(mNvsHandle, "plen", &cur_plen) == ESP_OK &&
             cur_plen > 0 && cur_plen <= running_size);
        if (had_valid_pending) {
            if (cur_valid &&
                cur_plen == observed_plen &&
                fl::strcmp(cur_pid, observed_pid) == 0 &&
                fl::strcmp(cur_psha, observed_psha) == 0) {
                erasePendingJobNvs();
            }
        } else if (!cur_valid) {
            erasePendingJobNvs();
        }
    }

    bool hashRunningPartition(const esp_partition_t* part, u32 len,
                              fl::span<char, fl::net::link::kSha256HexLen + 1> out_hex) FL_NO_EXCEPT {
        fl::vector<u8> block;
        size_t buf_sz = kBootHashChunkBytes;
        block.resize(buf_sz);
        if (block.size() < buf_sz) {
            buf_sz = kChunkBytes;
            block.resize(buf_sz);
        }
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
            const size_t chunk = (len - pos) < buf_sz ? static_cast<size_t>(len - pos) : buf_sz;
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

    bool initNvs() FL_NO_EXCEPT {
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

        const char* ns = mNvsNamespace.empty() ? "fl_link" : mNvsNamespace.data();
        if (nvs_open(ns, NVS_READWRITE, &mNvsHandle) != ESP_OK) {
            reportError("NVS open failed");
            return false;
        }
        mNvsOpen = true;
        return true;
    }

    /// Isolated in a non-inlined frame so its NVS/hash stack buffers unwind
    /// before pollBrokerOnce() starts a TLS handshake.
    FL_NO_INLINE void resolveRunningImageIdentity() FL_NO_EXCEPT {
        mPendingHashUnresolved = false;
        const esp_partition_t* running = esp_ota_get_running_partition();

        char pending_id[fl::net::link::kJobIdHexLen + 1];
        char pending_sha[fl::net::link::kSha256HexLen + 1];
        size_t pid_len = sizeof(pending_id);
        size_t psha_len = sizeof(pending_sha);
        u32 pending_len = 0;
        const bool has_pending =
            (nvs_get_str(mNvsHandle, "pid", pending_id, &pid_len) == ESP_OK ||
             nvs_get_u32(mNvsHandle, "plen", &pending_len) == ESP_OK ||
             nvs_get_str(mNvsHandle, "psha", pending_sha, &psha_len) == ESP_OK);

        if (!running) {
            if (has_pending) {
                mPendingHashUnresolved = true;
            }
            return;
        }

        // 1. Check for a pending OTA job written before the last reboot.
        //    - Reading NVS and hashing the running partition are read-only
        //      so trial-boot identity is still restored even if another OTA
        //      writer transiently holds the slot lock.
        //    - On a matching running-partition hash, use it in RAM now and
        //      defer NVS promotion until confirmOtaRollbackIfPending()
        //      confirms the trial boot.
        //    - On a transient hash failure (OOM / read error), retain the
        //      pending metadata and mark mPendingHashUnresolved so workerLoop()
        //      retries identification before admitting any newer OTA job.
        //    - Only erase stale/malformed pending metadata while holding
        //      ScopedSlotLock and after re-verifying the keys have not
        //      changed, so an armed reboot's record is never discarded.
        pid_len = sizeof(pending_id);
        psha_len = sizeof(pending_sha);
        pending_len = 0;
        const bool pending_valid =
            (nvs_get_str(mNvsHandle, "pid", pending_id, &pid_len) == ESP_OK &&
             fl::net::link::isLowerHex(pending_id, fl::net::link::kJobIdHexLen) &&
             nvs_get_str(mNvsHandle, "psha", pending_sha, &psha_len) == ESP_OK &&
             fl::net::link::isLowerHex(pending_sha, fl::net::link::kSha256HexLen) &&
             nvs_get_u32(mNvsHandle, "plen", &pending_len) == ESP_OK &&
             pending_len > 0 && pending_len <= running->size);
        if (pending_valid) {
            char sha_hex[fl::net::link::kSha256HexLen + 1];
            if (!hashRunningPartition(
                    running, pending_len,
                    fl::span<char, fl::net::link::kSha256HexLen + 1>(sha_hex))) {
                // Retain pending NVS metadata across transient hash failures
                // and retry in workerLoop() before admitting newer jobs.
                mPendingHashUnresolved = true;
                return;
            }
            if (fl::strcmp(sha_hex, pending_sha) == 0) {
                fl::memcpy(mPendingJobId, pending_id, sizeof(mPendingJobId));
                fl::memcpy(mPendingJobSha, pending_sha, sizeof(mPendingJobSha));
                mPendingJobLen = pending_len;
                mPendingPromotion = true;
                mState.setAppliedJob(pending_id, sha_hex);
                return;
            }
            eraseStalePendingJobIfUnowned(
                pending_id, pending_len, pending_sha, true, running->size);
        } else if (has_pending) {
            eraseStalePendingJobIfUnowned("", 0, "", false, running->size);
        }

        // 2. Restore the confirmed applied job record if it matches the
        //    running image (or has no stored "sha" from a legacy layout).
        char last_id[fl::net::link::kJobIdHexLen + 1];
        size_t id_len = sizeof(last_id);
        u32 app_len = 0;
        if (nvs_get_str(mNvsHandle, "id", last_id, &id_len) == ESP_OK &&
            fl::net::link::isLowerHex(last_id, fl::net::link::kJobIdHexLen) &&
            nvs_get_u32(mNvsHandle, "len", &app_len) == ESP_OK &&
            app_len > 0 && app_len <= running->size) {
            char sha_hex[fl::net::link::kSha256HexLen + 1];
            if (hashRunningPartition(
                    running, app_len,
                    fl::span<char, fl::net::link::kSha256HexLen + 1>(sha_hex))) {
                char saved_sha[fl::net::link::kSha256HexLen + 1];
                size_t saved_sha_len = sizeof(saved_sha);
                const bool have_saved_sha =
                    (nvs_get_str(mNvsHandle, "sha", saved_sha, &saved_sha_len) == ESP_OK &&
                     fl::net::link::isLowerHex(saved_sha, fl::net::link::kSha256HexLen));
                if (!have_saved_sha || fl::strcmp(sha_hex, saved_sha) == 0) {
                    mState.setAppliedJob(last_id, sha_hex);
                }
            }
        }
    }

    bool initIdentity() FL_NO_EXCEPT {
        const char* base_url = cStrOrEmpty(mBaseUrl);
        char base_hash[fl::net::link::kSha256HexLen + 1];
        if (!hashStringSha256(
                base_url,
                fl::span<char, fl::net::link::kSha256HexLen + 1>(base_hash))) {
            reportError("Failed to hash Link broker URL");
            return false;
        }

        char key_hex[fl::net::link::kKeyHexLen + 1];
        size_t key_len = sizeof(key_hex);
        const bool have_saved_key =
            (nvs_get_str(mNvsHandle, "key", key_hex, &key_len) == ESP_OK &&
             fl::net::link::isLowerHex(key_hex, fl::net::link::kKeyHexLen));

        // Bind each persisted bearer key to its broker trust domain ("bsha")
        // so switching base_url without changing nvs_namespace never leaks an
        // existing broker's bearer key to a different broker.
        if (have_saved_key) {
            char saved_bsha[fl::net::link::kSha256HexLen + 1];
            size_t bsha_len = sizeof(saved_bsha);
            const esp_err_t bsha_err =
                nvs_get_str(mNvsHandle, "bsha", saved_bsha, &bsha_len);
            if (bsha_err == ESP_OK) {
                if (!fl::net::link::isLowerHex(saved_bsha, fl::net::link::kSha256HexLen) ||
                    fl::strcmp(saved_bsha, base_hash) != 0) {
                    reportError("NVS key belongs to a different Link broker; use a separate nvs_namespace");
                    return false;
                }
            } else if (bsha_err == ESP_ERR_NVS_NOT_FOUND) {
                // Backward compatibility for devices provisioned before "bsha"
                // existed: only bind the legacy key to the default broker URL.
                if (fl::strcmp(base_url, kDefaultBaseUrl) != 0) {
                    reportError("NVS key belongs to default Link broker; use a separate nvs_namespace");
                    return false;
                }
                if (nvs_set_str(mNvsHandle, "bsha", base_hash) != ESP_OK ||
                    nvs_commit(mNvsHandle) != ESP_OK) {
                    reportError("Failed to persist Link broker binding");
                    return false;
                }
            } else {
                reportError("Invalid Link broker binding in NVS; use a separate nvs_namespace");
                return false;
            }
        }

        // Ensure a hardware entropy source is active before calling
        // esp_fill_random(). When mManageWifi is true, initWifiSta() already
        // called esp_wifi_start() so RF hardware entropy is enabled. When
        // networking is managed externally without Wi-Fi (e.g. Ethernet),
        // temporarily enable the bootloader SAR ADC entropy source while
        // generating the boot nonce and any new bearer key.
#if FL_HAS_INCLUDE("bootloader_random.h")
        bool enabled_bootloader_rng = false;
        if (!mManageWifi) {
            wifi_mode_t wifi_mode = WIFI_MODE_NULL;
            const bool rf_active =
                (esp_wifi_get_mode(&wifi_mode) == ESP_OK && wifi_mode != WIFI_MODE_NULL);
            if (!rf_active) {
                bootloader_random_enable();
                enabled_bootloader_rng = true;
            }
        }
#endif
        char boot_hex[fl::net::link::kBootNonceHexLen + 1];
        fillRandomHex32(fl::span<char, fl::net::link::kBootNonceHexLen + 1>(boot_hex));
        if (!have_saved_key) {
            fillRandomHex32(fl::span<char, fl::net::link::kKeyHexLen + 1>(key_hex));
        }
#if FL_HAS_INCLUDE("bootloader_random.h")
        if (enabled_bootloader_rng) {
            bootloader_random_disable();
        }
#endif

        mState.setBootNonce(boot_hex);

        if (!have_saved_key) {
            // Write "bsha" BEFORE "key" so power loss mid-write leaves "key"
            // absent and the next boot cleanly self-heals instead of leaving an
            // unbound key on flash.
            if (nvs_set_str(mNvsHandle, "bsha", base_hash) != ESP_OK ||
                nvs_set_str(mNvsHandle, "key", key_hex) != ESP_OK ||
                nvs_commit(mNvsHandle) != ESP_OK) {
                nvs_erase_key(mNvsHandle, "key");
                nvs_erase_key(mNvsHandle, "bsha");
                nvs_commit(mNvsHandle);
                reportError("Failed to persist device key");
                return false;
            }
        }
        fl::memcpy(mBearer, "Bearer ", 7);
        fl::memcpy(mBearer + 7, key_hex, fl::net::link::kKeyHexLen + 1);

        resolveRunningImageIdentity();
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
        if (!esp_netif_get_handle_from_ifkey("WIFI_STA_DEF") &&
            !esp_netif_create_default_wifi_sta()) {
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
            (void)setNetifHostname("WIFI_STA_DEF", hostname);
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
            // Anti-wedge Eero 6 / multi-BSSID mesh hygiene
            wifi_cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
            wifi_cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
            wifi_cfg.sta.bssid_set = false;
            wifi_cfg.sta.pmf_cfg.capable = true;
            wifi_cfg.sta.pmf_cfg.required = false;
            if (esp_wifi_set_config(WIFI_IF_STA, &wifi_cfg) != ESP_OK) {
                return false;
            }
        } else {
            // Apply Eero 6 / multi-BSSID STA hygiene in RAM to NVS-saved credentials
            // so boot-time reconnects never stall on a stale channel or BSSID lock.
            wifi_config_t cur = {};
            if (esp_wifi_get_config(WIFI_IF_STA, &cur) == ESP_OK && cur.sta.ssid[0] != 0u) {
                cur.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
                cur.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
                cur.sta.bssid_set = false;
                cur.sta.pmf_cfg.capable = true;
                cur.sta.pmf_cfg.required = false;
                esp_wifi_set_storage(WIFI_STORAGE_RAM);
                (void)esp_wifi_set_config(WIFI_IF_STA, &cur);
                esp_wifi_set_storage(WIFI_STORAGE_FLASH);
            }
            volatile u8* vp = static_cast<volatile u8*>(static_cast<void*>(&cur));
            for (size_t i = 0u; i < sizeof(cur); ++i) {
                vp[i] = 0u;
            }
        }
        err = esp_wifi_start();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        esp_wifi_set_ps(WIFI_PS_NONE);
        esp_wifi_connect();
        return true;
    }

    bool hasIpAddress() FL_NO_EXCEPT {
        if (netifHasUsableIp("WIFI_STA_DEF")) {
            return true;
        }
        // For externally configured networks (e.g., Ethernet), fall back to the
        // default netif (IDF 5.1+) or ETH_DEF (IDF < 5.1) when WIFI_STA_DEF has no IP.
        if (!mManageWifi) {
#if defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 1, 0))
            return netifHasUsableIp(nullptr);
#else
            return netifHasUsableIp("ETH_DEF");
#endif
        }
        return false;
    }

    const char* customCertOrNull() const FL_NO_EXCEPT {
        return mHasCustomRootCert ? mRootCertPem.data() : nullptr;
    }

    void confirmOtaRollbackIfPending() FL_NO_EXCEPT {
        // Leave rollback confirmation to the owning updater/application unless
        // Link positively identified the running partition as its own pending
        // trial image (mPendingPromotion == true, hash matched "psha").
        if (!mPendingPromotion) {
            return;
        }
        if (!mRollbackConfirmed) {
            const esp_partition_t* running = esp_ota_get_running_partition();
            if (!running) {
                return;
            }
            const bool is_ota_slot =
                (running->type == ESP_PARTITION_TYPE_APP &&
                 running->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN &&
                 running->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX);
            if (!is_ota_slot) {
                mRollbackConfirmed = true;
            } else {
                esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
                esp_err_t err = esp_ota_get_state_partition(running, &ota_state);
                if (err == ESP_ERR_NOT_SUPPORTED) {
                    // Rollback is disabled in bootloader configuration.
                    mRollbackConfirmed = true;
                } else if (err == ESP_OK) {
                    if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
                        if (esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
                            mRollbackConfirmed = true;
                        }
                    } else {
                        mRollbackConfirmed = true;
                    }
                }
                // Inconclusive errors (including ESP_ERR_NOT_FOUND from an
                // esp_partition_mmap() failure in IDF 4.4.8 read_otadata())
                // retain pending metadata and retry on subsequent polls.
            }
        }
        if (mRollbackConfirmed) {
            promotePendingJobIfNeeded();
        }
    }

    void persistFleetKeyFromJob(const fl::net::link::PollJob& job) FL_NO_EXCEPT {
        if (!mNvsOpen) {
            return;
        }
        char desired_hex[fl::net::link::kSha256HexLen + 1] = {};
        if (job.has_fleet_key &&
            fl::net::link::isLowerHex(job.fleet_key, fl::net::link::kSha256HexLen)) {
            fl::memcpy(desired_hex, job.fleet_key, fl::net::link::kSha256HexLen + 1);
        } else if (job.has_fleet_token && job.fleet_token[0] != '\0') {
            if (!hashStringSha256(job.fleet_token,
                                  fl::span<char, fl::net::link::kSha256HexLen + 1>(desired_hex))) {
                return;
            }
        } else {
            return;
        }

        char existing_hex[fl::net::link::kSha256HexLen + 1] = {};
        size_t existing_len = sizeof(existing_hex);
        const bool same =
            (nvs_get_str(mNvsHandle, "fkey", existing_hex, &existing_len) == ESP_OK &&
             fl::strcmp(existing_hex, desired_hex) == 0);
        if (!same) {
            if (nvs_set_str(mNvsHandle, "fkey", desired_hex) == ESP_OK) {
                nvs_commit(mNvsHandle);
            }
        }
        volatile char* vp = desired_hex;
        for (size_t i = 0; i < sizeof(desired_hex); ++i) {
            vp[i] = '\0';
        }
        volatile char* ve = existing_hex;
        for (size_t i = 0; i < sizeof(existing_hex); ++i) {
            ve[i] = '\0';
        }
    }

    void clearStoredFleetKey() FL_NO_EXCEPT {
        if (!mNvsOpen) {
            return;
        }
        char existing[fl::net::link::kSha256HexLen + 1] = {};
        size_t existing_len = sizeof(existing);
        if (nvs_get_str(mNvsHandle, "fkey", existing, &existing_len) == ESP_OK) {
            nvs_erase_key(mNvsHandle, "fkey");
            nvs_commit(mNvsHandle);
        }
        volatile char* ve = existing;
        for (size_t i = 0; i < sizeof(existing); ++i) {
            ve[i] = '\0';
        }
    }

    /// Isolated in a non-inlined frame so poll_url/body/reply stack buffers
    /// unwind completely before applyFirmware() starts a TLS handshake.
    FL_NO_INLINE bool fetchPollJob(fl::net::link::PollJob& out_job,
                                   bool* out_transport_failed = nullptr) FL_NO_EXCEPT {
        out_job = fl::net::link::PollJob{};
        if (out_transport_failed) {
            *out_transport_failed = false;
        }
        char poll_url[256];
        if (!joinUrl(poll_url, sizeof(poll_url), cStrOrEmpty(mBaseUrl), "poll")) {
            return false;
        }

        char body[256];
        const size_t body_len = fl::net::link::buildPollRequest(
            body, sizeof(body), mState.makePollReport());
        if (body_len == 0) {
            return false;
        }

        char reply[512];
        size_t reply_len = 0;
        int http_status = mPollClient.postJson(
            poll_url, mUsesTls, customCertOrNull(), mBearer, 8000,
            body, body_len, reply, sizeof(reply), reply_len, mStopRequested);

        if (mStopRequested.load()) {
            return false;
        }

        // Only transport/DNS/TLS errors (http_status <= 0) indicate L3 zombie
        // Wi-Fi. Any HTTP status (> 0, including 401 unpaired or 5xx broker
        // errors) proves L3 + TCP + TLS succeeded and must NEVER thrash Wi-Fi!
        if (http_status <= 0) {
            if (out_transport_failed) {
                *out_transport_failed = true;
            }
            esp32_wifi_sta::recordLinkPollHealth(false);
            return false;
        }
        esp32_wifi_sta::recordLinkPollHealth(true);

        if (http_status == 401) {
            mClaimed.store(false);
            if (fl::net::link::isLowerHex(cStrOrEmpty(mInviteCode), fl::net::link::kKeyHexLen)) {
                setStatus(fl::net::link::Status::CLAIMING);
                if (mStopRequested.load()) {
                    return false;
                }
                char claim_url[256];
                if (joinUrl(claim_url, sizeof(claim_url), cStrOrEmpty(mBaseUrl), "claim")) {
                    char claim_body[96];
                    const size_t claim_len = fl::net::link::buildClaimRequest(
                        claim_body, sizeof(claim_body), cStrOrEmpty(mInviteCode));
                    if (claim_len > 0) {
                        size_t claim_reply_len = 0;
                        int claim_status =
                            ScopedHttpClient(claim_url, mUsesTls,
                                             customCertOrNull(), mBearer, 8000)
                                .postJson(claim_body, claim_len, reply, sizeof(reply),
                                          claim_reply_len);
                        if (claim_status == 200) {
                            // Single-use invite consumed; clear from RAM.
                            mInviteCode.clear();
                            fl::net::link::PollJob claim_meta;
                            if (claim_reply_len > 0 &&
                                fl::net::link::parseClaimResponse(reply, claim_reply_len,
                                                                  claim_meta)) {
                                persistFleetKeyFromJob(claim_meta);
                            }
                        } else if (claim_status == 400 || claim_status == 401) {
                            // Permanently invalid/expired/reused invite code.
                            mInviteCode.clear();
                            reportError("Link invite code rejected or expired");
                        }
                    }
                }
            } else {
                // Broker rejected device key (unpaired): remove cached fleet key.
                clearStoredFleetKey();
            }
            return false;
        }

        if (http_status != 200) {
            return false;
        }

        mClaimed.store(true);
        confirmOtaRollbackIfPending();
        setStatus(fl::net::link::Status::POLLING);
        if (mStopRequested.load()) {
            return false;
        }

        if (!fl::net::link::parsePollResponse(reply, reply_len, out_job)) {
            return false;
        }
        if (out_job.has_fleet_key || out_job.has_fleet_token) {
            persistFleetKeyFromJob(out_job);
        }
        return true;
    }

    FL_NO_INLINE bool applyFirmware(const fl::net::link::PollJob& job,
                                    bool use_lan,
                                    bool* out_slot_busy = nullptr) FL_NO_EXCEPT {
        if (out_slot_busy) {
            *out_slot_busy = false;
        }
        if (mStopRequested.load()) {
            return false;
        }
        // Read-only fast-fail if another OTA writer already holds the slot or
        // has armed a reboot, while still deferring lock acquisition until the
        // first valid chunk arrives so a stalled download never blocks local OTA.
        if (esp32_ota_slot::isBusy()) {
            if (out_slot_busy) {
                *out_slot_busy = true;
            }
            reportError("Another OTA update is already in progress");
            return false;
        }
        // Read-only preflight check before opening the HTTP download so
        // oversized payloads are rejected without wasting bandwidth.
        const esp_partition_t* preview_part = esp_ota_get_next_update_partition(nullptr);
        if (!preview_part || job.size == 0 || job.size > preview_part->size) {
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
            timeout_ms = 4000;
        } else {
            if (!joinUrl(download_url, sizeof(download_url), cStrOrEmpty(mBaseUrl), "download")) {
                return false;
            }
            url = download_url;
            use_tls = mUsesTls;
            auth = mBearer;
            timeout_ms = 25000;
        }

        setStatus(fl::net::link::Status::DOWNLOADING);
        if (mStopRequested.load()) {
            return false;
        }
        // Release keep-alive poll socket before OTA allocations/TLS relay so
        // full heap headroom is available for download buffers and mbedTLS.
        mPollClient.reset();
        ScopedTaskPriorityBoost priority_boost;
        ScopedWifiNoSleep wifi_no_sleep;
        const u64 ota_start_ms = nowMs();
        const size_t largest_free = heap_caps_get_largest_free_block(MALLOC_CAP_8BIT);
        const size_t rx_reserve = use_lan ? kMaxHttpRxBufBytes : kChunkBytes;
        const size_t heap_after_rx =
            (largest_free > rx_reserve) ? (largest_free - rx_reserve) : 0u;
        size_t chunk_bytes = fl::net::link::selectOtaChunkBytes(heap_after_rx, use_lan);
        // On LAN, pre-erasing the target size BEFORE opening the full download
        // stream uses fast 64 KB SPI flash block erases with zero active TCP
        // socket (avoiding Linux's exponential TCP backoff during bulk erase),
        // and subsequent 32 KB write-only esp_ota_write() calls complete in
        // ~105 ms (well under Linux's 200 ms TCP RTO).
        if (use_lan && chunk_bytes > 32768u) {
            chunk_bytes = 32768u;
        }
        // Keep HTTP RX buffer aligned with rx_reserve so the TLS relay path
        // never steals 28 KB of heap from mbedTLS's handshake headroom.
        const size_t rx_buf_bytes =
            use_lan ? ((chunk_bytes < kMaxHttpRxBufBytes) ? chunk_bytes : kMaxHttpRxBufBytes)
                    : kChunkBytes;

        // Acquire exclusive OTA slot ownership only once the HTTP response is
        // live and passes the ESP32 image magic check, so a stalled remote peer
        // cannot block local Web OTA / ArduinoOTA before any flash write begins.
        esp32_ota_slot::ScopedSlotLock slot_lock(false);
        const esp_partition_t* part = nullptr;
        esp_ota_handle_t slot = 0;
        bool ota_started = false;
        u64 t_begin_ms = 0;
        const u32 needed_erased =
            ((job.size + 4095u) & ~4095u) <= preview_part->size
                ? ((job.size + 4095u) & ~4095u)
                : preview_part->size;
#if defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0))
        const bool fully_pre_erased =
            (mPreErasedPart == preview_part && mPreErasedBytes >= needed_erased);
#else
        const bool fully_pre_erased = false;
#endif

        if (use_lan && !fully_pre_erased) {
            // Fast probe: verify LAN reachability, HTTP 200, exact size, and
            // 0xE9 ESP32 image magic byte, then close the socket BEFORE bulk
            // erase so TCP never hits zero-window/RTO backoff while erasing.
            {
                ScopedHttpClient probe{url, false, nullptr, nullptr, timeout_ms, 512};
                if (!probe.handle() || esp_http_client_open(probe.handle(), 0) != ESP_OK) {
                    return false;
                }
                const i64 plen = esp_http_client_fetch_headers(probe.handle());
                const bool pchunked = esp_http_client_is_chunked_response(probe.handle());
                if (plen < 0 ||
                    (!pchunked && plen != static_cast<i64>(job.size)) ||
                    esp_http_client_get_status_code(probe.handle()) != 200) {
                    return false;
                }
                char magic = 0;
                if (esp_http_client_read(probe.handle(), &magic, 1) != 1 ||
                    static_cast<u8>(magic) != kEsp32ImageMagic) {
                    reportError("Invalid ESP32 firmware magic byte");
                    return false;
                }
            }
            if (mStopRequested.load()) {
                return false;
            }
            if (!slot_lock.tryAcquire()) {
                if (out_slot_busy) {
                    *out_slot_busy = true;
                }
                reportError("Another OTA update is already in progress");
                return false;
            }
            part = esp_ota_get_next_update_partition(nullptr);
            if (!part || job.size == 0 || job.size > part->size) {
                reportError("Firmware does not fit OTA partition");
                return false;
            }
            esp_err_t begin_err = ESP_OK;
            bool resumed = false;
            const u64 b0 = nowMs();
#if defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0))
            if (mPreErasedPart == part && mPreErasedBytes > 0) {
                const u32 already = (mPreErasedBytes < part->size) ? mPreErasedBytes : part->size;
                mPreErasedPart = nullptr;
                mPreErasedBytes = 0;
                u32 target_end = ((job.size + 4095u) & ~4095u);
                if (target_end > part->size) {
                    target_end = part->size;
                }
                if (target_end > already) {
                    ScopedFlashGate gate(mFlashGate.get());
                    begin_err = esp_partition_erase_range(part, already, target_end - already);
                }
                if (begin_err == ESP_OK) {
                    const u32 covered = (already > target_end) ? already : target_end;
                    begin_err = esp_ota_resume(part, covered, 0, &slot);
                }
                resumed = true;
            }
#endif
            if (!resumed) {
                mPreErasedPart = nullptr;
                mPreErasedBytes = 0;
                ScopedFlashGate gate(mFlashGate.get());
                begin_err = esp_ota_begin(part, job.size, &slot);
            }
            t_begin_ms = nowMs() - b0;
            if (begin_err != ESP_OK) {
                reportError("esp_ota_begin failed");
                return false;
            }
            ota_started = true;
            if (mStopRequested.load()) {
                esp_ota_abort(slot);
                return false;
            }
        }

        const u64 open0 = nowMs();
        HttpResponseMeta resp_meta;
        bool want_deflate = false;
#ifdef FL_LINK_HAS_ROM_TINFL
        want_deflate = use_lan && (largest_free >= 120000u);
#endif
        ScopedHttpClient http{url, use_tls, customCertOrNull(), auth, timeout_ms,
                              static_cast<i32>(rx_buf_bytes),
                              want_deflate ? &resp_meta : nullptr};
        if (!http.handle()) {
            if (ota_started) {
                esp_ota_abort(slot);
            }
            return false;
        }
        if (!use_lan) {
            esp_http_client_set_header(http.handle(), "x-link-job", job.id);
        } else if (want_deflate) {
            esp_http_client_set_header(http.handle(), "Accept-Encoding", "deflate");
        }
        if (esp_http_client_open(http.handle(), 0) != ESP_OK) {
            if (ota_started) {
                esp_ota_abort(slot);
            }
            return false;
        }
        i64 content_len = esp_http_client_fetch_headers(http.handle());
        const bool is_chunked = esp_http_client_is_chunked_response(http.handle());
        const bool use_deflate = want_deflate && resp_meta.is_deflate;
        const bool len_ok = use_deflate
                                ? (is_chunked ||
                                   (content_len > 0 &&
                                    content_len <= static_cast<i64>(job.size) + 4096))
                                : (is_chunked || content_len == static_cast<i64>(job.size));
        if (content_len < 0 || !len_ok ||
            esp_http_client_get_status_code(http.handle()) != 200) {
            if (ota_started) {
                esp_ota_abort(slot);
            }
            return false;
        }
        const u64 t_open_ms = nowMs() - open0;

        fl::vector<char> block;
        if (!use_deflate) {
            while (chunk_bytes >= kChunkBytes) {
                block.resize(chunk_bytes);
                if (block.size() >= chunk_bytes) {
                    break;
                }
                block.clear();
                chunk_bytes >>= 1u;
            }
            if (block.size() < kChunkBytes) {
                if (ota_started) {
                    esp_ota_abort(slot);
                }
                reportError("Out of memory allocating OTA buffer");
                return false;
            }
            chunk_bytes = block.size();
        }

        mbedtls_sha256_context hash_ctx;
        mbedtls_sha256_init(&hash_ctx);
        if (sha256Starts(&hash_ctx) != 0) {
            mbedtls_sha256_free(&hash_ctx);
            if (ota_started) {
                esp_ota_abort(slot);
            }
            return false;
        }

        u32 remaining = job.size;
        u32 written_total = 0;
        bool ok = true;
        const u32 yield_every_reads = use_lan ? 32u : 4u;
        constexpr u32 kLanGateBurstBytes = 262144u;  // Release LED gate once per 256 KB on LAN
        constexpr u32 kLanGateMaxHoldMs = 2500u;     // Hard wall-clock cap well below kMaxFlashHoldMs & 5s WDT
        u32 lan_burst_bytes = 0;
        u64 lan_gate_acquired_ms = 0;
        ScopedFlashGate lan_gate(mFlashGate.get(), false);
        u64 t_read_ms = 0;
        u64 t_hash_ms = 0;
        u64 t_gate_ms = 0;
        u64 t_flash_ms = 0;
        u64 t_yield_ms = 0;
        u32 read_calls = 0;
        u32 wire_bytes_total = 0;

#ifdef FL_LINK_HAS_ROM_TINFL
        if (use_deflate) {
            // Stream zlib-deflated LAN payload through ESP32 ROM tinfl_decompress()
            // (0 flash bytes) with a 32 KB circular dictionary buffer, verifying
            // 0xE9 magic, exact uncompressed job.size, and full SHA-256 (FastLED#5905).
            block.clear();
            fl::vector<tinfl_decompressor> decomp_storage;
            fl::vector<u8> dict_buf;
            fl::vector<u8> comp_buf;
            decomp_storage.resize(1u);
            dict_buf.resize(TINFL_LZ_DICT_SIZE);
            comp_buf.resize(8192u);
            if (decomp_storage.size() < 1u ||
                dict_buf.size() < TINFL_LZ_DICT_SIZE ||
                comp_buf.size() < 8192u) {
                mbedtls_sha256_free(&hash_ctx);
                if (ota_started) {
                    esp_ota_abort(slot);
                }
                reportError("Out of memory allocating deflate OTA buffers");
                return false;
            }
            tinfl_decompressor* decomp = decomp_storage.data();
            tinfl_init(decomp);

            size_t in_pos = 0;
            size_t in_avail = 0;
            size_t dict_pos = 0;
            bool eof = false;
            u64 comp_remaining = is_chunked ? 0u : static_cast<u64>(content_len);
            tinfl_status zstatus = TINFL_STATUS_NEEDS_MORE_INPUT;

            while (ok && !mStopRequested.load()) {
                if (use_lan && !lan_gate.isHeld()) {
                    const u64 g0 = nowMs();
                    lan_gate.acquire();
                    const u64 g1 = nowMs();
                    t_gate_ms += (g1 - g0);
                    lan_gate_acquired_ms = g1;
                }
                if (in_avail == 0 && !eof) {
                    in_pos = 0;
                    const size_t want =
                        (!is_chunked && comp_remaining < comp_buf.size())
                            ? static_cast<size_t>(comp_remaining)
                            : comp_buf.size();
                    if (want == 0) {
                        eof = true;
                    } else {
                        const u64 r0 = nowMs();
                        int got = esp_http_client_read(
                            http.handle(),
                            static_cast<char*>(static_cast<void*>(comp_buf.data())),
                            static_cast<i32>(want));
                        t_read_ms += (nowMs() - r0);
                        ++read_calls;
                        if (got < 0 || got > static_cast<i32>(want) || mStopRequested.load()) {
                            ok = false;
                            break;
                        }
                        if (got == 0) {
                            eof = true;
                        } else {
                            in_avail = static_cast<size_t>(got);
                            wire_bytes_total += static_cast<u32>(got);
                            if (!is_chunked) {
                                comp_remaining -= static_cast<u64>(got);
                                if (comp_remaining == 0) {
                                    eof = true;
                                }
                            }
                        }
                    }
                }

                size_t in_bytes = in_avail;
                size_t out_bytes = TINFL_LZ_DICT_SIZE - dict_pos;
                const mz_uint32 flags =
                    TINFL_FLAG_PARSE_ZLIB_HEADER |
                    (eof ? 0u : static_cast<mz_uint32>(TINFL_FLAG_HAS_MORE_INPUT));
                zstatus = tinfl_decompress(
                    decomp,
                    comp_buf.data() + in_pos,
                    &in_bytes,
                    dict_buf.data(),
                    dict_buf.data() + dict_pos,
                    &out_bytes,
                    flags);
                in_pos += in_bytes;
                in_avail -= in_bytes;

                if (out_bytes > 0) {
                    if (out_bytes > remaining) {
                        reportError("Decompressed OTA exceeded declared size");
                        ok = false;
                        break;
                    }
                    const u8* out_ptr = dict_buf.data() + dict_pos;
                    if (written_total == 0 && out_ptr[0] != kEsp32ImageMagic) {
                        reportError("Invalid ESP32 firmware magic byte");
                        ok = false;
                        break;
                    }
                    if (!ota_started) {
                        if (!slot_lock.tryAcquire()) {
                            if (out_slot_busy) {
                                *out_slot_busy = true;
                            }
                            reportError("Another OTA update is already in progress");
                            ok = false;
                            break;
                        }
                        part = esp_ota_get_next_update_partition(nullptr);
                        if (!part || job.size == 0 || job.size > part->size) {
                            reportError("Firmware does not fit OTA partition");
                            ok = false;
                            break;
                        }
                        esp_err_t begin_err = ESP_OK;
                        bool resumed = false;
                        const u64 b0 = nowMs();
#if defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0))
                        const u32 target_end =
                            ((job.size + 4095u) & ~4095u) <= part->size
                                ? ((job.size + 4095u) & ~4095u)
                                : part->size;
                        if (mPreErasedPart == part &&
                            mPreErasedBytes >= target_end &&
                            esp32_ota_slot::acquisitionGeneration() == mPreEraseGeneration + 1u) {
                            const u32 covered = mPreErasedBytes;
                            mPreErasedPart = nullptr;
                            mPreErasedBytes = 0;
                            mPreEraseGeneration = 0;
                            begin_err = esp_ota_resume(part, covered, 0, &slot);
                            resumed = true;
                        }
#endif
                        if (!resumed) {
                            mPreErasedPart = nullptr;
                            mPreErasedBytes = 0;
                            mPreEraseGeneration = 0;
                            ScopedFlashGate gate(mFlashGate.get(), !lan_gate.isHeld());
                            begin_err = esp_ota_begin(part, job.size, &slot);
                        }
                        t_begin_ms = nowMs() - b0;
                        if (begin_err != ESP_OK) {
                            reportError("esp_ota_begin failed");
                            ok = false;
                            break;
                        }
                        ota_started = true;
                    }
                    const u64 h0 = nowMs();
                    if (sha256Update(&hash_ctx, out_ptr, out_bytes) != 0) {
                        ok = false;
                        break;
                    }
                    t_hash_ms += (nowMs() - h0);

                    if (lan_gate.isHeld() && (nowMs() - lan_gate_acquired_ms) >= kLanGateMaxHoldMs) {
                        lan_gate.release();
                        vTaskDelay(1);
                        const u64 g0 = nowMs();
                        lan_gate.acquire();
                        const u64 g1 = nowMs();
                        t_gate_ms += (g1 - g0);
                        lan_gate_acquired_ms = g1;
                        lan_burst_bytes = 0;
                    }
                    const u64 f0 = nowMs();
                    const bool synced_with_leds = lan_gate.wasSynced();
                    esp_err_t write_err = ESP_OK;
                    constexpr size_t kFlashWriteSliceBytes = 4096u;
                    size_t slice_off = 0;
                    while (slice_off < out_bytes) {
                        const size_t slice_len =
                            (out_bytes - slice_off > kFlashWriteSliceBytes)
                                ? kFlashWriteSliceBytes
                                : (out_bytes - slice_off);
                        write_err = esp_ota_write(slot, out_ptr + slice_off, slice_len);
                        if (write_err != ESP_OK) {
                            break;
                        }
                        slice_off += slice_len;
                        if (slice_off < out_bytes) {
                            vTaskDelay(1);
                        }
                    }
                    t_flash_ms += (nowMs() - f0);
                    if (write_err != ESP_OK) {
                        ok = false;
                        break;
                    }
                    dict_pos = (dict_pos + out_bytes) & (TINFL_LZ_DICT_SIZE - 1u);
                    remaining -= static_cast<u32>(out_bytes);
                    written_total += static_cast<u32>(out_bytes);
                    lan_burst_bytes += static_cast<u32>(out_bytes);
                    reportProgress(written_total, job.size);
                    const bool hold_budget_hit =
                        lan_gate.isHeld() && (nowMs() - lan_gate_acquired_ms) >= kLanGateMaxHoldMs;
                    if (remaining > 0 && (lan_burst_bytes >= kLanGateBurstBytes || hold_budget_hit)) {
                        lan_burst_bytes = 0;
                        lan_gate.release();
                        if (synced_with_leds && mOtaYieldMs > 0) {
                            const u64 y0 = nowMs();
                            const TickType_t yield_ticks = pdMS_TO_TICKS(mOtaYieldMs);
                            vTaskDelay(yield_ticks > 0 ? yield_ticks : 1);
                            t_yield_ms += (nowMs() - y0);
                        }
                    }
                }

                if (zstatus == TINFL_STATUS_DONE) {
                    if (in_avail != 0 || (!is_chunked && comp_remaining != 0)) {
                        reportError("Deflate OTA stream has trailing bytes");
                        ok = false;
                    }
                    break;
                }
                if (zstatus < 0) {
                    reportError("Deflate OTA decompression failed");
                    ok = false;
                    break;
                }
                if (zstatus == TINFL_STATUS_NEEDS_MORE_INPUT && eof && in_avail == 0) {
                    reportError("Deflate OTA stream truncated");
                    ok = false;
                    break;
                }
            }
            if (ok && (zstatus != TINFL_STATUS_DONE || remaining != 0)) {
                ok = false;
            }
        }
#endif

        while (!use_deflate && remaining > 0 && !mStopRequested.load()) {
            // On LAN, hold the LED flash gate across 256 KB bursts (~1.2 s) so
            // we don't wait 50+ ms per chunk for throttled render loops AND so
            // single-core ESP32s don't lose TCP/lwIP CPU to render physics.
            if (use_lan && !lan_gate.isHeld()) {
                const u64 g0 = nowMs();
                lan_gate.acquire();
                const u64 g1 = nowMs();
                t_gate_ms += (g1 - g0);
                lan_gate_acquired_ms = g1;
            }
            const size_t want_chunk = (remaining < chunk_bytes) ? static_cast<size_t>(remaining)
                                                                : chunk_bytes;
            size_t filled = 0;
            u32 reads_since_yield = 0;
            const u64 r0 = nowMs();
            while (filled < want_chunk && !mStopRequested.load()) {
                const i32 to_read = static_cast<i32>(want_chunk - filled);
                int got = esp_http_client_read(http.handle(), block.data() + filled, to_read);
                ++read_calls;
                if (got <= 0 || got > to_read || mStopRequested.load()) {
                    ok = false;
                    break;
                }
                filled += static_cast<size_t>(got);
                // Yield periodically between partial TCP/TLS reads so loopTask stays responsive
                // without throttling fast plain-HTTP LAN streams on every TCP segment.
                if (filled < want_chunk && ++reads_since_yield >= yield_every_reads) {
                    reads_since_yield = 0;
                    vTaskDelay(1);
                }
            }
            t_read_ms += (nowMs() - r0);
            if (!ok || filled == 0) {
                ok = false;
                break;
            }
            if (written_total == 0 && static_cast<u8>(block[0]) != kEsp32ImageMagic) {
                reportError("Invalid ESP32 firmware magic byte");
                ok = false;
                break;
            }
            if (!ota_started) {
                if (!slot_lock.tryAcquire()) {
                    if (out_slot_busy) {
                        *out_slot_busy = true;
                    }
                    reportError("Another OTA update is already in progress");
                    ok = false;
                    break;
                }
                part = esp_ota_get_next_update_partition(nullptr);
                if (!part || job.size == 0 || job.size > part->size) {
                    reportError("Firmware does not fit OTA partition");
                    ok = false;
                    break;
                }
#ifdef OTA_WITH_SEQUENTIAL_WRITES
                const size_t ota_begin_size = OTA_WITH_SEQUENTIAL_WRITES;
#else
                const size_t ota_begin_size = job.size;
#endif
                esp_err_t begin_err = ESP_OK;
                bool resumed = false;
                const u64 b0 = nowMs();
#if defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0))
                const u32 target_end =
                    ((job.size + 4095u) & ~4095u) <= part->size
                        ? ((job.size + 4095u) & ~4095u)
                        : part->size;
                if (mPreErasedPart == part &&
                    mPreErasedBytes >= target_end &&
                    esp32_ota_slot::acquisitionGeneration() == mPreEraseGeneration + 1u) {
                    const u32 covered = mPreErasedBytes;
                    mPreErasedPart = nullptr;
                    mPreErasedBytes = 0;
                    mPreEraseGeneration = 0;
                    // Zero flash erase needed: partition was pre-erased while host compiled!
                    begin_err = esp_ota_resume(part, covered, 0, &slot);
                    resumed = true;
                }
#endif
                if (!resumed) {
                    mPreErasedPart = nullptr;
                    mPreErasedBytes = 0;
                    mPreEraseGeneration = 0;
                    ScopedFlashGate gate(mFlashGate.get(), !lan_gate.isHeld());
                    begin_err = esp_ota_begin(part, ota_begin_size, &slot);
                }
                t_begin_ms = nowMs() - b0;
                if (begin_err != ESP_OK) {
                    reportError("esp_ota_begin failed");
                    ok = false;
                    break;
                }
                ota_started = true;
            }
            // Hash in RAM BEFORE SPI flash write.
            const u64 h0 = nowMs();
            if (sha256Update(&hash_ctx, block.data(), filled) != 0) {
                ok = false;
                break;
            }
            t_hash_ms += (nowMs() - h0);
            esp_err_t write_err = ESP_OK;
            bool synced_with_leds = false;
            if (use_lan) {
                // If a slow/stalled LAN read pushed the gate hold near its
                // wall-clock cap, cycle the gate BEFORE esp_ota_write() so
                // LedIdleFlashGate never times out mid-write.
                if (lan_gate.isHeld() && (nowMs() - lan_gate_acquired_ms) >= kLanGateMaxHoldMs) {
                    lan_gate.release();
                    vTaskDelay(1);
                    const u64 g0 = nowMs();
                    lan_gate.acquire();
                    const u64 g1 = nowMs();
                    t_gate_ms += (g1 - g0);
                    lan_gate_acquired_ms = g1;
                    lan_burst_bytes = 0;
                }
                const u64 f0 = nowMs();
                synced_with_leds = lan_gate.wasSynced();
                // Pace SPI flash writes in 4 KB sub-slices (~14 ms cache lockout each)
                // with a 1-tick yield between slices so lwIP/Wi-Fi drains incoming TCP
                // segments and sends ACKs without RX-ring drops or Linux TCP RTO backoff.
                constexpr size_t kFlashWriteSliceBytes = 4096u;
                size_t slice_off = 0;
                while (slice_off < filled) {
                    const size_t slice_len =
                        (filled - slice_off > kFlashWriteSliceBytes)
                            ? kFlashWriteSliceBytes
                            : (filled - slice_off);
                    write_err = esp_ota_write(slot, block.data() + slice_off, slice_len);
                    if (write_err != ESP_OK) {
                        break;
                    }
                    slice_off += slice_len;
                    if (slice_off < filled) {
                        vTaskDelay(1);
                    }
                }
                t_flash_ms += (nowMs() - f0);
            } else {
                const u64 g0 = nowMs();
                ScopedFlashGate gate(mFlashGate.get());
                const u64 f0 = nowMs();
                t_gate_ms += (f0 - g0);
                synced_with_leds = gate.wasSynced();
                write_err = esp_ota_write(slot, block.data(), filled);
                t_flash_ms += (nowMs() - f0);
            }
            if (write_err != ESP_OK) {
                ok = false;
                break;
            }
            remaining -= static_cast<u32>(filled);
            written_total += static_cast<u32>(filled);
            reportProgress(written_total, job.size);

            if (use_lan) {
                lan_burst_bytes += static_cast<u32>(filled);
                const bool hold_budget_hit =
                    lan_gate.isHeld() && (nowMs() - lan_gate_acquired_ms) >= kLanGateMaxHoldMs;
                if (remaining > 0 && (lan_burst_bytes >= kLanGateBurstBytes || hold_budget_hit)) {
                    lan_burst_bytes = 0;
                    lan_gate.release();
                    if (synced_with_leds && mOtaYieldMs > 0) {
                        const u64 y0 = nowMs();
                        const TickType_t yield_ticks = pdMS_TO_TICKS(mOtaYieldMs);
                        vTaskDelay(yield_ticks > 0 ? yield_ticks : 1);
                        t_yield_ms += (nowMs() - y0);
                    }
                }
            } else if (synced_with_leds && remaining > 0 && mOtaYieldMs > 0 &&
                       (chunk_bytes >= 65536u || (written_total & 0xFFFFu) == 0u)) {
                const u64 y0 = nowMs();
                const TickType_t yield_ticks = pdMS_TO_TICKS(mOtaYieldMs);
                vTaskDelay(yield_ticks > 0 ? yield_ticks : 1);
                t_yield_ms += (nowMs() - y0);
            }
        }
        lan_gate.release();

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

        if (!ok || !ota_started || !hash_ok || remaining != 0 || mStopRequested.load()) {
            if (ota_started) {
                esp_ota_abort(slot);
            }
            return false;
        }

        setStatus(fl::net::link::Status::VERIFYING);
        if (mStopRequested.load()) {
            esp_ota_abort(slot);
            return false;
        }

        char actual_hex[fl::net::link::kSha256HexLen + 1];
        fl::net::link::bytesToHex(fl::span<const u8>(digest, sizeof(digest)),
                                  actual_hex, sizeof(actual_hex));
        if (fl::strcmp(actual_hex, job.sha) != 0) {
            esp_ota_abort(slot);
            reportError("Firmware SHA-256 mismatch");
            return false;
        }

        if (mStopRequested.load()) {
            esp_ota_abort(slot);
            return false;
        }

        esp_err_t end_err = ESP_OK;
        {
            ScopedFlashGate gate(mFlashGate.get());
            end_err = esp_ota_end(slot);
        }
        if (end_err != ESP_OK) {
            reportError("esp_ota_end failed");
            return false;
        }

        // Record pending job metadata without overwriting the currently running
        // image's confirmed "id"/"len"/"sha" until the new image actually boots.
        bool nvs_ok = false;
        {
            ScopedFlashGate gate(mFlashGate.get());
            nvs_ok = (nvs_set_str(mNvsHandle, "pid", job.id) == ESP_OK &&
                      nvs_set_u32(mNvsHandle, "plen", job.size) == ESP_OK &&
                      nvs_set_str(mNvsHandle, "psha", job.sha) == ESP_OK &&
                      nvs_commit(mNvsHandle) == ESP_OK);
        }
        if (!nvs_ok) {
            erasePendingJobNvs();
            reportError("Failed to record pending job state in NVS");
            return false;
        }

        // Mutually exclude cancellation and entry into the boot-partition
        // commit phase so stop() racing with esp_ota_end() cleanly cancels
        // without changing the boot partition.
        {
            fl::lock_guard<fl::mutex> lock{mCommitMu};
            if (mStopRequested.load()) {
                erasePendingJobNvs();
                return false;
            }
            mCommitting = true;
        }

        esp_err_t boot_err = ESP_OK;
        {
            ScopedFlashGate gate(mFlashGate.get());
            boot_err = esp_ota_set_boot_partition(part);
        }
        if (boot_err != ESP_OK) {
            {
                fl::lock_guard<fl::mutex> lock{mCommitMu};
                mCommitting = false;
            }
            erasePendingJobNvs();
            reportError("Failed to set OTA boot partition");
            return false;
        }

        // Hold OTA slot ownership permanently through esp_restart() so neither
        // another OTA backend nor a replacement Link worker can alter the
        // selected partition or erase pending NVS metadata before reboot.
        slot_lock.markRebootArmed();

        const u64 elapsed_ms = (nowMs() > ota_start_ms) ? (nowMs() - ota_start_ms) : 1u;
        const u32 kbps = static_cast<u32>(
            (static_cast<u64>(written_total) * 1000u) / (elapsed_ms * 1024u));
        FL_WARN("[Link] OTA " << (use_lan ? (use_deflate ? "LAN-deflate" : "LAN") : "relay")
                << " complete: " << written_total << "B"
                << (use_deflate ? " (wire=" : " (chunk=")
                << (use_deflate ? wire_bytes_total : static_cast<u32>(chunk_bytes))
                << "B) in " << static_cast<u32>(elapsed_ms) << "ms (" << kbps
                << " KB/s) [open=" << static_cast<u32>(t_open_ms)
                << " begin=" << static_cast<u32>(t_begin_ms)
                << " read=" << static_cast<u32>(t_read_ms)
                << "(" << read_calls << "c) hash=" << static_cast<u32>(t_hash_ms)
                << " gate=" << static_cast<u32>(t_gate_ms)
                << " flash=" << static_cast<u32>(t_flash_ms)
                << " yield=" << static_cast<u32>(t_yield_ms) << "]");

        setStatusUnconditional(fl::net::link::Status::REBOOTING);
        invokeBeforeReboot();
        // Snapshot current wall-clock time right before esp_restart() so the
        // rebooted image skips the 1.5-2.5 s blocking SNTP wait (FastLED#5900).
        saveRtcClockForSoftReset();
        vTaskDelay(pdMS_TO_TICKS(50));
        esp_restart();
        return true;
    }

    FL_NO_INLINE void flushStaForStandaloneRecovery() FL_NO_EXCEPT {
        wifi_config_t cur = {};
        if (esp_wifi_get_config(WIFI_IF_STA, &cur) == ESP_OK && cur.sta.ssid[0] != 0u) {
            cur.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
            cur.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
            cur.sta.bssid_set = false;
            cur.sta.pmf_cfg.capable = true;
            cur.sta.pmf_cfg.required = false;
            esp_wifi_disconnect();
            esp_wifi_set_storage(WIFI_STORAGE_RAM);
            esp_wifi_set_config(WIFI_IF_STA, &cur);
            esp_wifi_set_storage(WIFI_STORAGE_FLASH);
            esp_wifi_connect();
        } else {
            esp_wifi_disconnect();
            esp_wifi_connect();
        }
        volatile u8* p = static_cast<volatile u8*>(static_cast<void*>(&cur));
        for (size_t i = 0u; i < sizeof(cur); ++i) {
            p[i] = 0u;
        }
    }

    void openLanWakeSocket() FL_NO_EXCEPT {
        if (!mAllowLan || !mEnableLanWake || mWakeSock >= 0) {
            return;
        }
        int fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (fd < 0) {
            return;
        }
        int reuse = 1;
        (void)::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
        int flags = ::fcntl(fd, F_GETFL, 0);
        if (flags >= 0) {
            (void)::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
        }
        struct sockaddr_in addr = {};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(fl::net::link::kLanWakePort);
        addr.sin_addr.s_addr = htonl(INADDR_ANY);
        if (::bind(fd, static_cast<struct sockaddr*>(static_cast<void*>(&addr)), sizeof(addr)) != 0) {
            ::close(fd);
            return;
        }
        mWakeSock = fd;
    }

    void closeLanWakeSocket() FL_NO_EXCEPT {
        if (mWakeSock >= 0) {
            ::close(mWakeSock);
            mWakeSock = -1;
        }
    }

    bool isRunningSlotConfirmed() const FL_NO_EXCEPT {
        if (mPendingPromotion || mPendingHashUnresolved) {
            return false;
        }
        const esp_partition_t* running = esp_ota_get_running_partition();
        if (!running) {
            return false;
        }
        const bool is_ota_slot =
            (running->type == ESP_PARTITION_TYPE_APP &&
             running->subtype >= ESP_PARTITION_SUBTYPE_APP_OTA_MIN &&
             running->subtype < ESP_PARTITION_SUBTYPE_APP_OTA_MAX);
        if (!is_ota_slot) {
            return true;
        }
        esp_ota_img_states_t ota_state = ESP_OTA_IMG_UNDEFINED;
        const esp_err_t err = esp_ota_get_state_partition(running, &ota_state);
        if (err == ESP_ERR_NOT_SUPPORTED) {
            return true;
        }
        return (err == ESP_OK && ota_state != ESP_OTA_IMG_PENDING_VERIFY);
    }

    bool verifyPrepareAuthIfKeyed(const fl::net::link::LanPrepareRequest& req) FL_NO_EXCEPT {
        if (!mNvsOpen) {
            return false;
        }
        char fkey[fl::net::link::kSha256HexLen + 1] = {};
        size_t fkey_len = sizeof(fkey);
        const esp_err_t fkey_err = nvs_get_str(mNvsHandle, "fkey", fkey, &fkey_len);
        bool authorized = false;
        if (fkey_err == ESP_ERR_NVS_NOT_FOUND) {
            authorized = true;
        } else if (fkey_err == ESP_OK &&
                   fl::net::link::isLowerHex(fkey, fl::net::link::kSha256HexLen)) {
            const i64 now_epoch = static_cast<i64>(::time(nullptr));
            if (req.has_auth && now_epoch >= fl::net::link::kRtcClockMinEpoch) {
                const i64 delta = (now_epoch >= req.timestamp)
                                      ? (now_epoch - req.timestamp)
                                      : (req.timestamp - now_epoch);
                char sign_in[128];
                const size_t sign_len = fl::net::link::buildLanPrepareSigningInput(
                    sign_in, sizeof(sign_in), req);
                char expected_hmac[fl::net::link::kSha256HexLen + 1] = {};
                if (delta <= fl::net::link::kLanPrepareMaxSkewSec && sign_len > 0 &&
                    computeHmacSha256Hex(
                        fkey, fl::net::link::kSha256HexLen, sign_in, sign_len,
                        fl::span<char, fl::net::link::kSha256HexLen + 1>(expected_hmac))) {
                    authorized = fl::net::link::constantTimeEqual(
                        expected_hmac, req.hmac_hex, fl::net::link::kSha256HexLen);
                }
                volatile char* ve = expected_hmac;
                for (size_t i = 0; i < sizeof(expected_hmac); ++i) ve[i] = '\0';
            }
        }
        volatile char* vf = fkey;
        for (size_t i = 0; i < sizeof(fkey); ++i) vf[i] = '\0';
        return authorized;
    }

    bool drainWakeWhilePreErasing() FL_NO_EXCEPT {
        if (mWakeSock < 0) {
            return false;
        }
        bool wake_seen = false;
        char buf[192];
        for (int i = 0; i < 8; ++i) {
            int got = ::recvfrom(mWakeSock, buf, sizeof(buf), MSG_DONTWAIT, nullptr, nullptr);
            if (got <= 0) {
                break;
            }
            if (fl::net::link::isValidLanWakePacket(buf, static_cast<size_t>(got),
                                                    cStrOrEmpty(mHostname))) {
                wake_seen = true;
            }
        }
        return wake_seen;
    }

    /// Pre-erase the next OTA partition in 64 KB blocks while the host compiles
    /// (FastLED#5901). Returns true if a FLINK_WAKE arrived during pre-erase so
    /// workerLoop() immediately polls the broker.
    FL_NO_INLINE bool handleLanPrepare(const fl::net::link::LanPrepareRequest& req) FL_NO_EXCEPT {
#if defined(ESP_IDF_VERSION) && defined(ESP_IDF_VERSION_VAL) && \
    (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0))
        if (!mAllowLan || !mEnableLanWake || mPreEraseDoneThisBoot ||
            !mClaimed.load() || !isRunningSlotConfirmed() || esp32_ota_slot::isBusy()) {
            return false;
        }
        if (!verifyPrepareAuthIfKeyed(req)) {
            FL_WARN("[Link] Rejected unauthenticated FLINK_PREPARE packet");
            return false;
        }
        esp32_ota_slot::ScopedSlotLock slot_lock;
        if (!slot_lock.acquired()) {
            return false;
        }
        const esp_partition_t* part = esp_ota_get_next_update_partition(nullptr);
        if (!part || part->size < kPreEraseBlockBytes) {
            return false;
        }
        // Latch once per boot so repeated LAN packets can never cause flash wear.
        mPreEraseDoneThisBoot = true;
        mPreErasedPart = nullptr;
        mPreErasedBytes = 0;
        mPreEraseGeneration = 0;

        u32 target = kDefaultPreEraseBytes;
        if (req.has_size_hint && req.size_hint > 0) {
            // Add 64 KB headroom for typical incremental sketch growth.
            const u64 padded = static_cast<u64>(req.size_hint) + kPreEraseBlockBytes;
            target = (padded > part->size) ? part->size : static_cast<u32>(padded);
        }
        target = (target + (kPreEraseBlockBytes - 1u)) & ~(kPreEraseBlockBytes - 1u);
        const u32 max_aligned = part->size & ~4095u;
        if (target > max_aligned) {
            target = max_aligned;
        }

        const u64 t0 = nowMs();
        u32 offset = 0;
        bool wake_seen = false;
        while (offset < target && !mStopRequested.load()) {
            if (drainWakeWhilePreErasing()) {
                wake_seen = true;
                break;
            }
            const u32 rem = target - offset;
            const u32 step = (rem >= kPreEraseBlockBytes)
                                 ? kPreEraseBlockBytes
                                 : (rem & ~4095u);
            if (step == 0) {
                break;
            }
            esp_err_t err = ESP_OK;
            {
                ScopedFlashGate gate(mFlashGate.get());
                err = esp_partition_erase_range(part, offset, step);
            }
            if (err != ESP_OK) {
                FL_WARN("[Link] FLINK_PREPARE erase failed at " << offset);
                break;
            }
            offset += step;
            vTaskDelay(1);
        }
        if (offset > 0) {
            mPreErasedPart = part;
            mPreErasedBytes = offset;
            mPreEraseGeneration = esp32_ota_slot::acquisitionGeneration();
            FL_WARN("[Link] Pre-erased " << offset << "B in "
                    << static_cast<u32>(nowMs() - t0)
                    << "ms (wake_interrupted=" << (wake_seen ? 1 : 0) << ")");
        }
        return wake_seen;
#else
        (void)req;
        return false;
#endif
    }

    /// Sleep up to wait_ms, waking immediately if a valid LAN UDP wake nudge
    /// arrives on port 8132 and the minimum wake rate-limit has elapsed.
    /// Also handles FLINK_PREPARE pre-erase nudges overlapped with host build.
    bool waitOrLanWake(u32 wait_ms, u64 last_poll_ms) FL_NO_EXCEPT {
        if (mWakeSock < 0) {
            vTaskDelay(pdMS_TO_TICKS(wait_ms));
            return false;
        }
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(mWakeSock, &rfds);
        struct timeval tv = {};
        tv.tv_sec = static_cast<time_t>(wait_ms / 1000u);
        tv.tv_usec = static_cast<suseconds_t>((wait_ms % 1000u) * 1000u);
        int ready = ::select(mWakeSock + 1, &rfds, nullptr, nullptr, &tv);
        if (ready < 0) {
            closeLanWakeSocket();
            vTaskDelay(pdMS_TO_TICKS(wait_ms));
            return false;
        }
        if (ready == 0 || !FD_ISSET(mWakeSock, &rfds)) {
            return false;
        }
        bool matched_wake = false;
        bool has_prepare = false;
        fl::net::link::LanPrepareRequest prepare_req;
        char buf[192];
        for (int i = 0; i < 8; ++i) {
            int got = ::recvfrom(mWakeSock, buf, sizeof(buf), MSG_DONTWAIT, nullptr, nullptr);
            if (got <= 0) {
                break;
            }
            if (fl::net::link::isValidLanWakePacket(buf, static_cast<size_t>(got),
                                                    cStrOrEmpty(mHostname))) {
                matched_wake = true;
            } else if (!has_prepare &&
                       fl::net::link::parseLanPreparePacket(
                           buf, static_cast<size_t>(got), cStrOrEmpty(mHostname),
                           prepare_req)) {
                has_prepare = true;
            }
        }
        if (has_prepare && !matched_wake) {
            if (handleLanPrepare(prepare_req)) {
                matched_wake = true;
            }
        }
        const u64 now = nowMs();
        if (matched_wake && (last_poll_ms == 0 || (now - last_poll_ms) >= kMinLanWakeGapMs)) {
            return true;
        }
        // Throttle unmatched/rate-limited UDP packets on port 8132 so LAN
        // broadcast noise can never busy-spin workerLoop() on single-core MCUs.
        const TickType_t backoff_ticks = pdMS_TO_TICKS(50);
        vTaskDelay(backoff_ticks > 0 ? backoff_ticks : 1);
        return false;
    }

    void workerLoop() FL_NO_EXCEPT {
        bool sntp_started = false;
        u8 wifi_boot_retries = 0;
        u64 last_wifi_retry_ms = nowMs();
        u64 last_sntp_retry_ms = 0;
        u64 sntp_wait_start_ms = 0;
        u64 last_poll_ms = 0;
        u8 consecutive_poll_fails = 0;

        while (!mStopRequested.load()) {
            const u64 now = nowMs();

            if (!hasIpAddress()) {
                mPollClient.reset();
                closeLanWakeSocket();
                mConnected.store(false);
                sntp_wait_start_ms = 0;
                consecutive_poll_fails = 0;
                setStatus(fl::net::link::Status::WAITING_NETWORK);
                if (mStopRequested.load()) {
                    break;
                }
                const u32 retry_wait = (wifi_boot_retries < 3u) ? kInitialWifiRetryMs : mNetworkRetryMs;
                if (mManageWifi && !esp32_wifi_sta::isPortalStaOwned() &&
                    (now - last_wifi_retry_ms) >= retry_wait) {
                    last_wifi_retry_ms = now;
                    if (wifi_boot_retries < 3u) {
                        ++wifi_boot_retries;
                    }
                    esp_wifi_connect();
                }
                vTaskDelay(pdMS_TO_TICKS(250));
                continue;
            }

            mConnected.store(true);
            wifi_boot_retries = 0;
            openLanWakeSocket();

            // If we carried wall-clock time across a soft reboot (FastLED#5900),
            // fire non-blocking background SNTP once online without blocking /poll.
            if (mNeedBgSntp && !sntp_started) {
                if (esp32_sntp::tryAcquire(mSntpRetryMs)) {
                    startSntp();
                    esp32_sntp::release(true);
                    sntp_started = true;
                    last_sntp_retry_ms = now;
                }
                mNeedBgSntp = false;
            }

            if (mUsesTls && ::time(nullptr) < kMinValidEpoch) {
                setStatus(fl::net::link::Status::SYNCING_TIME);
                if (mStopRequested.load()) {
                    break;
                }
                if (sntp_wait_start_ms == 0) {
                    sntp_wait_start_ms = now;
                }
                if (!sntp_started || (now - last_sntp_retry_ms) >= mSntpRetryMs) {
                    if (sntp_started && (now - sntp_wait_start_ms) >= mSntpRetryMs) {
                        // Signal sustained SNTP failure so WifiPortal's zombie L3
                        // watchdog can escalate instead of deadlocking forever.
                        esp32_wifi_sta::recordLinkPollHealth(false);
                        if (mManageWifi && !esp32_wifi_sta::isPortalActive() &&
                            (now - sntp_wait_start_ms) >= (static_cast<u64>(mSntpRetryMs) * 3u)) {
                            sntp_wait_start_ms = now;
                            flushStaForStandaloneRecovery();
                        }
                    }
                    if (esp32_sntp::tryAcquire(mSntpRetryMs)) {
                        startSntp();
                        esp32_sntp::release(true);
                    }
                    sntp_started = true;
                    last_sntp_retry_ms = now;
                }
                vTaskDelay(pdMS_TO_TICKS(250));
                continue;
            }
            sntp_wait_start_ms = 0;

            const u32 interval = mState.relayFallback()
                                     ? (mPollIntervalMs < 1500 ? mPollIntervalMs : 1500)
                                     : mPollIntervalMs;
            if (last_poll_ms == 0 || (now - last_poll_ms) >= interval) {
                last_poll_ms = now;
                if (mPendingHashUnresolved) {
                    resolveRunningImageIdentity();
                    if (mStopRequested.load()) {
                        break;
                    }
                }
                if (!mPendingHashUnresolved) {
                    fl::net::link::PollJob job;
                    bool transport_failed = false;
                    if (!fetchPollJob(job, &transport_failed)) {
                        if (transport_failed) {
                            if (consecutive_poll_fails < 250u) {
                                ++consecutive_poll_fails;
                            }
                            if (mManageWifi && !esp32_wifi_sta::isPortalActive() &&
                                consecutive_poll_fails >= 6u) {
                                consecutive_poll_fails = 0;
                                flushStaForStandaloneRecovery();
                            }
                        } else {
                            // HTTP response received (e.g. 401 unpaired or 5xx): L3 is alive.
                            consecutive_poll_fails = 0;
                        }
                    } else {
                        consecutive_poll_fails = 0;
                        if (!mPendingPromotion && !mPendingHashUnresolved) {
                            if (!job.has_job) {
                                mState.markIdle();
                            } else {
                                const fl::net::link::JobAction action =
                                    mState.evaluateJob(job, mAllowLan);
                                if (action == fl::net::link::JobAction::APPLY_LAN) {
                                    bool slot_busy = false;
                                    if (!applyFirmware(job, true, &slot_busy) && !slot_busy) {
                                        mState.markLanFailed(job.id);
                                    }
                                } else if (action == fl::net::link::JobAction::APPLY_RELAY) {
                                    applyFirmware(job, false);
                                }
                            }
                        }
                    }
                }
            }

            if (waitOrLanWake(250, last_poll_ms)) {
                last_poll_ms = 0;
            }
        }

        mPollClient.reset();
        closeLanWakeSocket();

        bool deferred_stop = false;
        {
            fl::lock_guard<fl::mutex> lock{mCommitMu};
            deferred_stop = mDeferredStop;
        }
        if (deferred_stop && !esp32_ota_slot::isRebootArmed()) {
            setStatusUnconditional(fl::net::link::Status::IDLE);
        }
    }

    static void workerTaskEntry(void* arg) FL_NO_EXCEPT {
        WorkerContext* raw = static_cast<WorkerContext*>(arg);
        // Adopt the worker's ownership reference and clear the bootstrap slot
        // immediately so no reference cycle exists.
        fl::shared_ptr<WorkerContext> self = fl::move(raw->mSelfKeepAlive);
        if (self) {
            self->mTaskHandle.store(xTaskGetCurrentTaskHandle());
            self->workerLoop();
            if (self->mExitSem) {
                xSemaphoreGive(self->mExitSem);
            }
            // Drop the worker's shared_ptr BEFORE vTaskDelete(nullptr) since
            // FreeRTOS does not unwind stack locals on self-deletion.
            self.reset();
        }
        vTaskDelete(nullptr);
    }

    // Bootstrap keep-alive slot: populated on caller thread before xTaskCreate,
    // immediately moved into stack-local `self` inside workerTaskEntry.
    fl::shared_ptr<WorkerContext> mSelfKeepAlive;
    fl::shared_ptr<CallbackSet> mCallbacks;
    fl::shared_ptr<LedIdleFlashGate> mFlashGate;

    nvs_handle_t mNvsHandle;
    bool mNvsOpen;
    bool mManageWifi;
    bool mUsesTls;
    bool mAllowLan;
    bool mEnableLanWake;
    bool mHasCustomRootCert;
    bool mRollbackConfirmed;
    bool mPendingPromotion;
    bool mPendingHashUnresolved;
    bool mCommitting;
    bool mDeferredStop;
    u32 mPendingJobLen;
    u32 mPollIntervalMs;
    u32 mNetworkRetryMs;
    u32 mSntpRetryMs;
    u32 mOtaYieldMs;
    int mWakeSock;
    const esp_partition_t* mPreErasedPart;
    u32 mPreErasedBytes;
    u32 mPreEraseGeneration;
    bool mPreEraseDoneThisBoot;
    bool mNeedBgSntp;
    PersistentPollClient mPollClient;

    fl::vector<char> mBaseUrl;
    fl::vector<char> mInviteCode;
    fl::vector<char> mRootCertPem;
    fl::vector<char> mNvsNamespace;
    fl::vector<char> mHostname;
    char mBearer[7 + fl::net::link::kKeyHexLen + 1];
    char mPendingJobId[fl::net::link::kJobIdHexLen + 1];
    char mPendingJobSha[fl::net::link::kSha256HexLen + 1];

    fl::net::link::LinkState mState;
    fl::mutex mCommitMu;
    SemaphoreHandle_t mExitSem;

    fl::atomic<TaskHandle_t> mTaskHandle;
    fl::atomic<bool> mTaskStarted;
    fl::atomic<bool> mStopRequested;
    fl::atomic<bool> mConnected;
    fl::atomic<bool> mClaimed;
    fl::atomic<u8> mStatus;
};

class ESP32Link : public ILink {
public:
    explicit ESP32Link(fl::shared_ptr<CallbackSet> callbacks) FL_NO_EXCEPT
        : mCallbacks(fl::move(callbacks)) {}

    ~ESP32Link() FL_NO_EXCEPT override {
        stopInternal(true);
        if (mFlashGate) {
            mFlashGate->detachListener();
            mFlashGate.reset();
        }
    }

    bool begin(const fl::net::link::Options& options) FL_NO_EXCEPT override {
        return startInternal(false, nullptr, nullptr, options);
    }

    bool beginWiFi(const char* ssid, const char* wifi_pass,
                   const fl::net::link::Options& options) FL_NO_EXCEPT override {
        return startInternal(true, ssid, wifi_pass, options);
    }

    void stop() FL_NO_EXCEPT override {
        stopInternal(false);
    }

    void poll() FL_NO_EXCEPT override {
        // Network polling and OTA transfer run in the background worker task
        // so LED animations in loop() never stall.
    }

    void onProgress(fl::function<void(size_t, size_t)> callback) FL_NO_EXCEPT override {
        if (!mCallbacks) {
            return;
        }
        fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
        mCallbacks->progress = fl::move(callback);
    }

    void onError(fl::function<void(const char*)> callback) FL_NO_EXCEPT override {
        if (!mCallbacks) {
            return;
        }
        fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
        mCallbacks->error = fl::move(callback);
    }

    void onStatus(fl::function<void(fl::net::link::Status)> callback) FL_NO_EXCEPT override {
        if (!mCallbacks) {
            return;
        }
        fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
        mCallbacks->status = fl::move(callback);
    }

    void onBeforeReboot(fl::function<void()> callback) FL_NO_EXCEPT override {
        if (!mCallbacks) {
            return;
        }
        fl::lock_guard<fl::mutex> lock{mCallbacks->mu};
        mCallbacks->before_reboot = fl::move(callback);
    }

    bool isConnected() const FL_NO_EXCEPT override {
        return mActiveWorker ? mActiveWorker->mConnected.load() : false;
    }

    bool isClaimed() const FL_NO_EXCEPT override {
        return mActiveWorker ? mActiveWorker->mClaimed.load() : false;
    }

    fl::net::link::Status status() const FL_NO_EXCEPT override {
        return mActiveWorker
                   ? static_cast<fl::net::link::Status>(mActiveWorker->mStatus.load())
                   : fl::net::link::Status::IDLE;
    }

private:
    void stopInternal(bool for_destructor) FL_NO_EXCEPT {
        fl::shared_ptr<WorkerContext> worker = mActiveWorker;
        if (!worker) {
            return;
        }
        bool committing = false;
        {
            fl::lock_guard<fl::mutex> lock{worker->mCommitMu};
            committing = worker->mCommitting;
            worker->mStopRequested.store(true);
            if (committing && !for_destructor) {
                worker->mDeferredStop = true;
            }
        }
        if (committing) {
            // Keep mActiveWorker attached during an active commit/reboot so
            // startInternal() cannot spawn a replacement worker that races
            // with the committing reboot or erases pending NVS metadata.
            // Because mStopRequested is recorded above, if boot selection
            // fails the worker exits immediately and transitions to IDLE.
            if (for_destructor) {
                mActiveWorker.reset();
            }
            return;
        }
        if (mActiveWorker.get() == worker.get()) {
            mActiveWorker.reset();
        }
        const bool on_worker_task =
            (worker->mTaskHandle.load() == xTaskGetCurrentTaskHandle());
        if (!on_worker_task && worker->mTaskStarted.load() && worker->mExitSem) {
            xSemaphoreTake(worker->mExitSem, pdMS_TO_TICKS(kStopJoinTimeoutMs));
        }
        const u8 idle = static_cast<u8>(fl::net::link::Status::IDLE);
        if (worker->mStatus.exchange(idle) != idle && mCallbacks) {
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

    bool startInternal(bool manage_wifi, const char* ssid, const char* wifi_pass,
                       const fl::net::link::Options& options) FL_NO_EXCEPT {
        // Refuse to start a replacement worker once an OTA reboot is armed so
        // the pending NVS record and selected boot partition remain intact.
        if (esp32_ota_slot::isRebootArmed()) {
            return false;
        }

        stop();

        // If a committing worker stayed attached, a reboot became armed, or a
        // synchronous IDLE callback inside stop() re-entrantly started Link,
        // abort immediately before modifying NVS or Wi-Fi settings.
        if (mActiveWorker || esp32_ota_slot::isRebootArmed()) {
            return false;
        }

        if (!mCallbacks) {
            mCallbacks = fl::make_shared<CallbackSet>();
            if (!mCallbacks) {
                return false;
            }
        }

        fl::shared_ptr<WorkerContext> ctx = fl::make_shared<WorkerContext>(mCallbacks);
        if (!ctx || !ctx->mExitSem) {
            return false;
        }
        if (!mFlashGate) {
            mFlashGate = fl::make_shared<LedIdleFlashGate>();
        }
        if (mFlashGate) {
            mFlashGate->attachListener();
            ctx->mFlashGate = mFlashGate;
        }

        const char* base = options.base_url ? options.base_url : kDefaultBaseUrl;
        if (!fl::net::link::isValidBaseUrl(base, options.allow_insecure_http)) {
            ctx->reportError("Invalid FastLED Link base URL");
            return false;
        }

        const char* nvs_ns = (options.nvs_namespace && options.nvs_namespace[0] != '\0')
                                 ? options.nvs_namespace
                                 : "fl_link";
        const bool has_custom_root =
            (options.root_cert_pem && options.root_cert_pem[0] != '\0');
        if (!copyCString(ctx->mBaseUrl, base) ||
            !copyCString(ctx->mInviteCode, options.invite_code) ||
            !copyCString(ctx->mRootCertPem, options.root_cert_pem) ||
            !copyCString(ctx->mNvsNamespace, nvs_ns) ||
            !copyCString(ctx->mHostname, options.hostname)) {
            ctx->reportError("Out of memory copying FastLED Link options");
            return false;
        }

        ctx->mManageWifi = manage_wifi;
        ctx->mUsesTls = (fl::strncmp(base, "https://", 8u) == 0);
        ctx->mHasCustomRootCert = has_custom_root;
        ctx->mAllowLan = options.allow_lan;
        ctx->mEnableLanWake = options.enable_lan_wake;
        ctx->mOtaYieldMs = options.ota_yield_ms <= 500 ? options.ota_yield_ms : 500;
        ctx->mPollIntervalMs = options.poll_interval_ms >= 1000 ? options.poll_interval_ms : 1000;
        ctx->mNetworkRetryMs = options.network_retry_ms >= 2000 ? options.network_retry_ms : 2000;
        ctx->mSntpRetryMs = options.sntp_retry_ms >= 5000 ? options.sntp_retry_ms : 5000;
        ctx->mNeedBgSntp = restoreRtcClockOnSoftReset();

        // Initialize NVS BEFORE esp_wifi_init() so pure ESP-IDF builds with
        // CONFIG_ESP_WIFI_NVS_ENABLED=y succeed on first boot.
        if (!ctx->initNvs()) {
            return false;
        }

        if (manage_wifi) {
            if (!ctx->initWifiSta(ssid, wifi_pass, options.hostname)) {
                ctx->reportError("Wi-Fi initialization failed");
                return false;
            }
        }

        // Generate boot nonce and (if needed) device key AFTER Wi-Fi/RF or
        // explicit hardware entropy is enabled.
        if (!ctx->initIdentity()) {
            return false;
        }

        // Publish the pending start BEFORE invoking user callbacks so a
        // re-entrant stop() or restart from onStatus(WAITING_NETWORK) observes
        // this start and takes ownership cleanly. If an earlier synchronous
        // callback (e.g. stop()'s IDLE or an OOM error during initIdentity())
        // already started a nested worker, do not overwrite and orphan it.
        if (mActiveWorker || esp32_ota_slot::isRebootArmed()) {
            return false;
        }
        mActiveWorker = ctx;
        ctx->setStatus(fl::net::link::Status::WAITING_NETWORK);
        if (mActiveWorker.get() != ctx.get() || ctx->mStopRequested.load() ||
            esp32_ota_slot::isRebootArmed()) {
            if (mActiveWorker.get() == ctx.get()) {
                mActiveWorker.reset();
            }
            return false;
        }

        ctx->mSelfKeepAlive = ctx;
        ctx->mTaskStarted.store(true);

        BaseType_t ok = xTaskCreate(
            WorkerContext::workerTaskEntry,
            "fl_link",
            kWorkerStackBytes,
            ctx.get(),
            kWorkerPriority,
            nullptr);
        if (ok != pdPASS) {
            ctx->mTaskStarted.store(false);
            ctx->mSelfKeepAlive.reset();
            if (ctx->mExitSem) {
                xSemaphoreGive(ctx->mExitSem);
            }
            if (mActiveWorker.get() == ctx.get()) {
                mActiveWorker.reset();
            }
            ctx->reportError("Failed to start Link worker task");
            return false;
        }

        return true;
    }

    fl::shared_ptr<CallbackSet> mCallbacks;
    fl::shared_ptr<LedIdleFlashGate> mFlashGate;
    fl::shared_ptr<WorkerContext> mActiveWorker;
};

}  // namespace

fl::shared_ptr<ILink> platform_create_link() FL_NO_EXCEPT {
    fl::shared_ptr<CallbackSet> callbacks = fl::make_shared<CallbackSet>();
    if (!callbacks) {
        return fl::shared_ptr<ILink>();
    }
    return fl::make_shared<ESP32Link>(fl::move(callbacks));
}

fl::shared_ptr<ILink> ILink::create() FL_NO_EXCEPT {
    return platform_create_link();
}

}  // namespace platforms
}  // namespace fl

#endif  // FL_LINK_HAS_PLATFORM_IMPL
