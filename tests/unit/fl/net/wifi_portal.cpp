#include "test.h"

#include "fl/net/wifi_portal.h"
#include "fl/net/wifi_portal/protocol.h"
#include "fl/stl/cstring.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

using namespace fl::net::wifi_portal;

namespace {

fl::span<const fl::u8> asBytes(const char* s) {
    return fl::span<const fl::u8>(
        static_cast<const fl::u8*>(static_cast<const void*>(s)), fl::strlen(s));
}

}  // namespace

FL_TEST_CASE("wifi_portal - idiomatic FastLED-<Name>-Setup SSID formatting and parsing") {
    char ssid[33] = {};
    char parsed[25] = {};

    FL_SUBCASE("standard room names") {
        const size_t n = formatSetupApSsid("Kitchen", ssid, sizeof(ssid));
        FL_CHECK_EQ(n, fl::strlen("FastLED-Kitchen-Setup"));
        FL_CHECK_EQ(fl::strcmp(ssid, "FastLED-Kitchen-Setup"), 0);
        FL_CHECK(parseSetupApSsid(ssid, parsed, sizeof(parsed)));
        FL_CHECK_EQ(fl::strcmp(parsed, "Kitchen"), 0);
        FL_CHECK(isSelfSetupAp("FastLED-Kitchen-Setup", ssid));
        FL_CHECK(!isSelfSetupAp("FastLED-Demo-Setup", ssid));
    }

    FL_SUBCASE("spaces and symbols are sanitized cleanly") {
        formatSetupApSsid("Bathroom Hallway!", ssid, sizeof(ssid));
        FL_CHECK_EQ(fl::strcmp(ssid, "FastLED-Bathroom-Hallway-Setup"), 0);
        FL_CHECK(fl::strlen(ssid) <= 32u);
        FL_CHECK(parseSetupApSsid(ssid, parsed, sizeof(parsed)));
        FL_CHECK_EQ(fl::strcmp(parsed, "Bathroom-Hallway"), 0);
    }

    FL_SUBCASE("very long names truncate cleanly without losing -Setup suffix") {
        formatSetupApSsid("UpstairsMasterBathroomHallwayStrip", ssid, sizeof(ssid));
        FL_CHECK(fl::strlen(ssid) <= 32u);
        FL_CHECK(parseSetupApSsid(ssid, parsed, sizeof(parsed)));
        FL_CHECK(fl::strlen(parsed) > 0u);
    }

    FL_SUBCASE("empty or invalid name falls back to Node") {
        formatSetupApSsid("   !!!   ", ssid, sizeof(ssid));
        FL_CHECK_EQ(fl::strcmp(ssid, "FastLED-Node-Setup"), 0);
    }

    FL_SUBCASE("non-matching SSIDs are rejected") {
        FL_CHECK(!parseSetupApSsid("Zackee.NET", parsed, sizeof(parsed)));
        FL_CHECK(!parseSetupApSsid("FastLED--Setup", parsed, sizeof(parsed)));
        FL_CHECK(!parseSetupApSsid("FastLED-Setup", parsed, sizeof(parsed)));
        FL_CHECK(!parseSetupApSsid("FastLED-Kitchen", parsed, sizeof(parsed)));
        FL_CHECK(!parseSetupApSsid("", parsed, sizeof(parsed)));
    }
}

