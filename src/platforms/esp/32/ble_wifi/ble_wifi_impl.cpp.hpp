// IWYU pragma: private

/// @file platforms/esp/32/ble_wifi/ble_wifi_impl.cpp.hpp
/// @brief Pure ESP-IDF NimBLE GATT Wi-Fi provisioning backend for fl::net::BleWifi.
///
/// Architectural guarantees:
///   - Zero Arduino.h dependencies (pure ESP-IDF NimBLE + esp_wifi + esp_event).
///   - Non-invasive Wi-Fi attachment: coexists cleanly when fl::net::Link or the
///     sketch already initialized Wi-Fi/NVS/event-loop. Never calls nvs_flash_erase().
///   - Zero extra FreeRTOS task: GATT & Wi-Fi callbacks enqueue into fixed-size
///     mutex-protected slots; poll() drives Wi-Fi operations on the loop thread.
///   - fl::shared_ptr<SharedState> lifetime across NimBLE host task callbacks.
///   - Anti-brick credential updates: candidate credentials are tested under
///     WIFI_STORAGE_RAM first and written to WIFI_STORAGE_FLASH only after
///     IP_EVENT_STA_GOT_IP matches the candidate SSID; timeout, auth failure,
///     or stop() restores WIFI_STORAGE_FLASH and the last verified Wi-Fi config.

#include "platforms/ble_wifi.h"

#ifdef FL_BLE_WIFI_HAS_PLATFORM_IMPL

#include "platforms/esp/32/net/wifi_sta_config.hpp"

// Pure ESP-IDF & NimBLE C headers (never include Arduino.h under src/platforms/esp/)
// IWYU pragma: begin_keep
#include <esp_event.h>
#include <esp_mac.h>
#include <esp_netif.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <nvs_flash.h>

FL_EXTERN_C_BEGIN
#include <host/ble_att.h>
#include <host/ble_gap.h>
#include <host/ble_gatt.h>
#include <host/ble_hs.h>
#include <host/ble_uuid.h>
#include <host/util/util.h>
#include <nimble/nimble_port.h>
#include <nimble/nimble_port_freertos.h>
#include <services/gap/ble_svc_gap.h>
#include <services/gatt/ble_svc_gatt.h>
FL_EXTERN_C_END
// IWYU pragma: end_keep

#include "fl/log/log.h"
#include "fl/net/ble_wifi/ble_wifi.h"
#include "fl/net/ble_wifi/protocol.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/cstring.h"
#include "fl/stl/move.h"
#include "fl/stl/mutex.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/singleton.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {

namespace {

using fl::net::ble_wifi::ControlCmd;
using fl::net::ble_wifi::CredentialTxn;
using fl::net::ble_wifi::Credentials;
using fl::net::ble_wifi::Options;
using fl::net::ble_wifi::ScanEntry;
using fl::net::ble_wifi::Snapshot;
using fl::net::ble_wifi::Status;
using fl::net::ble_wifi::TxnAction;
using fl::net::ble_wifi::formatScanJson;
using fl::net::ble_wifi::formatStatusJson;
using fl::net::ble_wifi::kScanBufCap;
using fl::net::ble_wifi::kStatusBufCap;
using fl::net::ble_wifi::parseConfigPayload;
using fl::net::ble_wifi::parseControlPayload;

constexpr u16 kMaxScanApRecords = 16u;
constexpr u32 kTxnRetryIntervalMs = 2500u;

inline u32 nowMs32() FL_NO_EXCEPT {
    return static_cast<u32>(esp_timer_get_time() / 1000LL);
}

inline void copyFixedStr(char* dst, size_t cap, const char* src) FL_NO_EXCEPT {
    if (!dst || cap == 0) return;
    if (dst == src) return;
    dst[0] = '\0';
    if (!src) return;
    const size_t n = fl::strlen(src);
    const size_t c = n < (cap - 1) ? n : (cap - 1);
    fl::memcpy(dst, src, c);
    dst[c] = '\0';
}

inline void copySsidBytes(char* dst, size_t cap, const u8* src, size_t src_cap) FL_NO_EXCEPT {
    if (!dst || cap == 0) return;
    dst[0] = '\0';
    if (!src || src_cap == 0) return;
    size_t n = 0;
    while (n < src_cap && n < (cap - 1) && src[n] != 0u) {
        dst[n] = static_cast<char>(src[n]);
        ++n;
    }
    dst[n] = '\0';
}

inline bool ssidBytesEqual(const u8* a, size_t a_cap, const u8* b, size_t b_cap) FL_NO_EXCEPT {
    char sa[33] = {};
    char sb[33] = {};
    copySsidBytes(sa, sizeof(sa), a, a_cap);
    copySsidBytes(sb, sizeof(sb), b, b_cap);
    return sa[0] != '\0' && fl::strcmp(sa, sb) == 0;
}

inline void scrubBuffer(void* buf, size_t len) FL_NO_EXCEPT {
    if (!buf || len == 0) return;
    volatile u8* p = static_cast<volatile u8*>(buf);
    for (size_t i = 0; i < len; ++i) {
        p[i] = 0u;
    }
}

inline void formatIpv4(u32 ip_addr_nbo, char* out, size_t cap) FL_NO_EXCEPT {
    if (!out || cap < 16) {
        if (out && cap > 0) out[0] = '\0';
        return;
    }
    const u8 octets[4] = {
        static_cast<u8>(ip_addr_nbo & 0xFFu),
        static_cast<u8>((ip_addr_nbo >> 8) & 0xFFu),
        static_cast<u8>((ip_addr_nbo >> 16) & 0xFFu),
        static_cast<u8>((ip_addr_nbo >> 24) & 0xFFu),
    };
    size_t pos = 0;
    for (int i = 0; i < 4; ++i) {
        if (i > 0) out[pos++] = '.';
        u8 v = octets[i];
        if (v >= 100u) {
            out[pos++] = static_cast<char>('0' + (v / 100u));
            v = static_cast<u8>(v % 100u);
            out[pos++] = static_cast<char>('0' + (v / 10u));
            out[pos++] = static_cast<char>('0' + (v % 10u));
        } else if (v >= 10u) {
            out[pos++] = static_cast<char>('0' + (v / 10u));
            out[pos++] = static_cast<char>('0' + (v % 10u));
        } else {
            out[pos++] = static_cast<char>('0' + v);
        }
    }
    out[pos] = '\0';
}

inline void formatDefaultDeviceName(char* out, size_t cap) FL_NO_EXCEPT {
    if (!out || cap < 13) {
        if (out && cap > 0) out[0] = '\0';
        return;
    }
    u8 mac[6] = {};
    if (esp_read_mac(mac, ESP_MAC_BT) != ESP_OK) {
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
    }
    static constexpr char kHex[] = "0123456789ABCDEF";
    const char prefix[] = "FastLED-";
    fl::memcpy(out, prefix, 8);
    out[8] = kHex[(mac[4] >> 4) & 0x0Fu];
    out[9] = kHex[mac[4] & 0x0Fu];
    out[10] = kHex[(mac[5] >> 4) & 0x0Fu];
    out[11] = kHex[mac[5] & 0x0Fu];
    out[12] = '\0';
}

class BleWifiSharedState;

/// Singleton holding NimBLE C callback dispatch state & mutable GATT tables.
/// Holds a fl::shared_ptr<BleWifiSharedState> so NimBLE callbacks safely retain
/// ownership for the full callback duration even if stop() / teardown races.
struct NimbleBridgeState {
    fl::shared_ptr<BleWifiSharedState> mActive;
    fl::mutex mBridgeMutex;
    u8 mOwnAddrType = 0;
    bool mNimbleSynced = false;
    u16 mStatusValHandle = 0;
    u16 mConfigValHandle = 0;
    u16 mScanValHandle = 0;
    u16 mControlValHandle = 0;
    ble_uuid128_t mSvcUuid = BLE_UUID128_INIT(FL_BLE_WIFI_SERVICE_UUID_LE);
    ble_uuid128_t mStatusUuid = BLE_UUID128_INIT(FL_BLE_WIFI_CHAR_STATUS_UUID_LE);
    ble_uuid128_t mConfigUuid = BLE_UUID128_INIT(FL_BLE_WIFI_CHAR_CONFIG_UUID_LE);
    ble_uuid128_t mScanUuid = BLE_UUID128_INIT(FL_BLE_WIFI_CHAR_SCAN_UUID_LE);
    ble_uuid128_t mControlUuid = BLE_UUID128_INIT(FL_BLE_WIFI_CHAR_CONTROL_UUID_LE);
    struct ble_gatt_chr_def mChars[5] = {};
    struct ble_gatt_svc_def mSvcs[2] = {};
};

inline NimbleBridgeState& nimbleBridge() FL_NO_EXCEPT {
    return fl::Singleton<NimbleBridgeState>::instance();
}

int fl_ble_wifi_gatt_access_cb(u16 conn_handle, u16 attr_handle,
                               struct ble_gatt_access_ctxt* ctxt,
                               void* arg) FL_NO_EXCEPT;
int fl_ble_wifi_gap_event_cb(struct ble_gap_event* event, void* arg) FL_NO_EXCEPT;
void fl_ble_wifi_on_sync() FL_NO_EXCEPT;
void fl_ble_wifi_on_reset(int reason) FL_NO_EXCEPT;
void fl_ble_wifi_host_task(void* param) FL_NO_EXCEPT;

/// Ref-counted state shared safely between Esp32BleWifiImpl (loop thread),
/// NimBLE callbacks (NimBLE host task), and esp_event callbacks (sys_evt task).
class BleWifiSharedState {
  public:
    BleWifiSharedState() FL_NO_EXCEPT = default;

