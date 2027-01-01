// Host-side unit tests for fl::net::BleWifi, its allocation-free BLE GATT
// JSON protocol, scan deduplication/ranking, and RAM-test -> commit/rollback
// anti-brick transaction state machine.

#include "fl/net/ble_wifi.h"
#include "fl/net/ble_wifi/protocol.h"
#include "fl/stl/cstring.h"
#include "fl/stl/string.h"
#include "test.h"

using namespace fl;
using namespace fl::net::ble_wifi;

FL_TEST_CASE("ble_wifi protocol: parseConfigPayload parses valid JSON and rejects malformed inputs") {
    // 1. Standard SSID + password
    {
        const char* body = "{\"ssid\":\"KitchenNet\",\"pass\":\"s3cr3t!pass\"}";
        Credentials out;
        FL_REQUIRE(parseConfigPayload(body, fl::strlen(body), out));
        FL_CHECK_EQ(fl::string(out.mSsid), fl::string("KitchenNet"));
        FL_CHECK_EQ(fl::string(out.mPassword), fl::string("s3cr3t!pass"));
        FL_CHECK(out.mHasPassword);
    }

    // 2. Open network (empty password or omitted pass key)
    {
        const char* body1 = "{\"ssid\":\"CafeWiFi\",\"pass\":\"\"}";
        Credentials out1;
        FL_REQUIRE(parseConfigPayload(body1, fl::strlen(body1), out1));
        FL_CHECK_EQ(fl::string(out1.mSsid), fl::string("CafeWiFi"));
        FL_CHECK_EQ(fl::string(out1.mPassword), fl::string(""));
        FL_CHECK_FALSE(out1.mHasPassword);

        const char* body2 = "{\"ssid\":\"OpenOnly\"}";
        Credentials out2;
        FL_REQUIRE(parseConfigPayload(body2, fl::strlen(body2), out2));
        FL_CHECK_EQ(fl::string(out2.mSsid), fl::string("OpenOnly"));
        FL_CHECK_FALSE(out2.mHasPassword);
    }

    // 3. Escaped quotes, backslashes, and unicode ASCII in SSID and password
    {
        const char* body =
            "{\"ssid\":\"Bob\\\"s \\\\ WiFi\",\"password\":\"p\\u0040ss\\\"\\\\12\"}";
        Credentials out;
        FL_REQUIRE(parseConfigPayload(body, fl::strlen(body), out));
        FL_CHECK_EQ(fl::string(out.mSsid), fl::string("Bob\"s \\ WiFi"));
        FL_CHECK_EQ(fl::string(out.mPassword), fl::string("p@ss\"\\12"));
        FL_CHECK(out.mHasPassword);
    }

    // 4. Nested objects with colliding keys must not shadow top-level fields
    {
        const char* body =
            "{\"meta\":{\"ssid\":\"Wrong\",\"pass\":\"Wrong\"},"
            "\"ssid\":\"RightNet\",\"pass\":\"RightPass\"}";
        Credentials out;
        FL_REQUIRE(parseConfigPayload(body, fl::strlen(body), out));
        FL_CHECK_EQ(fl::string(out.mSsid), fl::string("RightNet"));
        FL_CHECK_EQ(fl::string(out.mPassword), fl::string("RightPass"));
    }

    // 5. Max boundary lengths (SSID=32, password=63)
    {
        const char* body =
            "{\"ssid\":\"12345678901234567890123456789012\","
            "\"pass\":\"123456789012345678901234567890123456789012345678901234567890123\"}";
        Credentials out;
        FL_REQUIRE(parseConfigPayload(body, fl::strlen(body), out));
        FL_CHECK_EQ(fl::strlen(out.mSsid), size_t(32));
        FL_CHECK_EQ(fl::strlen(out.mPassword), size_t(63));
    }

    // 6. Reject empty SSID, oversized SSID (>32), oversized pass (>63), truncated, or control chars
    {
        Credentials out;
        FL_CHECK_FALSE(parseConfigPayload(nullptr, 0, out));
        FL_CHECK_FALSE(parseConfigPayload("", 0, out));
        const char* empty_ssid = "{\"ssid\":\"\",\"pass\":\"12345678\"}";
        FL_CHECK_FALSE(parseConfigPayload(empty_ssid, fl::strlen(empty_ssid), out));
        const char* missing_ssid = "{\"pass\":\"12345678\"}";
        FL_CHECK_FALSE(parseConfigPayload(missing_ssid, fl::strlen(missing_ssid), out));
        const char* long_ssid =
            "{\"ssid\":\"123456789012345678901234567890123\",\"pass\":\"12345678\"}";
        FL_CHECK_FALSE(parseConfigPayload(long_ssid, fl::strlen(long_ssid), out));
        const char* long_pass =
            "{\"ssid\":\"Ok\","
            "\"pass\":\"1234567890123456789012345678901234567890123456789012345678901234\"}";
        FL_CHECK_FALSE(parseConfigPayload(long_pass, fl::strlen(long_pass), out));
        const char* truncated = "{\"ssid\":\"Ok\",\"pass\":\"12345678\"";
        FL_CHECK_FALSE(parseConfigPayload(truncated, fl::strlen(truncated), out));
        const char* ctrl_char = "{\"ssid\":\"Bad\\nName\",\"pass\":\"12345678\"}";
        FL_CHECK_FALSE(parseConfigPayload(ctrl_char, fl::strlen(ctrl_char), out));
        const char* bad_type = "{\"ssid\":12345,\"pass\":\"12345678\"}";
        FL_CHECK_FALSE(parseConfigPayload(bad_type, fl::strlen(bad_type), out));
        // Partial parsed password must be scrubbed on later parse failure
        const char* partial_fail = "{\"pass\":\"secret123\",\"ssid\":99}";
        FL_CHECK_FALSE(parseConfigPayload(partial_fail, fl::strlen(partial_fail), out));
        FL_CHECK_EQ(out.mPassword[0], '\0');
        FL_CHECK_FALSE(out.mHasPassword);
    }
}