FL_TEST_CASE("wifi_portal - RFC 1035 captive-portal DNS responder") {
    const fl::u8 query[] = {
        0x12, 0x34,
        0x01, 0x00,
        0x00, 0x01,
        0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        7, 'c', 'a', 'p', 't', 'i', 'v', 'e',
        5, 'a', 'p', 'p', 'l', 'e',
        3, 'c', 'o', 'm',
        0,
        0x00, 0x01,
        0x00, 0x01,
    };
    fl::u8 resp[128] = {};
    const size_t n = buildCaptiveDnsResponse(
        fl::span<const fl::u8>(query, sizeof(query)), 0xC0A80401u,
        fl::span<fl::u8>(resp, sizeof(resp)));

    FL_REQUIRE_EQ(n, sizeof(query) + 16u);
    FL_CHECK_EQ(resp[0], 0x12u);
    FL_CHECK_EQ(resp[1], 0x34u);
    FL_CHECK_EQ(resp[2], 0x85u);
    FL_CHECK_EQ(resp[7], 0x01u);
    FL_CHECK_EQ(resp[n - 4u], 192u);
    FL_CHECK_EQ(resp[n - 3u], 168u);
    FL_CHECK_EQ(resp[n - 2u], 4u);
    FL_CHECK_EQ(resp[n - 1u], 1u);

    FL_CHECK_EQ(buildCaptiveDnsResponse(fl::span<const fl::u8>(query, 10u), 0xC0A80401u,
                                        fl::span<fl::u8>(resp, sizeof(resp))), 0u);
    FL_CHECK_EQ(buildCaptiveDnsResponse(fl::span<const fl::u8>(resp, n), 0xC0A80401u,
                                        fl::span<fl::u8>(resp, sizeof(resp))), 0u);
}

FL_TEST_CASE("wifi_portal - HTTP request parsing and captive probe detection") {
    HttpRequest req;

    FL_SUBCASE("POST /api/wifi with Content-Length") {
        const char* raw =
            "POST /api/wifi?foo=1 HTTP/1.1\r\n"
            "Host: 192.168.4.1\r\n"
            "Content-Type: application/json\r\n"
            "Content-Length: 31\r\n\r\n"
            "{\"ssid\":\"Zackee\",\"pass\":\"1234\"}";
        FL_REQUIRE(parseHttpRequest(fl::span<const char>(raw, fl::strlen(raw)), req));
        FL_CHECK_EQ(fl::strcmp(req.mMethod, "POST"), 0);
        FL_CHECK_EQ(fl::strcmp(req.mPath, "/api/wifi"), 0);
        FL_CHECK_EQ(req.mContentLength, 31u);
        FL_CHECK(req.mHeadersComplete);
    }

    FL_SUBCASE("incomplete headers return false") {
        const char* partial = "GET /api/status HTTP/1.1\r\nHost: 192.168.4.1\r\n";
        FL_CHECK(!parseHttpRequest(fl::span<const char>(partial, fl::strlen(partial)), req));
    }

    FL_SUBCASE("OS captive portal probes are recognized") {
        FL_CHECK(isCaptiveProbePath("/generate_204"));
        FL_CHECK(isCaptiveProbePath("/hotspot-detect.html"));
        FL_CHECK(isCaptiveProbePath("/connecttest.txt"));
        FL_CHECK(isCaptiveProbePath("/ncsi.txt"));
        FL_CHECK(!isCaptiveProbePath("/api/status"));
        FL_CHECK(!isCaptiveProbePath("/"));
    }
}

