#pragma once

/// @file fl/net/ble_wifi/protocol.h
/// @brief Allocation-free BLE GATT Wi-Fi provisioning wire protocol, UUIDs,
///        JSON parsers/formatters, and RAM-test -> commit/rollback state machine.

#include "fl/net/ble_wifi/ble_wifi.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

// 128-bit FastLED BLE Wi-Fi Provisioning Service & Characteristics (string form).
#define FL_BLE_WIFI_SERVICE_UUID "f1ed0001-35b9-4e6c-8a72-6f7772696e67"
#define FL_BLE_WIFI_CHAR_STATUS_UUID "f1ed0002-35b9-4e6c-8a72-6f7772696e67"
#define FL_BLE_WIFI_CHAR_CONFIG_UUID "f1ed0003-35b9-4e6c-8a72-6f7772696e67"
#define FL_BLE_WIFI_CHAR_SCAN_UUID "f1ed0004-35b9-4e6c-8a72-6f7772696e67"
#define FL_BLE_WIFI_CHAR_CONTROL_UUID "f1ed0005-35b9-4e6c-8a72-6f7772696e67"

// Little-endian byte initializers for NimBLE BLE_UUID128_INIT(...).
#define FL_BLE_WIFI_SERVICE_UUID_LE \
    0x67, 0x6e, 0x69, 0x72, 0x77, 0x6f, 0x72, 0x8a, \
    0x6c, 0x4e, 0xb9, 0x35, 0x01, 0x00, 0xed, 0xf1

#define FL_BLE_WIFI_CHAR_STATUS_UUID_LE \
    0x67, 0x6e, 0x69, 0x72, 0x77, 0x6f, 0x72, 0x8a, \
    0x6c, 0x4e, 0xb9, 0x35, 0x02, 0x00, 0xed, 0xf1

#define FL_BLE_WIFI_CHAR_CONFIG_UUID_LE \
    0x67, 0x6e, 0x69, 0x72, 0x77, 0x6f, 0x72, 0x8a, \
    0x6c, 0x4e, 0xb9, 0x35, 0x03, 0x00, 0xed, 0xf1

#define FL_BLE_WIFI_CHAR_SCAN_UUID_LE \
    0x67, 0x6e, 0x69, 0x72, 0x77, 0x6f, 0x72, 0x8a, \
    0x6c, 0x4e, 0xb9, 0x35, 0x04, 0x00, 0xed, 0xf1

#define FL_BLE_WIFI_CHAR_CONTROL_UUID_LE \
    0x67, 0x6e, 0x69, 0x72, 0x77, 0x6f, 0x72, 0x8a, \
    0x6c, 0x4e, 0xb9, 0x35, 0x05, 0x00, 0xed, 0xf1

namespace fl {
namespace net {
namespace ble_wifi {

constexpr size_t kMaxSsidLen = 32u;
constexpr size_t kMaxPasswordLen = 63u;
constexpr size_t kMaxScanResults = 8u;
constexpr size_t kStatusBufCap = 256u;
constexpr size_t kScanBufCap = 512u;

/// Validated Wi-Fi STA credentials parsed from the BLE CONFIG characteristic.
struct Credentials {
    char mSsid[33] = {};
    char mPassword[64] = {};
    bool mHasPassword = false;
};

/// Compact AP entry used for BLE SCAN responses.
struct ScanEntry {
    char mSsid[33] = {};
    i8 mRssi = -127;
    u8 mAuthMode = 0;
};

/// Commands accepted by the BLE CONTROL characteristic.
enum class ControlCmd : u8 {
    NONE = 0,
    SCAN = 1,
    STATUS = 2,
    RECONNECT = 3,
};

/// Action emitted by CredentialTxn during a RAM-tested Wi-Fi update.
enum class TxnAction : u8 {
    NONE = 0,
    COMMIT_FLASH = 1,
    ROLLBACK_PREV = 2,
    FAIL_NO_ROLLBACK = 3,
};

/// Allocation-free parser for CONFIG JSON: {"ssid":"...","pass":"..."}
/// (also accepts "password" as an alias for "pass").
bool parseConfigPayload(const char* body, size_t len, Credentials& out) FL_NO_EXCEPT;

/// Allocation-free parser for CONTROL JSON ({"cmd":"scan"}) or plain tokens.
ControlCmd parseControlPayload(const char* body, size_t len) FL_NO_EXCEPT;

/// Serialize Snapshot to compact JSON for STATUS Read/Notify.
/// Returns length written (excluding null terminator); always null-terminates when cap > 0.
size_t formatStatusJson(const Snapshot& snap, char* out, size_t cap) FL_NO_EXCEPT;

/// Deduplicate by SSID (keeping strongest RSSI), sort descending by RSSI,
/// skip empty SSIDs, cap at kMaxScanResults, and format compact JSON for SCAN.
size_t formatScanJson(bool scanning, fl::span<const ScanEntry> entries,
                      char* out, size_t cap) FL_NO_EXCEPT;

/// Map ESP-IDF Wi-Fi disconnect reason codes to short human-readable slugs.
const char* wifiReasonToError(u8 reason) FL_NO_EXCEPT;

/// Map Status enum to short wire string ("idle", "connected", "testing", ...).
const char* statusToWireString(Status s) FL_NO_EXCEPT;

/// Deterministic anti-brick state machine for testing candidate Wi-Fi
/// credentials in RAM before committing them to NVS flash.
class CredentialTxn {
  public:
    CredentialTxn() FL_NO_EXCEPT = default;

    void begin(u32 now_ms, u32 timeout_ms, bool had_prev, bool rollback_enabled) FL_NO_EXCEPT;
    void cancel() FL_NO_EXCEPT;

    TxnAction onGotIp() FL_NO_EXCEPT;
    TxnAction onDisconnect(u8 reason) FL_NO_EXCEPT;
    TxnAction poll(u32 now_ms) FL_NO_EXCEPT;

    bool isActive() const FL_NO_EXCEPT { return mActive; }
    const char* lastError() const FL_NO_EXCEPT { return mLastError; }

  private:
    TxnAction failWith(const char* err) FL_NO_EXCEPT;

    bool mActive = false;
    bool mHadPrev = false;
    bool mRollbackEnabled = true;
    u32 mStartMs = 0u;
    u32 mTimeoutMs = 15000u;
    u8 mHardFailCount = 0u;
    char mLastError[48] = {};
};

}  // namespace ble_wifi
}  // namespace net
}  // namespace fl