    mutable fl::mutex mMutex;
    bool mActive = false;
    bool mAutoAdvertise = true;
    bool mPermissive = true;
    bool mRollbackOnFailure = true;
    bool mReconnectAfterScan = false;
    u32 mConnectTimeoutMs = 15000u;
    u32 mLastTxnRetryMs = 0u;
    bool mTxnNeedsReconnect = false;
    u16 mConnHandle = BLE_HS_CONN_HANDLE_NONE;
    bool mStatusNotifyEnabled = false;
    bool mScanNotifyEnabled = false;

    char mDeviceName[29] = {};
    char mStatusJson[kStatusBufCap] = {};
    char mScanJson[kScanBufCap] = {};

    Snapshot mSnapshot;
    CredentialTxn mTxn;

    bool mHadPrevWifiCfg = false;
    wifi_config_t mPrevWifiCfg = {};
    wifi_config_t mCandWifiCfg = {};

    esp_netif_t* mStaNetif = nullptr;
    esp_event_handler_instance_t mWifiEventInst = nullptr;
    esp_event_handler_instance_t mIpEventInst = nullptr;

    // Pending slots filled by callbacks, drained by poll()
    bool mPendingConfig = false;
    char mPendingConfigBuf[256] = {};
    size_t mPendingConfigLen = 0;

    bool mPendingControl = false;
    char mPendingControlBuf[128] = {};
    size_t mPendingControlLen = 0;

    bool mPendingScan = false;
    bool mPendingGotIp = false;
    u32 mPendingIpAddr = 0;
    bool mPendingDisconnect = false;
    u8 mPendingDisconnectReason = 0;
    bool mPendingScanDone = false;

    bool mPendingStatusNotify = false;
    bool mPendingScanNotify = false;
    bool mStatusDirty = false;
    bool mSavedSsidDirty = false;
    char mSavedSsid[33] = {};

    fl::net::BleWifi::StatusCallback mOnStatus;
    fl::net::BleWifi::CredentialsSavedCallback mOnCredentialsSaved;

    void refreshStatusJsonLocked() FL_NO_EXCEPT {
        formatStatusJson(mSnapshot, mStatusJson, sizeof(mStatusJson));
    }

    int onGattAccess(u16 attr_handle, struct ble_gatt_access_ctxt* ctxt) FL_NO_EXCEPT {
        auto& br = nimbleBridge();
        u16 status_h = 0;
        u16 config_h = 0;
        u16 scan_h = 0;
        u16 control_h = 0;
        {
            fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
            status_h = br.mStatusValHandle;
            config_h = br.mConfigValHandle;
            scan_h = br.mScanValHandle;
            control_h = br.mControlValHandle;
        }

        if (attr_handle == status_h) {
            if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
                char local[kStatusBufCap] = {};
                size_t n = 0;
                {
                    fl::unique_lock<fl::mutex> lock{mMutex};
                    refreshStatusJsonLocked();
                    n = fl::strlen(mStatusJson);
                    fl::memcpy(local, mStatusJson, n + 1);
                }
                int rc = os_mbuf_append(ctxt->om, local, static_cast<u16>(n));
                return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
            }
            return BLE_ATT_ERR_UNLIKELY;
        }