FL_TEST_CASE("wifi_portal - JSON parsing and serialization") {
    char err[48] = {};
    Credentials creds;

    FL_SUBCASE("parseWifiPostJson valid with escapes, priority, and share flag") {
        const char* js = "{\"ssid\":\"Zackee.NET\",\"pass\":\"a\\\"b\\\\c\",\"priority\":200,\"share\":true}";
        FL_REQUIRE(parseWifiPostJson(asBytes(js), creds, err, sizeof(err)));
        FL_CHECK_EQ(fl::strcmp(creds.mSsid, "Zackee.NET"), 0);
        FL_CHECK_EQ(fl::strcmp(creds.mPass, "a\"b\\c"), 0);
        FL_CHECK_EQ(creds.mPriority, 200u);
        FL_CHECK(creds.mShareWithPeers);
    }

    FL_SUBCASE("parseForgetPostJson valid and invalid") {
        char ssid[33] = {};
        FL_REQUIRE(parseForgetPostJson(asBytes("{\"ssid\":\"BackupNet\"}"), ssid, sizeof(ssid), err, sizeof(err)));
        FL_CHECK_EQ(fl::strcmp(ssid, "BackupNet"), 0);
        FL_CHECK(!parseForgetPostJson(asBytes("{}"), ssid, sizeof(ssid), err, sizeof(err)));
    }

    FL_SUBCASE("parseWifiPostJson rejects missing SSID") {
        FL_CHECK(!parseWifiPostJson(asBytes("{\"pass\":\"secret\"}"), creds, err, sizeof(err)));
        FL_CHECK(err[0] != '\0');
    }

    FL_SUBCASE("peer handoff JSON round-trip") {
        Credentials src;
        fl::memcpy(src.mSsid, "HomeNet", 8u);
        fl::memcpy(src.mPass, "hunter2!", 9u);
        src.mGeneration = 42u;
        src.mPriority = 180u;
        src.mHopsLeft = 3u;

        char buf[kPeerPostBufCap] = {};
        const size_t n = formatPeerWifiJson(src, "Kitchen", 2u, buf, sizeof(buf));
        FL_REQUIRE(n > 0u);

        Credentials dst;
        FL_REQUIRE(parsePeerWifiJson(asBytes(buf), dst, err, sizeof(err)));
        FL_CHECK_EQ(fl::strcmp(dst.mSsid, "HomeNet"), 0);
        FL_CHECK_EQ(fl::strcmp(dst.mPass, "hunter2!"), 0);
        FL_CHECK_EQ(fl::strcmp(dst.mFromPeer, "Kitchen"), 0);
        FL_CHECK_EQ(dst.mGeneration, 42u);
        FL_CHECK_EQ(dst.mPriority, 180u);
        FL_CHECK_EQ(dst.mHopsLeft, 2u);
        FL_CHECK(dst.mShareWithPeers);
    }

    FL_SUBCASE("LAN beacon JSON round-trip") {
        char buf[kBeaconBufCap] = {};
        const size_t n = formatBeaconJson("Kitchen", "192.168.1.33", -58, buf, sizeof(buf));
        FL_REQUIRE(n > 0u);

        BeaconMessage msg;
        FL_REQUIRE(parseBeaconJson(asBytes(buf), msg));
        FL_CHECK_EQ(fl::strcmp(msg.mName, "Kitchen"), 0);
        FL_CHECK_EQ(fl::strcmp(msg.mIp, "192.168.1.33"), 0);
        FL_CHECK_EQ(msg.mRssi, -58);

        FL_CHECK(!parseBeaconJson(asBytes("{\"t\":\"other\",\"name\":\"X\"}"), msg));
    }

    FL_SUBCASE("status, scan, and saved networks JSON formatting") {
        Snapshot snap;
        fl::memcpy(snap.mDeviceName, "Kitchen", 8u);
        fl::memcpy(snap.mApSsid, "FastLED-Kitchen-Setup", 22u);
        snap.mPortalActive = true;
        snap.mPeerCount = 2u;

        char sbuf[kStatusBufCap] = {};
        const size_t sn = formatStatusJson(snap, sbuf, sizeof(sbuf));
        FL_REQUIRE(sn > 0u);
        FL_CHECK(fl::strstr(sbuf, "\"device\":\"Kitchen\"") != nullptr);
        FL_CHECK(fl::strstr(sbuf, "\"ap_ssid\":\"FastLED-Kitchen-Setup\"") != nullptr);

        CredentialTable tbl;
        tbl.upsert("Zackee.NET", "topsecret", 200u, true);
        char nbuf[kNetworksBufCap] = {};
        const size_t nn = formatSavedNetworksJson(tbl, 1000u, nbuf, sizeof(nbuf));
        FL_REQUIRE(nn > 0u);
        FL_CHECK(fl::strstr(nbuf, "\"Zackee.NET\"") != nullptr);
        // Never leak plaintext password in /api/networks JSON!
        FL_CHECK(fl::strstr(nbuf, "topsecret") == nullptr);
    }
}