FL_TEST_CASE("ble_wifi protocol: parseControlPayload handles JSON and plain commands") {
    FL_CHECK_EQ(parseControlPayload("{\"cmd\":\"scan\"}", 14), ControlCmd::SCAN);
    FL_CHECK_EQ(parseControlPayload("{\"cmd\":\"status\"}", 16), ControlCmd::STATUS);
    FL_CHECK_EQ(parseControlPayload("{\"cmd\":\"reconnect\"}", 19), ControlCmd::RECONNECT);
    FL_CHECK_EQ(parseControlPayload("scan", 4), ControlCmd::SCAN);
    FL_CHECK_EQ(parseControlPayload("status", 6), ControlCmd::STATUS);
    FL_CHECK_EQ(parseControlPayload("reconnect", 9), ControlCmd::RECONNECT);
    FL_CHECK_EQ(parseControlPayload("{\"cmd\":\"unknown\"}", 17), ControlCmd::NONE);
    FL_CHECK_EQ(parseControlPayload("{\"cmd\":\"scan\"} trailing", 23), ControlCmd::NONE);
    FL_CHECK_EQ(parseControlPayload(nullptr, 0), ControlCmd::NONE);
}

FL_TEST_CASE("ble_wifi protocol: formatStatusJson escapes strings and stays bounded") {
    Snapshot snap;
    snap.mStatus = Status::WIFI_CONNECTED;
    snap.mBleConnected = true;
    snap.mWifiConnected = true;
    snap.mTestingCredentials = false;
    snap.mRolledBack = false;
    snap.mScanning = false;
    snap.mRssi = -52;
    fl::strncpy(snap.mSsid, "My\"Net\\1", sizeof(snap.mSsid) - 1);
    fl::strncpy(snap.mIp, "192.168.1.42", sizeof(snap.mIp) - 1);
    fl::strncpy(snap.mLastError, "", sizeof(snap.mLastError) - 1);

    char buf[256] = {};
    const size_t n = formatStatusJson(snap, buf, sizeof(buf));
    FL_REQUIRE(n > 0);
    FL_CHECK(n < sizeof(buf));
    fl::string s(buf);
    FL_CHECK(s.find("\"state\":\"connected\"") != fl::string::npos);
    FL_CHECK(s.find("\"ssid\":\"My\\\"Net\\\\1\"") != fl::string::npos);
    FL_CHECK(s.find("\"ip\":\"192.168.1.42\"") != fl::string::npos);
    FL_CHECK(s.find("\"rssi\":-52") != fl::string::npos);
    FL_CHECK(s.find("\"wifi\":1") != fl::string::npos);
    FL_CHECK(s.find("\"ble\":1") != fl::string::npos);
    FL_CHECK(s.find("\"rollback\":0") != fl::string::npos);

    // Tiny buffer must never overflow and must stay null-terminated
    char tiny[8] = {};
    const size_t n_tiny = formatStatusJson(snap, tiny, sizeof(tiny));
    FL_CHECK(n_tiny < sizeof(tiny));
    FL_CHECK_EQ(tiny[n_tiny], '\0');
}