        if (attr_handle == scan_h) {
            if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
                char local[kScanBufCap] = {};
                size_t n = 0;
                {
                    fl::unique_lock<fl::mutex> lock{mMutex};
                    n = fl::strlen(mScanJson);
                    fl::memcpy(local, mScanJson, n + 1);
                }
                int rc = os_mbuf_append(ctxt->om, local, static_cast<u16>(n));
                return rc == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
            }
            if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
                fl::unique_lock<fl::mutex> lock{mMutex};
                mPendingScan = true;
                return 0;
            }
            return BLE_ATT_ERR_UNLIKELY;
        }

        if (attr_handle == config_h) {
            if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
                u16 len = OS_MBUF_PKTLEN(ctxt->om);
                if (len == 0 || len >= sizeof(mPendingConfigBuf)) {
                    return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
                }
                char tmp[256] = {};
                u16 copied = 0;
                if (ble_hs_mbuf_to_flat(ctxt->om, tmp, len, &copied) != 0) {
                    scrubBuffer(tmp, sizeof(tmp));
                    return BLE_ATT_ERR_UNLIKELY;
                }
                {
                    fl::unique_lock<fl::mutex> lock{mMutex};
                    fl::memcpy(mPendingConfigBuf, tmp, copied);
                    mPendingConfigBuf[copied] = '\0';
                    mPendingConfigLen = copied;
                    mPendingConfig = true;
                }
                scrubBuffer(tmp, sizeof(tmp));
                return 0;
            }
            return BLE_ATT_ERR_UNLIKELY;
        }

        if (attr_handle == control_h) {
            if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
                u16 len = OS_MBUF_PKTLEN(ctxt->om);
                if (len == 0 || len >= sizeof(mPendingControlBuf)) {
                    return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
                }
                char tmp[128] = {};
                u16 copied = 0;
                if (ble_hs_mbuf_to_flat(ctxt->om, tmp, len, &copied) != 0) {
                    return BLE_ATT_ERR_UNLIKELY;
                }
                fl::unique_lock<fl::mutex> lock{mMutex};
                fl::memcpy(mPendingControlBuf, tmp, copied);
                mPendingControlBuf[copied] = '\0';
                mPendingControlLen = copied;
                mPendingControl = true;
                return 0;
            }
            return BLE_ATT_ERR_UNLIKELY;
        }

        return BLE_ATT_ERR_UNLIKELY;
    }

    int onGapEvent(struct ble_gap_event* event) FL_NO_EXCEPT {
        switch (event->type) {
            case BLE_GAP_EVENT_CONNECT:
                if (event->connect.status == 0) {
                    fl::unique_lock<fl::mutex> lock{mMutex};
                    mConnHandle = event->connect.conn_handle;
                    mStatusNotifyEnabled = false;
                    mScanNotifyEnabled = false;
                    mSnapshot.mBleConnected = true;
                    if (!mSnapshot.mWifiConnected && !mTxn.isActive() &&
                        mSnapshot.mStatus != Status::ROLLED_BACK) {
                        mSnapshot.mStatus = Status::CONNECTED_BLE;
                    }
                    refreshStatusJsonLocked();
                    mStatusDirty = true;
                } else {
                    bool should_adv = false;
                    {
                        fl::unique_lock<fl::mutex> lock{mMutex};
                        should_adv = mActive && mAutoAdvertise;
                    }
                    if (should_adv) {
                        startAdvertising();
                    }
                }
                return 0;

            case BLE_GAP_EVENT_DISCONNECT: {
                bool should_adv = false;
                {
                    fl::unique_lock<fl::mutex> lock{mMutex};
                    mConnHandle = BLE_HS_CONN_HANDLE_NONE;
                    mStatusNotifyEnabled = false;
                    mScanNotifyEnabled = false;
                    mSnapshot.mBleConnected = false;
                    if (!mSnapshot.mWifiConnected && !mTxn.isActive() &&
                        mSnapshot.mStatus != Status::ROLLED_BACK) {
                        mSnapshot.mStatus = Status::ADVERTISING;
                    }
                    refreshStatusJsonLocked();
                    mStatusDirty = true;
                    should_adv = mActive && mAutoAdvertise;
                }
                if (should_adv) {
                    startAdvertising();
                }
                return 0;
            }

            case BLE_GAP_EVENT_ADV_COMPLETE: {
                bool should_adv = false;
                {
                    fl::unique_lock<fl::mutex> lock{mMutex};
                    should_adv = mActive && mAutoAdvertise && !mSnapshot.mBleConnected;
                }
                if (should_adv) {
                    startAdvertising();
                }
                return 0;
            }

            case BLE_GAP_EVENT_SUBSCRIBE: {
                auto& br = nimbleBridge();
                u16 status_h = 0;
                u16 scan_h = 0;
                {
                    fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
                    status_h = br.mStatusValHandle;
                    scan_h = br.mScanValHandle;
                }
                fl::unique_lock<fl::mutex> lock{mMutex};
                if (event->subscribe.attr_handle == status_h) {
                    mStatusNotifyEnabled = (event->subscribe.cur_notify != 0);
                    if (mStatusNotifyEnabled) {
                        mPendingStatusNotify = true;
                    }
                } else if (event->subscribe.attr_handle == scan_h) {
                    mScanNotifyEnabled = (event->subscribe.cur_notify != 0);
                    if (mScanNotifyEnabled) {
                        mPendingScanNotify = true;
                    }
                }
                return 0;
            }

            default:
                return 0;
        }
    }

    void onNimbleSync() FL_NO_EXCEPT {
        auto& br = nimbleBridge();
        ble_hs_util_ensure_addr(0);
        u8 addr_type = 0;
        int rc = ble_hs_id_infer_auto(0, &addr_type);
        if (rc != 0) {
            FL_WARN("[BleWifi] ble_hs_id_infer_auto failed rc=" << rc);
            return;
        }
        {
            fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
            br.mOwnAddrType = addr_type;
            br.mNimbleSynced = true;
        }
        bool should_adv = false;
        {
            fl::unique_lock<fl::mutex> lock{mMutex};
            should_adv = mActive && mAutoAdvertise;
        }
        if (should_adv) {
            startAdvertising();
        }
    }

    void startAdvertising() FL_NO_EXCEPT {
        auto& br = nimbleBridge();
        u8 own_addr_type = 0;
        bool synced = false;
        {
            fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
            synced = br.mNimbleSynced;
            own_addr_type = br.mOwnAddrType;
        }
        if (!synced) {
            return;
        }

        // Primary ADV packet (<= 31 bytes): Flags (3B) + 128-bit Service UUID (18B) = 21B
        struct ble_hs_adv_fields fields;
        fl::memset(&fields, 0, sizeof(fields));
        fields.flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP;
        fields.uuids128 = &br.mSvcUuid;
        fields.num_uuids128 = 1;
        fields.uuids128_is_complete = 1;

        int rc = ble_gap_adv_set_fields(&fields);
        if (rc != 0) {
            FL_WARN("[BleWifi] adv_set_fields failed rc=" << rc);
            return;
        }

        // Scan response packet (<= 31 bytes): Complete Local Name (<= 28B)
        u8 name_copy[29] = {};
        u8 name_len = 0;
        {
            fl::unique_lock<fl::mutex> lock{mMutex};
            const size_t raw_len = fl::strlen(mDeviceName);
            const size_t n = raw_len < 28u ? raw_len : 28u;
            fl::memcpy(name_copy, mDeviceName, n);
            name_len = static_cast<u8>(n);
        }
        struct ble_hs_adv_fields rsp_fields;
        fl::memset(&rsp_fields, 0, sizeof(rsp_fields));
        rsp_fields.name = name_copy;
        rsp_fields.name_len = name_len;
        rsp_fields.name_is_complete = 1;

        rc = ble_gap_adv_rsp_set_fields(&rsp_fields);
        if (rc != 0) {
            FL_WARN("[BleWifi] adv_rsp_set_fields failed rc=" << rc);
            return;
        }

        struct ble_gap_adv_params adv_params;
        fl::memset(&adv_params, 0, sizeof(adv_params));
        adv_params.conn_mode = BLE_GAP_CONN_MODE_UND;
        adv_params.disc_mode = BLE_GAP_DISC_MODE_GEN;

        rc = ble_gap_adv_start(own_addr_type, nullptr, BLE_HS_FOREVER,
                               &adv_params, fl_ble_wifi_gap_event_cb, nullptr);
        if (rc != 0 && rc != BLE_HS_EALREADY) {
            FL_WARN("[BleWifi] adv_start failed rc=" << rc);
        }
    }

    static void onWifiOrIpEvent(void* arg, esp_event_base_t base,
                                i32 event_id, void* event_data) FL_NO_EXCEPT {
        auto* self = static_cast<BleWifiSharedState*>(arg);
        if (!self) return;

        if (base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP && event_data) {
            const auto* ev = static_cast<const ip_event_got_ip_t*>(event_data);
            fl::unique_lock<fl::mutex> lock{self->mMutex};
            self->mPendingIpAddr = ev->ip_info.ip.addr;
            self->mPendingGotIp = true;
            // Clear any earlier disconnect so poll() never wipes a fresh IP
            self->mPendingDisconnect = false;
        } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
            u8 reason = 0;
            if (event_data) {
                const auto* ev = static_cast<const wifi_event_sta_disconnected_t*>(event_data);
                reason = ev->reason;
            }
            fl::unique_lock<fl::mutex> lock{self->mMutex};
            self->mPendingDisconnectReason = reason;
            self->mPendingDisconnect = true;
            // Clear any stale pre-disconnect GOT_IP
            self->mPendingGotIp = false;
        } else if (base == WIFI_EVENT && event_id == WIFI_EVENT_SCAN_DONE) {
            fl::unique_lock<fl::mutex> lock{self->mMutex};
            self->mPendingScanDone = true;
        }
    }
};

class Esp32BleWifiImpl : public IBleWifi {
  public:
    Esp32BleWifiImpl() FL_NO_EXCEPT : mState(fl::make_shared<BleWifiSharedState>()) {}

    ~Esp32BleWifiImpl() FL_NO_EXCEPT override {
        stop();
    }