FL_TEST_CASE("wifi_portal - CredentialTable priority, eviction, CRC32 blob, and backoff") {
    CredentialTable tbl;

    FL_SUBCASE("CRC32 persistence round-trip and corruption rejection") {
        FL_REQUIRE(tbl.upsert("PrimaryWiFi", "pass1", 200u, true));
        FL_REQUIRE(tbl.upsert("BackupHotspot", "pass2", 80u, false));

        fl::u8 blob[kCredentialBlobCap] = {};
        const size_t blen = tbl.encodeBlob(fl::span<fl::u8>(blob, sizeof(blob)));
        FL_REQUIRE(blen > 0u);

        CredentialTable loaded;
        FL_REQUIRE(loaded.decodeBlob(fl::span<const fl::u8>(blob, blen)));
        FL_CHECK_EQ(loaded.count(), 2u);
        const NetworkRecord* r1 = loaded.find("PrimaryWiFi");
        FL_REQUIRE(r1 != nullptr);
        FL_CHECK_EQ(r1->mPriority, 200u);
        FL_CHECK(r1->mLastGood);

        // Corrupt 1 bit -> CRC32 MUST reject without wiping existing table
        blob[blen - 10u] ^= 0x01u;
        FL_CHECK(!loaded.decodeBlob(fl::span<const fl::u8>(blob, blen)));
        FL_CHECK_EQ(loaded.count(), 2u);
    }

    FL_SUBCASE("never evicts mLastGood when full") {
        FL_REQUIRE(tbl.upsert("AnchorLastGood", "p0", 50u, true));
        FL_REQUIRE(tbl.upsert("Net1", "p1", 100u, false));
        FL_REQUIRE(tbl.upsert("Net2", "p2", 120u, false));
        FL_REQUIRE(tbl.upsert("Net3", "p3", 140u, false));
        FL_REQUIRE(tbl.upsert("Net4", "p4", 160u, false));
        FL_REQUIRE(tbl.upsert("Net5", "p5", 180u, false));
        FL_CHECK_EQ(tbl.count(), kMaxSavedNetworks);

        // Adding a 7th network evicts lowest-priority non-mLastGood ("Net1"), keeps AnchorLastGood!
        FL_REQUIRE(tbl.upsert("Net6", "p6", 200u, false));
        FL_CHECK_EQ(tbl.count(), kMaxSavedNetworks);
        FL_CHECK(tbl.find("AnchorLastGood") != nullptr);
        FL_CHECK(tbl.find("Net1") == nullptr);
        FL_CHECK(tbl.find("Net6") != nullptr);
    }

    FL_SUBCASE("truncated binary exponential backoff, failover selection, and fast scan recovery") {
        FL_REQUIRE(tbl.upsert("Primary", "p1", 200u, true));
        FL_REQUIRE(tbl.upsert("Backup", "p2", 100u, false));

        ScanEntry scan[2];
        fl::memcpy(scan[0].mSsid, "Primary", 8u);
        scan[0].mRssi = -60;
        fl::memcpy(scan[1].mSsid, "Backup", 7u);
        scan[1].mRssi = -55;

        // Primary wins failover by priority even though Backup is 5 dB stronger
        NetworkRecord picked;
        FL_REQUIRE(tbl.selectFailoverCandidate(1000u, fl::span<const ScanEntry>(scan, 2u), picked));
        FL_CHECK_EQ(fl::strcmp(picked.mSsid, "Primary"), 0);

        // Primary fails (non-auth, e.g. AP rebooting) -> enters backoff -> failover selects Backup
        tbl.recordFailure("Primary", false, 1000u, 10000u, 300000u);
        const NetworkRecord* pri = tbl.find("Primary");
        FL_REQUIRE(pri != nullptr);
        FL_CHECK(tbl.isBackedOff(*pri, 2000u));
        FL_REQUIRE(tbl.selectFailoverCandidate(2000u, fl::span<const ScanEntry>(scan, 2u), picked));
        FL_CHECK_EQ(fl::strcmp(picked.mSsid, "Backup"), 0);

        // Anti-wedge fast recovery: Primary reappears strongly (-62 dBm) -> backoff clears!
        tbl.onScanObserved("Primary", -62, 3000u);
        pri = tbl.find("Primary");
        FL_REQUIRE(pri != nullptr);
        FL_CHECK(!tbl.isBackedOff(*pri, 3000u));

        // Strict auth failure does NOT clear backoff on scan (prevents hammering wrong password)
        tbl.recordFailure("Primary", true, 3000u, 10000u, 300000u);
        tbl.onScanObserved("Primary", -50, 4000u);
        pri = tbl.find("Primary");
        FL_REQUIRE(pri != nullptr);
        FL_CHECK(tbl.isBackedOff(*pri, 4000u));
    }
}