FL_TEST_CASE("ble_wifi protocol: formatScanJson deduplicates, sorts by RSSI, and caps count") {
    ScanEntry raw[10] = {};
    // Duplicate SSID with weaker & stronger RSSI; should keep -42
    fl::strncpy(raw[0].mSsid, "HomeNet", 32); raw[0].mRssi = -68; raw[0].mAuthMode = 3;
    fl::strncpy(raw[1].mSsid, "HomeNet", 32); raw[1].mRssi = -42; raw[1].mAuthMode = 3;
    // Empty/hidden SSID should be skipped
    raw[2].mSsid[0] = '\0'; raw[2].mRssi = -30; raw[2].mAuthMode = 0;
    // Other networks
    fl::strncpy(raw[3].mSsid, "Guest", 32); raw[3].mRssi = -55; raw[3].mAuthMode = 0;
    fl::strncpy(raw[4].mSsid, "NeighborA", 32); raw[4].mRssi = -71; raw[4].mAuthMode = 4;
    fl::strncpy(raw[5].mSsid, "NeighborB", 32); raw[5].mRssi = -75; raw[5].mAuthMode = 3;
    fl::strncpy(raw[6].mSsid, "NeighborC", 32); raw[6].mRssi = -79; raw[6].mAuthMode = 3;
    fl::strncpy(raw[7].mSsid, "NeighborD", 32); raw[7].mRssi = -82; raw[7].mAuthMode = 3;
    fl::strncpy(raw[8].mSsid, "NeighborE", 32); raw[8].mRssi = -85; raw[8].mAuthMode = 3;
    fl::strncpy(raw[9].mSsid, "NeighborF", 32); raw[9].mRssi = -90; raw[9].mAuthMode = 3;

    char buf[512] = {};
    const size_t n = formatScanJson(false, fl::span<const ScanEntry>(raw, 10), buf, sizeof(buf));
    FL_REQUIRE(n > 0);
    FL_CHECK(n < sizeof(buf));
    fl::string s(buf);
    // HomeNet (-42) must appear before Guest (-55), and -68 duplicate must not appear
    const size_t pos_home = s.find("\"s\":\"HomeNet\",\"r\":-42");
    const size_t pos_guest = s.find("\"s\":\"Guest\",\"r\":-55");
    FL_REQUIRE(pos_home != fl::string::npos);
    FL_REQUIRE(pos_guest != fl::string::npos);
    FL_CHECK(pos_home < pos_guest);
    FL_CHECK_EQ(s.find("-68"), fl::string::npos);
    // Should fit cleanly and be valid JSON ending with ]}
    FL_CHECK_EQ(buf[n - 1], '}');
}