    bool begin(const Options& options) FL_NO_EXCEPT override {
        stop();

        if (!mState) {
            mState = fl::make_shared<BleWifiSharedState>();
        }
        auto st = mState;
        if (!st) return false;

        {
            fl::unique_lock<fl::mutex> lock{st->mMutex};
            st->mConnectTimeoutMs = options.connect_timeout_ms >= 3000u
                                        ? options.connect_timeout_ms
                                        : 15000u;
            st->mAutoAdvertise = options.auto_advertise;
            st->mPermissive = options.permissive;
            st->mRollbackOnFailure = options.rollback_on_failure;
            st->mReconnectAfterScan = false;
            st->mConnHandle = BLE_HS_CONN_HANDLE_NONE;
            st->mStatusNotifyEnabled = false;
            st->mScanNotifyEnabled = false;
            st->mSnapshot = Snapshot{};
            st->mPendingConfig = false;
            st->mPendingScan = false;
            st->mPendingControl = false;
            st->mPendingGotIp = false;
            st->mPendingDisconnect = false;
            st->mPendingScanDone = false;
            st->mPendingStatusNotify = false;
            st->mPendingScanNotify = false;
            st->mStatusDirty = false;
            st->mSavedSsidDirty = false;
            st->mHadPrevWifiCfg = false;
            fl::memset(&st->mPrevWifiCfg, 0, sizeof(st->mPrevWifiCfg));
            fl::memset(&st->mCandWifiCfg, 0, sizeof(st->mCandWifiCfg));
            scrubBuffer(st->mPendingConfigBuf, sizeof(st->mPendingConfigBuf));
            st->mTxn.cancel();
            if (options.device_name && options.device_name[0] != '\0') {
                copyFixedStr(st->mDeviceName, sizeof(st->mDeviceName), options.device_name);
            } else {
                formatDefaultDeviceName(st->mDeviceName, sizeof(st->mDeviceName));
            }
            copyFixedStr(st->mScanJson, sizeof(st->mScanJson), "{\"scanning\":0,\"nets\":[]}");
            st->refreshStatusJsonLocked();
        }

        if (!ensureWifiReady(*st)) {
            FL_WARN("[BleWifi] Wi-Fi/event-loop attach failed");
            return false;
        }

        if (!registerEventHandlers(*st)) {
            FL_WARN("[BleWifi] event handler registration failed");
            return false;
        }

        // Capture any already-active STA connection (e.g. Link connected first)
        syncInitialWifiState(*st);

        // Mark active BEFORE starting the NimBLE host task so onNimbleSync()
        // never races ahead of begin() and skips startAdvertising().
        {
            fl::unique_lock<fl::mutex> lock{st->mMutex};
            st->mActive = true;
            if (!st->mSnapshot.mWifiConnected) {
                st->mSnapshot.mStatus = Status::ADVERTISING;
            }
            st->refreshStatusJsonLocked();
        }

        if (!startNimble(st)) {
            FL_WARN("[BleWifi] NimBLE init failed");
            {
                fl::unique_lock<fl::mutex> lock{st->mMutex};
                st->mActive = false;
                st->mSnapshot.mStatus = Status::IDLE;
                st->refreshStatusJsonLocked();
            }
            unregisterEventHandlers(*st);
            return false;
        }

        FL_DBG("[BleWifi] started advertising as " << st->mDeviceName);
        return true;
    }

    void stop() FL_NO_EXCEPT override {
        auto st = mState;
        if (!st) return;

        bool was_active = false;
        bool had_active_txn = false;
        bool rollback_on_stop = false;
        wifi_config_t prev_cfg = {};
        {
            fl::unique_lock<fl::mutex> lock{st->mMutex};
            was_active = st->mActive;
            had_active_txn = st->mTxn.isActive();
            rollback_on_stop = had_active_txn && st->mRollbackOnFailure && st->mHadPrevWifiCfg;
            if (rollback_on_stop) {
                prev_cfg = st->mPrevWifiCfg;
            }
            st->mActive = false;
            st->mTxn.cancel();
            scrubBuffer(st->mPendingConfigBuf, sizeof(st->mPendingConfigBuf));
            st->mPendingConfig = false;
            st->mPendingConfigLen = 0;
        }
        if (!was_active) {
            return;
        }

        // Never leave global Wi-Fi storage stuck in WIFI_STORAGE_RAM on stop()
        if (had_active_txn) {
            esp_wifi_set_storage(WIFI_STORAGE_FLASH);
            if (rollback_on_stop) {
                esp_wifi_disconnect();
                esp_wifi_set_config(WIFI_IF_STA, &prev_cfg);
                esp_wifi_connect();
            }
        }

        unregisterEventHandlers(*st);
        stopNimble(st);

        {
            fl::unique_lock<fl::mutex> lock{st->mMutex};
            st->mConnHandle = BLE_HS_CONN_HANDLE_NONE;
            st->mStatusNotifyEnabled = false;
            st->mScanNotifyEnabled = false;
            st->mSnapshot.mBleConnected = false;
            st->mSnapshot.mTestingCredentials = false;
            st->mSnapshot.mScanning = false;
            st->mSnapshot.mStatus = Status::IDLE;
            st->refreshStatusJsonLocked();
        }
    }

    void poll() FL_NO_EXCEPT override {
        auto st = mState;
        if (!st || !isActive()) {
            return;
        }

        bool got_ip = false;
        u32 got_ip_addr = 0;
        bool had_disconnect = false;
        u8 disc_reason = 0;
        bool scan_done = false;

        bool has_cfg = false;
        char cfg_buf[256] = {};
        size_t cfg_len = 0;

        bool has_ctrl = false;
        char ctrl_buf[128] = {};
        size_t ctrl_len = 0;

        bool req_scan = false;

        {
            fl::unique_lock<fl::mutex> lock{st->mMutex};
            if (st->mPendingGotIp) {
                got_ip = true;
                got_ip_addr = st->mPendingIpAddr;
                st->mPendingGotIp = false;
            }
            if (st->mPendingDisconnect) {
                had_disconnect = true;
                disc_reason = st->mPendingDisconnectReason;
                st->mPendingDisconnect = false;
            }
            if (st->mPendingScanDone) {
                scan_done = true;
                st->mPendingScanDone = false;
            }
            if (st->mPendingConfig) {
                has_cfg = true;
                cfg_len = st->mPendingConfigLen;
                fl::memcpy(cfg_buf, st->mPendingConfigBuf, cfg_len);
                scrubBuffer(st->mPendingConfigBuf, sizeof(st->mPendingConfigBuf));
                st->mPendingConfigLen = 0;
                st->mPendingConfig = false;
            }
            if (st->mPendingControl) {
                has_ctrl = true;
                ctrl_len = st->mPendingControlLen;
                fl::memcpy(ctrl_buf, st->mPendingControlBuf, ctrl_len);
                st->mPendingControl = false;
            }
            if (st->mPendingScan) {
                req_scan = true;
                st->mPendingScan = false;
            }
        }

        if (got_ip) {
            handleGotIp(*st, got_ip_addr);
        }
        if (had_disconnect) {
            handleDisconnect(*st, disc_reason);
        }
        if (scan_done) {
            handleScanDone(*st);
        }
        if (has_ctrl) {
            const ControlCmd cmd = parseControlPayload(ctrl_buf, ctrl_len);
            if (cmd == ControlCmd::SCAN) {
                req_scan = true;
            } else if (cmd == ControlCmd::STATUS) {
                pushStatusNotify(*st);
            } else if (cmd == ControlCmd::RECONNECT) {
                esp_wifi_connect();
            }
        }
        if (req_scan) {
            startWifiScan(*st);
        }
        if (has_cfg) {
            handleConfigWrite(*st, cfg_buf, cfg_len);
            scrubBuffer(cfg_buf, sizeof(cfg_buf));
        }

        pollCredentialTxn(*st);
        flushNotificationsAndCallbacks(*st);
    }

    bool isActive() const FL_NO_EXCEPT override {
        auto st = mState;
        if (!st) return false;
        fl::unique_lock<fl::mutex> lock{st->mMutex};
        return st->mActive;
    }

    bool isBleConnected() const FL_NO_EXCEPT override {
        auto st = mState;
        if (!st) return false;
        fl::unique_lock<fl::mutex> lock{st->mMutex};
        return st->mSnapshot.mBleConnected;
    }