FL_TEST_CASE("wifi_portal - RoamController anti-hysteresis and anti-wedge safeguards") {
    CredentialTable tbl;
    tbl.upsert("Primary", "p1", 200u, false);
    tbl.upsert("Backup", "p2", 100u, true);
    tbl.upsert("PeerSamePrio", "p3", 100u, false);

    Options opts;
    opts.min_dwell_ms = 60000u;
    opts.roam_ttt_scans = 3u;
    opts.promote_min_rssi_dbm = -72;
    opts.sticky_rssi_dbm = -67;
    opts.rssi_hysteresis_dbm = 10;
    opts.max_switches_per_window = 3u;
    opts.switch_window_ms = 900000u;

    RoamController roam;
    roam.onConnected("Backup", -60, 0u);

    ScanEntry scan[2];
    fl::memcpy(scan[0].mSsid, "Primary", 8u);
    scan[0].mRssi = -58;
    fl::memcpy(scan[1].mSsid, "Backup", 7u);
    scan[1].mRssi = -60;
    NetworkRecord target;

    FL_SUBCASE("minimum dwell timer blocks premature switch") {
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                               30000u, opts, target));
    }

    FL_SUBCASE("3GPP Event A3 Time-to-Trigger requires 3 consecutive qualifying scans") {
        // Weak Primary (-80 dBm < -72 dBm floor) never qualifies
        scan[0].mRssi = -80;
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                               70000u, opts, target));

        // Strong Primary (-58 dBm) must sustain 3 consecutive scans
        scan[0].mRssi = -58;
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                               70000u, opts, target));  // TTT=1
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                               100000u, opts, target));  // TTT=2
        FL_REQUIRE(roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                                130000u, opts, target));  // TTT=3 -> SWITCH!
        FL_CHECK_EQ(fl::strcmp(target.mSsid, "Primary"), 0);
    }

    FL_SUBCASE("equal-priority sticky floor (-67 dBm) and +10 dB hysteresis prevent ping-pong") {
        ScanEntry eq_scan[1];
        fl::memcpy(eq_scan[0].mSsid, "PeerSamePrio", 13u);
        eq_scan[0].mRssi = -52;

        // Current Backup is comfortable (-60 dBm >= -67 dBm) -> NEVER roam to equal priority
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(eq_scan, 1u),
                                               70000u, opts, target));

        // Drop Backup EWMA below -67 dBm (-76 dBm) -> Peer at -68 dBm (+8 dB < +10 dB) still blocked!
        for (int k = 0; k < 12; ++k) roam.updateCurrentRssi(-76);
        FL_CHECK(roam.ewmaRssi() <= -74);
        eq_scan[0].mRssi = -68;
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(eq_scan, 1u),
                                               70000u, opts, target));
    }

    FL_SUBCASE("sliding-window anti-flap circuit breaker and OTA inhibit lock") {
        roam.recordSwitch(10000u);
        roam.recordSwitch(20000u);
        roam.recordSwitch(30000u);
        FL_CHECK(roam.isFlapBudgetExhausted(70000u, 3u, 900000u));
        // Even 3 strong scans of Primary are blocked while flap budget is exhausted
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                               70000u, opts, target));
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                               80000u, opts, target));
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                               90000u, opts, target));

        // Once 15-min window elapses, flap budget recovers, unless inhibited (e.g. during OTA)
        FL_CHECK(!roam.isFlapBudgetExhausted(1000000u, 3u, 900000u));
        roam.setInhibited(true);
        FL_CHECK(!roam.evaluateProactiveSwitch(tbl, "Backup", fl::span<const ScanEntry>(scan, 2u),
                                               1000000u, opts, target));
    }
}