FL_TEST_CASE("ble_wifi protocol: CredentialTxn commits on IP and rolls back safely on failure/timeout") {
    // 1. Happy path: candidate connects before timeout -> COMMIT_FLASH
    {
        CredentialTxn txn;
        txn.begin(1000u, 15000u, true /*hadPrev*/, true /*rollbackEnabled*/);
        FL_CHECK(txn.isActive());
        FL_CHECK_EQ(txn.poll(5000u), TxnAction::NONE);
        FL_CHECK_EQ(txn.onGotIp(), TxnAction::COMMIT_FLASH);
        FL_CHECK_FALSE(txn.isActive());
    }

    // 2. Timeout with previous working credentials -> ROLLBACK_PREV
    {
        CredentialTxn txn;
        txn.begin(1000u, 15000u, true /*hadPrev*/, true /*rollbackEnabled*/);
        FL_CHECK_EQ(txn.poll(15999u), TxnAction::NONE);
        FL_CHECK_EQ(txn.poll(16000u), TxnAction::ROLLBACK_PREV);
        FL_CHECK_FALSE(txn.isActive());
        FL_CHECK_EQ(fl::string(txn.lastError()), fl::string("timeout"));
    }

    // 3. Repeated hard auth failure (e.g. wrong password) -> early ROLLBACK_PREV
    {
        CredentialTxn txn;
        txn.begin(2000u, 15000u, true /*hadPrev*/, true /*rollbackEnabled*/);
        // First disconnect is tolerated (could be stale disconnect from previous AP)
        FL_CHECK_EQ(txn.onDisconnect(15 /*4WAY_HANDSHAKE_TIMEOUT*/), TxnAction::NONE);
        // Second auth disconnect triggers early rollback without waiting full 15s
        FL_CHECK_EQ(txn.onDisconnect(15), TxnAction::ROLLBACK_PREV);
        FL_CHECK_FALSE(txn.isActive());
        FL_CHECK_EQ(fl::string(txn.lastError()), fl::string("wrong_password"));
    }

    // 4. Failure when device had NO previous credentials -> FAIL_NO_ROLLBACK
    {
        CredentialTxn txn;
        txn.begin(0u, 10000u, false /*hadPrev*/, true /*rollbackEnabled*/);
        FL_CHECK_EQ(txn.poll(10001u), TxnAction::FAIL_NO_ROLLBACK);
        FL_CHECK_FALSE(txn.isActive());
    }

    // 5. Millis wraparound safety
    {
        CredentialTxn txn;
        const u32 near_wrap = 0xFFFFFFF0u;
        txn.begin(near_wrap, 100u, true, true);
        FL_CHECK_EQ(txn.poll(near_wrap + 50u), TxnAction::NONE);
        FL_CHECK_EQ(txn.poll(near_wrap + 100u), TxnAction::ROLLBACK_PREV);
    }
}

FL_TEST_CASE("ble_wifi protocol: 128-bit UUID LE initializers match string UUIDs") {
    auto verifyLeMatchesStr = [](const char* uuid_str, fl::span<const u8, 16> le) {
        u8 parsed_be[16] = {};
        size_t idx = 0;
        for (size_t i = 0; uuid_str[i] != '\0' && idx < 32; ++i) {
            char c = uuid_str[i];
            if (c == '-') continue;
            u8 nib = 0;
            if (c >= '0' && c <= '9') nib = static_cast<u8>(c - '0');
            else if (c >= 'a' && c <= 'f') nib = static_cast<u8>(10 + (c - 'a'));
            else if (c >= 'A' && c <= 'F') nib = static_cast<u8>(10 + (c - 'A'));
            if ((idx & 1u) == 0u) parsed_be[idx >> 1] = static_cast<u8>(nib << 4);
            else parsed_be[idx >> 1] |= nib;
            ++idx;
        }
        FL_REQUIRE_EQ(idx, size_t(32));
        for (size_t b = 0; b < 16; ++b) {
            FL_CHECK_EQ(le[b], parsed_be[15 - b]);
        }
    };
    const u8 svc_le[16] = {FL_BLE_WIFI_SERVICE_UUID_LE};
    const u8 st_le[16] = {FL_BLE_WIFI_CHAR_STATUS_UUID_LE};
    const u8 cfg_le[16] = {FL_BLE_WIFI_CHAR_CONFIG_UUID_LE};
    const u8 scn_le[16] = {FL_BLE_WIFI_CHAR_SCAN_UUID_LE};
    const u8 ctl_le[16] = {FL_BLE_WIFI_CHAR_CONTROL_UUID_LE};
    verifyLeMatchesStr(FL_BLE_WIFI_SERVICE_UUID, svc_le);
    verifyLeMatchesStr(FL_BLE_WIFI_CHAR_STATUS_UUID, st_le);
    verifyLeMatchesStr(FL_BLE_WIFI_CHAR_CONFIG_UUID, cfg_le);
    verifyLeMatchesStr(FL_BLE_WIFI_CHAR_SCAN_UUID, scn_le);
    verifyLeMatchesStr(FL_BLE_WIFI_CHAR_CONTROL_UUID, ctl_le);
}

FL_TEST_CASE("ble_wifi facade: NullBleWifi host fallback is safe and no-op") {
    fl::net::BleWifi ble;
    FL_CHECK_FALSE(ble.isActive());
    FL_CHECK_FALSE(ble.isBleConnected());
    FL_CHECK_FALSE(ble.isWifiConnected());
    FL_CHECK_EQ(ble.status(), Status::IDLE);
    FL_CHECK_FALSE(ble.begin());
    ble.poll();
    ble.stop();
}