    bool isWifiConnected() const FL_NO_EXCEPT override {
        auto st = mState;
        if (!st) return false;
        fl::unique_lock<fl::mutex> lock{st->mMutex};
        return st->mSnapshot.mWifiConnected;
    }

    Status status() const FL_NO_EXCEPT override {
        auto st = mState;
        if (!st) return Status::IDLE;
        fl::unique_lock<fl::mutex> lock{st->mMutex};
        return st->mSnapshot.mStatus;
    }

    Snapshot snapshot() const FL_NO_EXCEPT override {
        auto st = mState;
        if (!st) return Snapshot{};
        fl::unique_lock<fl::mutex> lock{st->mMutex};
        return st->mSnapshot;
    }

    void onStatus(fl::net::BleWifi::StatusCallback cb) FL_NO_EXCEPT override {
        auto st = mState;
        if (!st) return;
        fl::unique_lock<fl::mutex> lock{st->mMutex};
        st->mOnStatus = fl::move(cb);
    }

    void onCredentialsSaved(fl::net::BleWifi::CredentialsSavedCallback cb) FL_NO_EXCEPT override {
        auto st = mState;
        if (!st) return;
        fl::unique_lock<fl::mutex> lock{st->mMutex};
        st->mOnCredentialsSaved = fl::move(cb);
    }

  private:
    bool ensureWifiReady(BleWifiSharedState& st) FL_NO_EXCEPT {
        // Initialize NVS gently; NEVER call nvs_flash_erase()!
        esp_err_t err = nvs_flash_init();
        if (err != ESP_OK) {
            FL_WARN("[BleWifi] nvs_flash_init err=" << static_cast<i32>(err));
        }

        err = esp_netif_init();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }

        err = esp_event_loop_create_default();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }

        esp_netif_t* sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
        if (!sta) {
            sta = esp_netif_create_default_wifi_sta();
        }
        if (!sta) {
            return false;
        }
        st.mStaNetif = sta;

        wifi_mode_t mode = WIFI_MODE_NULL;
        if (esp_wifi_get_mode(&mode) != ESP_OK) {
            wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
            err = esp_wifi_init(&cfg);
            if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
                return false;
            }
            if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {
                return false;
            }
        } else if (mode == WIFI_MODE_NULL) {
            if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {
                return false;
            }
        } else if (mode == WIFI_MODE_AP) {
            if (esp_wifi_set_mode(WIFI_MODE_APSTA) != ESP_OK) {
                return false;
            }
        }

        // Idempotent when Wi-Fi is already started
        err = esp_wifi_start();
        if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
            return false;
        }
        return true;
    }

    bool registerEventHandlers(BleWifiSharedState& st) FL_NO_EXCEPT {
        if (esp_event_handler_instance_register(
                WIFI_EVENT, ESP_EVENT_ANY_ID, &BleWifiSharedState::onWifiOrIpEvent,
                &st, &st.mWifiEventInst) != ESP_OK) {
            return false;
        }
        if (esp_event_handler_instance_register(
                IP_EVENT, IP_EVENT_STA_GOT_IP, &BleWifiSharedState::onWifiOrIpEvent,
                &st, &st.mIpEventInst) != ESP_OK) {
            esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, st.mWifiEventInst);
            st.mWifiEventInst = nullptr;
            return false;
        }
        return true;
    }

    void unregisterEventHandlers(BleWifiSharedState& st) FL_NO_EXCEPT {
        if (st.mWifiEventInst) {
            esp_event_handler_instance_unregister(WIFI_EVENT, ESP_EVENT_ANY_ID, st.mWifiEventInst);
            st.mWifiEventInst = nullptr;
        }
        if (st.mIpEventInst) {
            esp_event_handler_instance_unregister(IP_EVENT, IP_EVENT_STA_GOT_IP, st.mIpEventInst);
            st.mIpEventInst = nullptr;
        }
    }

    void syncInitialWifiState(BleWifiSharedState& st) FL_NO_EXCEPT {
        wifi_ap_record_t ap = {};
        const bool associated = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);
        esp_netif_ip_info_t ip_info = {};
        const bool has_ip = st.mStaNetif &&
                            (esp_netif_get_ip_info(st.mStaNetif, &ip_info) == ESP_OK) &&
                            (ip_info.ip.addr != 0u);

        wifi_config_t cfg = {};
        const bool has_cfg = (esp_wifi_get_config(WIFI_IF_STA, &cfg) == ESP_OK);

        fl::unique_lock<fl::mutex> lock{st.mMutex};
        if (associated && has_ip) {
            st.mSnapshot.mWifiConnected = true;
            st.mSnapshot.mStatus = Status::WIFI_CONNECTED;
            st.mSnapshot.mRssi = ap.rssi;
            copySsidBytes(st.mSnapshot.mSsid, sizeof(st.mSnapshot.mSsid),
                          ap.ssid, sizeof(ap.ssid));
            formatIpv4(ip_info.ip.addr, st.mSnapshot.mIp, sizeof(st.mSnapshot.mIp));
        } else if (has_cfg && cfg.sta.ssid[0] != '\0') {
            copySsidBytes(st.mSnapshot.mSsid, sizeof(st.mSnapshot.mSsid),
                          cfg.sta.ssid, sizeof(cfg.sta.ssid));
        }
        st.refreshStatusJsonLocked();
    }

    bool startNimble(const fl::shared_ptr<BleWifiSharedState>& st) FL_NO_EXCEPT {
        auto& br = nimbleBridge();
        {
            fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
            if (br.mActive && br.mActive.get() != st.get()) {
                FL_WARN("[BleWifi] another BleWifi instance is already active");
                return false;
            }
            br.mActive = st;
            br.mNimbleSynced = false;
        }

        // NimBLE initialization enables the controller; coexistence needs modem sleep.
        esp_err_t ret = esp_wifi_set_ps(WIFI_PS_MIN_MODEM);
        if (ret == ESP_OK) {
            ret = nimble_port_init();
        }
        if (ret != ESP_OK) {
            FL_WARN("[BleWifi] nimble_port_init failed err=" << static_cast<i32>(ret));
            fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
            if (br.mActive.get() == st.get()) {
                br.mActive.reset();
            }
            return false;
        }

        ble_hs_cfg.sync_cb = fl_ble_wifi_on_sync;
        ble_hs_cfg.reset_cb = fl_ble_wifi_on_reset;
        if (st->mPermissive) {
            ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
            ble_hs_cfg.sm_bonding = 0;
            ble_hs_cfg.sm_mitm = 0;
            ble_hs_cfg.sm_sc = 0;
        } else {
            ble_hs_cfg.sm_io_cap = BLE_SM_IO_CAP_NO_IO;
            ble_hs_cfg.sm_bonding = 1;
            ble_hs_cfg.sm_mitm = 0;
            ble_hs_cfg.sm_sc = 1;
        }

        ble_att_set_preferred_mtu(512);
        ble_svc_gap_init();
        ble_svc_gatt_init();

        const u16 write_enc = st->mPermissive ? 0u : BLE_GATT_CHR_F_WRITE_ENC;
        const u16 read_enc = st->mPermissive ? 0u : BLE_GATT_CHR_F_READ_ENC;

        fl::memset(br.mChars, 0, sizeof(br.mChars));
        fl::memset(br.mSvcs, 0, sizeof(br.mSvcs));

        // 0: STATUS (Read + Notify)
        br.mChars[0].uuid = &br.mStatusUuid.u;
        br.mChars[0].access_cb = fl_ble_wifi_gatt_access_cb;
        br.mChars[0].flags = static_cast<ble_gatt_chr_flags>(
            BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY | read_enc);
        br.mChars[0].val_handle = &br.mStatusValHandle;

        // 1: CONFIG (Write + WriteNoRsp)
        br.mChars[1].uuid = &br.mConfigUuid.u;
        br.mChars[1].access_cb = fl_ble_wifi_gatt_access_cb;
        br.mChars[1].flags = static_cast<ble_gatt_chr_flags>(
            BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | write_enc);
        br.mChars[1].val_handle = &br.mConfigValHandle;

        // 2: SCAN (Read + Notify + Write + WriteNoRsp)
        br.mChars[2].uuid = &br.mScanUuid.u;
        br.mChars[2].access_cb = fl_ble_wifi_gatt_access_cb;
        br.mChars[2].flags = static_cast<ble_gatt_chr_flags>(
            BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_NOTIFY |
            BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | read_enc | write_enc);
        br.mChars[2].val_handle = &br.mScanValHandle;

        // 3: CONTROL (Write + WriteNoRsp)
        br.mChars[3].uuid = &br.mControlUuid.u;
        br.mChars[3].access_cb = fl_ble_wifi_gatt_access_cb;
        br.mChars[3].flags = static_cast<ble_gatt_chr_flags>(
            BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | write_enc);
        br.mChars[3].val_handle = &br.mControlValHandle;

        br.mSvcs[0].type = BLE_GATT_SVC_TYPE_PRIMARY;
        br.mSvcs[0].uuid = &br.mSvcUuid.u;
        br.mSvcs[0].characteristics = br.mChars;

        int rc = ble_gatts_count_cfg(br.mSvcs);
        if (rc != 0) {
            FL_WARN("[BleWifi] ble_gatts_count_cfg failed rc=" << rc);
            nimble_port_deinit();
            fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
            if (br.mActive.get() == st.get()) br.mActive.reset();
            return false;
        }
        rc = ble_gatts_add_svcs(br.mSvcs);
        if (rc != 0) {
            FL_WARN("[BleWifi] ble_gatts_add_svcs failed rc=" << rc);
            nimble_port_deinit();
            fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
            if (br.mActive.get() == st.get()) br.mActive.reset();
            return false;
        }

        ble_svc_gap_device_name_set(st->mDeviceName);
        nimble_port_freertos_init(fl_ble_wifi_host_task);
        return true;
    }

    void stopNimble(const fl::shared_ptr<BleWifiSharedState>& st) FL_NO_EXCEPT {
        ble_gap_adv_stop();
        int stop_rc = nimble_port_stop();
        if (stop_rc == 0) {
            nimble_port_deinit();
        } else {
            FL_WARN("[BleWifi] nimble_port_stop failed rc=" << stop_rc);
        }
        auto& br = nimbleBridge();
        fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
        if (br.mActive.get() == st.get()) {
            br.mActive.reset();
        }
        br.mNimbleSynced = false;
    }

    void handleConfigWrite(BleWifiSharedState& st, const char* body, size_t len) FL_NO_EXCEPT {
        Credentials creds;
        if (!parseConfigPayload(body, len, creds)) {
            FL_WARN("[BleWifi] rejected malformed CONFIG payload (len=" << len << ")");
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            copyFixedStr(st.mSnapshot.mLastError, sizeof(st.mSnapshot.mLastError), "invalid_config");
            st.refreshStatusJsonLocked();
            st.mPendingStatusNotify = true;
            st.mStatusDirty = true;
            return;
        }

        // Security hygiene: never log plaintext Wi-Fi password
        FL_DBG("[BleWifi] testing candidate SSID=\"" << creds.mSsid
               << "\" pass_len=" << fl::strlen(creds.mPassword));

        // Stop any in-flight scan cleanly before switching STA credentials
        bool was_scanning = false;
        bool already_testing = false;
        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            was_scanning = st.mSnapshot.mScanning;
            already_testing = st.mTxn.isActive();
            if (was_scanning) {
                st.mSnapshot.mScanning = false;
                st.mReconnectAfterScan = false;
            }
        }
        if (was_scanning) {
            esp_wifi_scan_stop();
        }

        // Anti-brick invariant: ONLY snapshot mPrevWifiCfg when NO RAM test is
        // currently active; otherwise preserve the original verified flash config!
        if (!already_testing) {
            wifi_config_t prev_cfg = {};
            bool had_prev = false;
            if (esp_wifi_get_config(WIFI_IF_STA, &prev_cfg) == ESP_OK &&
                prev_cfg.sta.ssid[0] != '\0') {
                had_prev = true;
            }
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            st.mPrevWifiCfg = prev_cfg;
            st.mHadPrevWifiCfg = had_prev;
        }

        // Build candidate wifi_config_t
        wifi_config_t cand_cfg = {};
        preferStrongestWifiAp(cand_cfg.sta);
        const size_t slen = fl::strlen(creds.mSsid);
        const size_t plen = fl::strlen(creds.mPassword);
        fl::memcpy(cand_cfg.sta.ssid, creds.mSsid,
                   slen < sizeof(cand_cfg.sta.ssid) ? slen : sizeof(cand_cfg.sta.ssid));
        if (plen > 0) {
            fl::memcpy(cand_cfg.sta.password, creds.mPassword,
                       plen < sizeof(cand_cfg.sta.password) ? plen : sizeof(cand_cfg.sta.password));
        }
        cand_cfg.sta.threshold.authmode =
            (plen > 0) ? WIFI_AUTH_WPA_WPA2_PSK : WIFI_AUTH_OPEN;
        cand_cfg.sta.pmf_cfg.capable = true;
        cand_cfg.sta.pmf_cfg.required = false;
        st.mCandWifiCfg = cand_cfg;

        scrubBuffer(creds.mPassword, sizeof(creds.mPassword));

        // Switch Wi-Fi storage to RAM ONLY while testing!
        // Known-good credentials in NVS flash remain untouched until verified IP.
        if (st.mRollbackOnFailure) {
            esp_wifi_set_storage(WIFI_STORAGE_RAM);
        } else {
            esp_wifi_set_storage(WIFI_STORAGE_FLASH);
        }

        esp_wifi_disconnect();
        esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &st.mCandWifiCfg);
        if (err != ESP_OK) {
            FL_WARN("[BleWifi] esp_wifi_set_config(RAM) failed err=" << static_cast<i32>(err));
            esp_wifi_set_storage(WIFI_STORAGE_FLASH);
            if (st.mHadPrevWifiCfg) {
                esp_wifi_set_config(WIFI_IF_STA, &st.mPrevWifiCfg);
                esp_wifi_connect();
            }
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            st.mTxn.cancel();
            st.mSnapshot.mTestingCredentials = false;
            copyFixedStr(st.mSnapshot.mLastError, sizeof(st.mSnapshot.mLastError), "wifi_cfg_error");
            st.mSnapshot.mStatus = Status::ERROR;
            st.refreshStatusJsonLocked();
            st.mPendingStatusNotify = true;
            st.mStatusDirty = true;
            return;
        }

        const u32 now = nowMs32();
        esp_err_t conn_err = esp_wifi_connect();
        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            st.mTxn.begin(now, st.mConnectTimeoutMs, st.mHadPrevWifiCfg, st.mRollbackOnFailure);
            st.mLastTxnRetryMs = now;
            st.mTxnNeedsReconnect = (conn_err != ESP_OK);
            st.mSnapshot.mStatus = Status::TESTING_WIFI;
            st.mSnapshot.mTestingCredentials = true;
            st.mSnapshot.mRolledBack = false;
            st.mSnapshot.mWifiConnected = false;
            st.mSnapshot.mIp[0] = '\0';
            st.mSnapshot.mLastError[0] = '\0';
            copyFixedStr(st.mSnapshot.mSsid, sizeof(st.mSnapshot.mSsid), creds.mSsid);
            st.refreshStatusJsonLocked();
            st.mPendingStatusNotify = true;
            st.mStatusDirty = true;
        }
    }

    void handleGotIp(BleWifiSharedState& st, u32 ip_addr) FL_NO_EXCEPT {
        wifi_ap_record_t ap = {};
        const bool has_ap = (esp_wifi_sta_get_ap_info(&ap) == ESP_OK);

        TxnAction act = TxnAction::NONE;
        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            if (st.mTxn.isActive()) {
                // Guard against stale IP_EVENT_STA_GOT_IP from the previous AP:
                // only commit when associated AP SSID matches candidate SSID!
                if (!has_ap || !ssidBytesEqual(ap.ssid, sizeof(ap.ssid),
                                               st.mCandWifiCfg.sta.ssid,
                                               sizeof(st.mCandWifiCfg.sta.ssid))) {
                    return;
                }
                act = st.mTxn.onGotIp();
            }
        }

        if (act == TxnAction::COMMIT_FLASH) {
            esp_wifi_set_storage(WIFI_STORAGE_FLASH);
            esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &st.mCandWifiCfg);
            if (err != ESP_OK) {
                FL_WARN("[BleWifi] flash commit failed err=" << static_cast<i32>(err));
            } else {
                FL_DBG("[BleWifi] verified Wi-Fi IP — committed credentials to NVS");
            }
        }

        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            st.mSnapshot.mWifiConnected = true;
            st.mSnapshot.mTestingCredentials = false;
            st.mSnapshot.mStatus = Status::WIFI_CONNECTED;
            st.mSnapshot.mLastError[0] = '\0';
            formatIpv4(ip_addr, st.mSnapshot.mIp, sizeof(st.mSnapshot.mIp));
            if (has_ap) {
                st.mSnapshot.mRssi = ap.rssi;
                copySsidBytes(st.mSnapshot.mSsid, sizeof(st.mSnapshot.mSsid),
                              ap.ssid, sizeof(ap.ssid));
            }
            if (act == TxnAction::COMMIT_FLASH) {
                st.mSnapshot.mRolledBack = false;
                copyFixedStr(st.mSavedSsid, sizeof(st.mSavedSsid), st.mSnapshot.mSsid);
                st.mSavedSsidDirty = true;
            }
            st.refreshStatusJsonLocked();
            st.mPendingStatusNotify = true;
            st.mStatusDirty = true;
        }
    }

    void handleDisconnect(BleWifiSharedState& st, u8 reason) FL_NO_EXCEPT {
        TxnAction act = TxnAction::NONE;
        char err_copy[48] = {};
        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            st.mSnapshot.mWifiConnected = false;
            st.mSnapshot.mIp[0] = '\0';
            st.mSnapshot.mRssi = 0;
            if (st.mTxn.isActive()) {
                act = st.mTxn.onDisconnect(reason);
                if (act == TxnAction::NONE) {
                    st.mTxnNeedsReconnect = true;
                } else {
                    copyFixedStr(err_copy, sizeof(err_copy), st.mTxn.lastError());
                }
            } else {
                if (st.mSnapshot.mStatus != Status::ROLLED_BACK) {
                    st.mSnapshot.mStatus = st.mSnapshot.mBleConnected ? Status::CONNECTED_BLE
                                                                      : Status::ADVERTISING;
                }
                st.refreshStatusJsonLocked();
                st.mPendingStatusNotify = true;
                st.mStatusDirty = true;
            }
        }

        if (act == TxnAction::ROLLBACK_PREV || act == TxnAction::FAIL_NO_ROLLBACK) {
            executeTxnFailure(st, act, err_copy);
        }
    }

    void pollCredentialTxn(BleWifiSharedState& st) FL_NO_EXCEPT {
        const u32 now = nowMs32();
        TxnAction act = TxnAction::NONE;
        bool should_retry_connect = false;
        char err_copy[48] = {};

        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            if (!st.mTxn.isActive()) {
                return;
            }
            act = st.mTxn.poll(now);
            if (act != TxnAction::NONE) {
                copyFixedStr(err_copy, sizeof(err_copy), st.mTxn.lastError());
            } else if (st.mTxnNeedsReconnect && (now - st.mLastTxnRetryMs) >= kTxnRetryIntervalMs) {
                st.mLastTxnRetryMs = now;
                st.mTxnNeedsReconnect = false;
                should_retry_connect = true;
            }
        }

        if (act == TxnAction::ROLLBACK_PREV || act == TxnAction::FAIL_NO_ROLLBACK) {
            executeTxnFailure(st, act, err_copy);
        } else if (should_retry_connect) {
            esp_wifi_connect();
        }
    }

    void executeTxnFailure(BleWifiSharedState& st, TxnAction act, const char* err) FL_NO_EXCEPT {
        esp_wifi_set_storage(WIFI_STORAGE_FLASH);

        if (act == TxnAction::ROLLBACK_PREV && st.mHadPrevWifiCfg) {
            FL_WARN("[BleWifi] candidate Wi-Fi failed (" << err
                    << ") — rolling back to previous NVS Wi-Fi");
            esp_wifi_disconnect();
            esp_wifi_set_config(WIFI_IF_STA, &st.mPrevWifiCfg);
            esp_wifi_connect();

            fl::unique_lock<fl::mutex> lock{st.mMutex};
            st.mSnapshot.mTestingCredentials = false;
            st.mSnapshot.mRolledBack = true;
            st.mSnapshot.mWifiConnected = false;
            st.mSnapshot.mStatus = Status::ROLLED_BACK;
            copySsidBytes(st.mSnapshot.mSsid, sizeof(st.mSnapshot.mSsid),
                          st.mPrevWifiCfg.sta.ssid, sizeof(st.mPrevWifiCfg.sta.ssid));
            copyFixedStr(st.mSnapshot.mLastError, sizeof(st.mSnapshot.mLastError), err);
            st.refreshStatusJsonLocked();
            st.mPendingStatusNotify = true;
            st.mStatusDirty = true;
        } else {
            FL_WARN("[BleWifi] candidate Wi-Fi failed (" << err << "); no prior config to restore");
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            st.mSnapshot.mTestingCredentials = false;
            st.mSnapshot.mRolledBack = false;
            st.mSnapshot.mWifiConnected = false;
            st.mSnapshot.mStatus = Status::ERROR;
            copyFixedStr(st.mSnapshot.mLastError, sizeof(st.mSnapshot.mLastError), err);
            st.refreshStatusJsonLocked();
            st.mPendingStatusNotify = true;
            st.mStatusDirty = true;
        }
    }

    void startWifiScan(BleWifiSharedState& st) FL_NO_EXCEPT {
        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            if (st.mTxn.isActive() || st.mSnapshot.mScanning) {
                return;
            }
            st.mSnapshot.mScanning = true;
            if (!st.mSnapshot.mWifiConnected) {
                st.mSnapshot.mStatus = Status::SCANNING;
            }
            copyFixedStr(st.mScanJson, sizeof(st.mScanJson), "{\"scanning\":1,\"nets\":[]}");
            st.refreshStatusJsonLocked();
            st.mPendingStatusNotify = true;
            st.mPendingScanNotify = true;
        }

        wifi_scan_config_t scan_cfg = {};
        scan_cfg.show_hidden = false;
        scan_cfg.scan_type = WIFI_SCAN_TYPE_ACTIVE;
        scan_cfg.scan_time.active.min = 60;
        scan_cfg.scan_time.active.max = 120;

        esp_err_t err = esp_wifi_scan_start(&scan_cfg, false);
        if (err == ESP_ERR_WIFI_STATE && !isWifiConnected()) {
            esp_wifi_disconnect();
            st.mReconnectAfterScan = true;
            err = esp_wifi_scan_start(&scan_cfg, false);
        }
        if (err != ESP_OK) {
            FL_WARN("[BleWifi] esp_wifi_scan_start failed err=" << static_cast<i32>(err));
            bool should_reconnect = false;
            {
                fl::unique_lock<fl::mutex> lock{st.mMutex};
                st.mSnapshot.mScanning = false;
                if (st.mSnapshot.mStatus == Status::SCANNING) {
                    st.mSnapshot.mStatus = st.mSnapshot.mBleConnected ? Status::CONNECTED_BLE
                                                                      : Status::ADVERTISING;
                }
                should_reconnect = st.mReconnectAfterScan;
                st.mReconnectAfterScan = false;
                copyFixedStr(st.mScanJson, sizeof(st.mScanJson), "{\"scanning\":0,\"nets\":[]}");
                st.refreshStatusJsonLocked();
                st.mPendingStatusNotify = true;
                st.mPendingScanNotify = true;
            }
            if (should_reconnect) {
                esp_wifi_connect();
            }
        }
    }

    void handleScanDone(BleWifiSharedState& st) FL_NO_EXCEPT {
        u16 ap_num = kMaxScanApRecords;
        wifi_ap_record_t records[kMaxScanApRecords] = {};
        esp_err_t err = esp_wifi_scan_get_ap_records(&ap_num, records);
        ScanEntry entries[kMaxScanApRecords] = {};
        size_t count = 0;
        if (err == ESP_OK) {
            count = ap_num < kMaxScanApRecords ? ap_num : kMaxScanApRecords;
            for (size_t i = 0; i < count; ++i) {
                copySsidBytes(entries[i].mSsid, sizeof(entries[i].mSsid),
                              records[i].ssid, sizeof(records[i].ssid));
                entries[i].mRssi = records[i].rssi;
                entries[i].mAuthMode = static_cast<u8>(records[i].authmode);
            }
        }

        bool should_reconnect = false;
        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            st.mSnapshot.mScanning = false;
            if (st.mSnapshot.mStatus == Status::SCANNING) {
                st.mSnapshot.mStatus = st.mSnapshot.mWifiConnected
                                           ? Status::WIFI_CONNECTED
                                           : (st.mSnapshot.mBleConnected ? Status::CONNECTED_BLE
                                                                         : Status::ADVERTISING);
            }
            formatScanJson(false, fl::span<const ScanEntry>(entries, count),
                           st.mScanJson, sizeof(st.mScanJson));
            st.refreshStatusJsonLocked();
            st.mPendingScanNotify = true;
            st.mPendingStatusNotify = true;
            should_reconnect = st.mReconnectAfterScan;
            st.mReconnectAfterScan = false;
        }

        if (should_reconnect) {
            esp_wifi_connect();
        }
    }

    void pushStatusNotify(BleWifiSharedState& st) FL_NO_EXCEPT {
        fl::unique_lock<fl::mutex> lock{st.mMutex};
        st.refreshStatusJsonLocked();
        st.mPendingStatusNotify = true;
    }

    void sendCharNotify(BleWifiSharedState& st, u16 val_handle, bool subscribed,
                        const char* payload) FL_NO_EXCEPT {
        if (val_handle == 0 || !subscribed || !payload) return;
        u16 conn = BLE_HS_CONN_HANDLE_NONE;
        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            if (!st.mSnapshot.mBleConnected) return;
            conn = st.mConnHandle;
        }
        if (conn == BLE_HS_CONN_HANDLE_NONE) return;
        const size_t n = fl::strlen(payload);
        const u16 mtu = ble_att_mtu(conn);
        if (mtu <= 3u || n > static_cast<size_t>(mtu - 3u)) {
            // Skip oversized notify; client uses GATT Read (long read) fallback cleanly
            return;
        }
        struct os_mbuf* om = ble_hs_mbuf_from_flat(payload, static_cast<u16>(n));
        if (!om) return;
        (void)ble_gatts_notify_custom(conn, val_handle, om);
    }

    void flushNotificationsAndCallbacks(BleWifiSharedState& st) FL_NO_EXCEPT {
        bool notify_status = false;
        bool status_sub = false;
        bool notify_scan = false;
        bool scan_sub = false;
        char status_copy[kStatusBufCap] = {};
        char scan_copy[kScanBufCap] = {};

        bool fire_status = false;
        Snapshot snap_copy;
        fl::net::BleWifi::StatusCallback status_cb;

        bool fire_saved = false;
        char saved_ssid[33] = {};
        fl::net::BleWifi::CredentialsSavedCallback saved_cb;

        {
            fl::unique_lock<fl::mutex> lock{st.mMutex};
            if (st.mPendingStatusNotify) {
                notify_status = true;
                status_sub = st.mStatusNotifyEnabled;
                copyFixedStr(status_copy, sizeof(status_copy), st.mStatusJson);
                st.mPendingStatusNotify = false;
            }
            if (st.mPendingScanNotify) {
                notify_scan = true;
                scan_sub = st.mScanNotifyEnabled;
                copyFixedStr(scan_copy, sizeof(scan_copy), st.mScanJson);
                st.mPendingScanNotify = false;
            }
            if (st.mStatusDirty) {
                st.mStatusDirty = false;
                if (st.mOnStatus) {
                    fire_status = true;
                    snap_copy = st.mSnapshot;
                    status_cb = st.mOnStatus;
                }
            }
            if (st.mSavedSsidDirty) {
                st.mSavedSsidDirty = false;
                if (st.mOnCredentialsSaved) {
                    fire_saved = true;
                    copyFixedStr(saved_ssid, sizeof(saved_ssid), st.mSavedSsid);
                    saved_cb = st.mOnCredentialsSaved;
                }
            }
        }

        auto& br = nimbleBridge();
        u16 status_h = 0;
        u16 scan_h = 0;
        {
            fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
            status_h = br.mStatusValHandle;
            scan_h = br.mScanValHandle;
        }
        if (notify_status) {
            sendCharNotify(st, status_h, status_sub, status_copy);
        }
        if (notify_scan) {
            sendCharNotify(st, scan_h, scan_sub, scan_copy);
        }
        if (fire_status && status_cb) {
            status_cb(snap_copy);
        }
        if (fire_saved && saved_cb) {
            saved_cb(saved_ssid);
        }
    }

    fl::shared_ptr<BleWifiSharedState> mState;
};