FL_TEST_CASE("wifi_portal - PeerTable selection, dedup, generation tracking, and expiry") {
    PeerTable pt;
    pt.upsertOnlinePeer("Kitchen", "192.168.1.33", -55, 1000u);
    pt.upsertSetupPeer("Hallway", "FastLED-Hallway-Setup", -72, 1100u);
    pt.upsertSetupPeer("Demo", "FastLED-Demo-Setup", -48, 1200u);

    FL_CHECK_EQ(pt.count(), 3u);
    FL_CHECK_EQ(pt.countNeedingWifi(), 2u);

    PeerInfo next;
    FL_REQUIRE(pt.nextUnsharedSetupPeer(next));
    FL_CHECK_EQ(fl::strcmp(next.mName, "Demo"), 0);

    pt.markShared("FastLED-Demo-Setup", 1u);
    FL_CHECK_EQ(pt.countShared(), 1u);
    FL_REQUIRE(pt.nextUnsharedSetupPeer(next));
    FL_CHECK_EQ(fl::strcmp(next.mName, "Hallway"), 0);

    pt.markShared("FastLED-Hallway-Setup", 1u);
    FL_CHECK(!pt.nextUnsharedSetupPeer(next));

    pt.resetSharedForGeneration(2u);
    FL_CHECK_EQ(pt.countShared(), 0u);
    FL_CHECK(pt.nextUnsharedSetupPeer(next));

    pt.pruneExpired(100000u, 90000u);
    FL_CHECK_EQ(pt.count(), 0u);
}

FL_TEST_CASE("wifi_portal - CredentialTxn RAM-test commit, auth rollback, and timeout") {
    CredentialTxn txn;
    Credentials c;
    fl::memcpy(c.mSsid, "NewWiFi", 8u);
    fl::memcpy(c.mPass, "secret123", 10u);

    txn.start(c, 5000u, 15000u);
    FL_CHECK(txn.isActive());
    FL_CHECK_EQ(txn.onWifiConnected("OldWiFi"), TxnAction::NONE);
    FL_CHECK_EQ(txn.onWifiConnected("NewWiFi"), TxnAction::COMMIT);
    txn.markCommitted();
    FL_CHECK(!txn.isActive());

    txn.start(c, 0xFFFFFF00u, 1000u);
    FL_CHECK_EQ(txn.pollTimeout(0xFFFFFF80u), TxnAction::NONE);
    FL_CHECK_EQ(txn.pollTimeout(0x00000400u), TxnAction::ROLLBACK_TIMEOUT);

    txn.start(c, 100u, 15000u);
    FL_CHECK_EQ(txn.onAuthFailure(), TxnAction::ROLLBACK_AUTH_FAIL);
    txn.cancel();
    FL_CHECK(!txn.isActive());
}

FL_TEST_CASE("wifi_portal - embedded portal HTML and host NullWifiPortal sanity") {
    const char* html = portalHtml();
    FL_REQUIRE(html != nullptr);
    FL_CHECK_EQ(fl::strlen(html), portalHtmlLen());
    FL_CHECK(fl::strstr(html, "/api/status") != nullptr);
    FL_CHECK(fl::strstr(html, "/api/scan") != nullptr);
    FL_CHECK(fl::strstr(html, "/api/wifi") != nullptr);
    FL_CHECK(fl::strstr(html, "/api/networks") != nullptr);
    FL_CHECK(fl::strstr(html, "/api/forget") != nullptr);
    FL_CHECK(fl::strstr(html, "https://") == nullptr);

    fl::net::WifiPortal portal;
    FL_CHECK(!portal.isActive());
    FL_CHECK(!portal.isPortalActive());
    FL_CHECK(!portal.isWifiConnected());
    FL_CHECK(!portal.hasFleetKey());
    FL_CHECK_EQ(portal.status(), Status::IDLE);
}

FL_TEST_CASE("wifi_portal - SHA-256 and HMAC-SHA256 standard test vectors") {
    FL_SUBCASE("FIPS 180-4 SHA-256 vectors") {
        u8 digest[kFleetKeyBytes] = {};
        char hex[kFleetKeyHexLen + 1u] = {};

        // Empty string
        sha256(fl::span<const u8>(), fl::span<u8, kFleetKeyBytes>(digest));
        FL_REQUIRE(bytesToLowerHex(fl::span<const u8>(digest, sizeof(digest)),
                                   fl::span<char>(hex, sizeof(hex))));
        FL_CHECK_EQ(fl::strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855"), 0);

        // "abc"
        const u8 abc[] = {'a', 'b', 'c'};
        sha256(fl::span<const u8>(abc, sizeof(abc)), fl::span<u8, kFleetKeyBytes>(digest));
        FL_REQUIRE(bytesToLowerHex(fl::span<const u8>(digest, sizeof(digest)),
                                   fl::span<char>(hex, sizeof(hex))));
        FL_CHECK_EQ(fl::strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad"), 0);

        // 56-byte multi-block boundary vector
        const char* msg56 = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
        sha256(fl::span<const u8>(
                   static_cast<const u8*>(static_cast<const void*>(msg56)), fl::strlen(msg56)),
               fl::span<u8, kFleetKeyBytes>(digest));
        FL_REQUIRE(bytesToLowerHex(fl::span<const u8>(digest, sizeof(digest)),
                                   fl::span<char>(hex, sizeof(hex))));
        FL_CHECK_EQ(fl::strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1"), 0);
    }

    FL_SUBCASE("RFC 4231 HMAC-SHA256 test vectors") {
        u8 mac[kFleetKeyBytes] = {};
        char hex[kFleetKeyHexLen + 1u] = {};

        // Case 1: key = 20 bytes of 0x0b, data = "Hi There"
        u8 key1[20];
        fl::memset(key1, 0x0bu, sizeof(key1));
        const char* data1 = "Hi There";
        hmacSha256(fl::span<const u8>(key1, sizeof(key1)),
                   fl::span<const u8>(
                       static_cast<const u8*>(static_cast<const void*>(data1)), fl::strlen(data1)),
                   fl::span<u8, kFleetKeyBytes>(mac));
        FL_REQUIRE(bytesToLowerHex(fl::span<const u8>(mac, sizeof(mac)),
                                   fl::span<char>(hex, sizeof(hex))));
        FL_CHECK_EQ(fl::strcmp(hex, "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7"), 0);

        // Case 2: key = "Jefe", data = "what do ya want for nothing?"
        const char* key2 = "Jefe";
        const char* data2 = "what do ya want for nothing?";
        hmacSha256(fl::span<const u8>(
                       static_cast<const u8*>(static_cast<const void*>(key2)), fl::strlen(key2)),
                   fl::span<const u8>(
                       static_cast<const u8*>(static_cast<const void*>(data2)), fl::strlen(data2)),
                   fl::span<u8, kFleetKeyBytes>(mac));
        FL_REQUIRE(bytesToLowerHex(fl::span<const u8>(mac, sizeof(mac)),
                                   fl::span<char>(hex, sizeof(hex))));
        FL_CHECK_EQ(fl::strcmp(hex, "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843"), 0);
    }
}

FL_TEST_CASE("wifi_portal - cryptographic challenge-response and mutual peer-wifi proof") {
    u8 fleet_key[kFleetKeyBytes] = {};
    u8 wrong_key[kFleetKeyBytes] = {};
    FL_REQUIRE(deriveFleetKeyFromToken("fastled-owner-pairing-token-42",
                                       fl::span<u8, kFleetKeyBytes>(fleet_key)));
    FL_REQUIRE(deriveFleetKeyFromToken("attacker-different-token",
                                       fl::span<u8, kFleetKeyBytes>(wrong_key)));
    FL_CHECK(!constantTimeEquals(fl::span<const u8>(fleet_key, sizeof(fleet_key)),
                                 fl::span<const u8>(wrong_key, sizeof(wrong_key))));

    // Query parameter parsing for GET /api/peer-challenge?c=Demo-deadbeef
    const char* raw_req = "GET /api/peer-challenge?c=Demo-deadbeef&foo=1 HTTP/1.1\r\nHost: 192.168.4.1\r\n\r\n";
    HttpRequest req;
    FL_REQUIRE(parseHttpRequest(fl::span<const char>(raw_req, fl::strlen(raw_req)), req));
    FL_CHECK_EQ(fl::strcmp(req.mPath, "/api/peer-challenge"), 0);
    char client_str[kMaxChallengeClientLen + 1u] = {};
    FL_REQUIRE(extractQueryParam(req.mQuery, "c", client_str, sizeof(client_str)));
    FL_CHECK_EQ(fl::strcmp(client_str, "Demo-deadbeef"), 0);

    // Setup AP responds to client_str with keyed SHA-256 challenge proof
    char chal_proof[kFleetKeyHexLen + 1u] = {};
    FL_REQUIRE(computeChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                     "Kitchen", client_str,
                                     fl::span<char, kFleetKeyHexLen + 1u>(chal_proof)));
    FL_CHECK(verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                  "Kitchen", client_str, chal_proof));
    // Evil twin / wrong key / wrong name / wrong client string must fail
    FL_CHECK(!verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(wrong_key),
                                   "Kitchen", client_str, chal_proof));
    FL_CHECK(!verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                   "Hallway", client_str, chal_proof));
    FL_CHECK(!verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                   "Kitchen", "Demo-00000000", chal_proof));

    // JSON round-trip for GET /api/peer-challenge response
    char chal_json[kChallengeBufCap] = {};
    const char* server_nonce = "0123456789abcdef0123456789abcdef";
    const size_t cj_len = formatPeerChallengeJson("Kitchen", client_str, server_nonce,
                                                  chal_proof, chal_json, sizeof(chal_json));
    FL_REQUIRE(cj_len > 0u);
    PeerChallengeResponse parsed_chal;
    FL_REQUIRE(parsePeerChallengeJson(
        fl::span<const u8>(
            static_cast<const u8*>(static_cast<const void*>(chal_json)), cj_len),
        parsed_chal));
    FL_CHECK(parsed_chal.mHasAuth);
    FL_CHECK_EQ(fl::strcmp(parsed_chal.mName, "Kitchen"), 0);
    FL_CHECK_EQ(fl::strcmp(parsed_chal.mClient, client_str), 0);
    FL_CHECK_EQ(fl::strcmp(parsed_chal.mNonce, server_nonce), 0);
    FL_CHECK_EQ(fl::strcmp(parsed_chal.mProof, chal_proof), 0);

    // Sender computes mutual proof over server nonce + SSID + password
    Credentials out_creds;
    fl::strncpy(out_creds.mSsid, "EeroHome", sizeof(out_creds.mSsid) - 1u);
    fl::strncpy(out_creds.mPass, "super-secret-wifi", sizeof(out_creds.mPass) - 1u);
    fl::strncpy(out_creds.mNonce, server_nonce, sizeof(out_creds.mNonce) - 1u);
    out_creds.mGeneration = 7u;
    out_creds.mPriority = 180u;
    FL_REQUIRE(computePeerWifiProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                    "Demo", out_creds.mNonce, out_creds.mSsid, out_creds.mPass,
                                    fl::span<char, kFleetKeyHexLen + 1u>(out_creds.mProof)));

    char post_json[kPeerPostBufCap] = {};
    const size_t pj_len = formatPeerWifiJson(out_creds, "Demo", 2u, post_json, sizeof(post_json));
    FL_REQUIRE(pj_len > 0u);

    Credentials in_creds;
    char err_buf[48] = {};
    FL_REQUIRE(parsePeerWifiJson(
        fl::span<const u8>(
            static_cast<const u8*>(static_cast<const void*>(post_json)), pj_len),
        in_creds, err_buf, sizeof(err_buf)));
    FL_CHECK(verifyPeerWifiProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                 in_creds.mFromPeer, in_creds.mNonce,
                                 in_creds.mSsid, in_creds.mPass, in_creds.mProof));
    // Tampering password, SSID, nonce, or key must fail
    FL_CHECK(!verifyPeerWifiProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                  in_creds.mFromPeer, in_creds.mNonce,
                                  in_creds.mSsid, "tampered-pass", in_creds.mProof));
    FL_CHECK(!verifyPeerWifiProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                  in_creds.mFromPeer, "ffffffffffffffffffffffffffffffff",
                                  in_creds.mSsid, in_creds.mPass, in_creds.mProof));
    FL_CHECK(!verifyPeerWifiProof(fl::span<const u8, kFleetKeyBytes>(wrong_key),
                                  in_creds.mFromPeer, in_creds.mNonce,
                                  in_creds.mSsid, in_creds.mPass, in_creds.mProof));
}