int fl_ble_wifi_gatt_access_cb(u16 /*conn_handle*/, u16 attr_handle,
                               struct ble_gatt_access_ctxt* ctxt,
                               void* /*arg*/) FL_NO_EXCEPT {
    auto& br = nimbleBridge();
    fl::shared_ptr<BleWifiSharedState> inst;
    {
        fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
        inst = br.mActive;
    }
    return inst ? inst->onGattAccess(attr_handle, ctxt) : BLE_ATT_ERR_UNLIKELY;
}

int fl_ble_wifi_gap_event_cb(struct ble_gap_event* event, void* /*arg*/) FL_NO_EXCEPT {
    auto& br = nimbleBridge();
    fl::shared_ptr<BleWifiSharedState> inst;
    {
        fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
        inst = br.mActive;
    }
    return inst ? inst->onGapEvent(event) : 0;
}

void fl_ble_wifi_on_sync() FL_NO_EXCEPT {
    auto& br = nimbleBridge();
    fl::shared_ptr<BleWifiSharedState> inst;
    {
        fl::unique_lock<fl::mutex> lock{br.mBridgeMutex};
        inst = br.mActive;
    }
    if (inst) {
        inst->onNimbleSync();
    }
}

void fl_ble_wifi_on_reset(int reason) FL_NO_EXCEPT {
    FL_WARN("[BleWifi] NimBLE host reset reason=" << reason);
}

void fl_ble_wifi_host_task(void* /*param*/) FL_NO_EXCEPT {
    nimble_port_run();
    nimble_port_freertos_deinit();
}

}  // namespace

fl::shared_ptr<IBleWifi> platform_create_ble_wifi() FL_NO_EXCEPT {
    return fl::make_shared<Esp32BleWifiImpl>();
}

fl::shared_ptr<IBleWifi> IBleWifi::create() FL_NO_EXCEPT {
    return platform_create_ble_wifi();
}

}  // namespace platforms
}  // namespace fl

#endif  // FL_BLE_WIFI_HAS_PLATFORM_IMPL
