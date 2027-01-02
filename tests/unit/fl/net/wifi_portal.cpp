#include "test.h"

#include "fl/net/link/protocol.h"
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
    FL_CHECK_EQ(txn.pending().mPass[0], 0);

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


namespace {
constexpr const char* meshClient = "000102030405060708090a0b0c0d0e0f";
constexpr const char* meshNonce = "101112131415161718191a1b1c1d1e1f";

bool meshRandom(fl::span<char, 33> out) FL_NO_EXCEPT {
    static u8 counter = 0;
    u8 bytes[16] = {};
    bytes[0] = ++counter;
    return bytesToLowerHex(bytes, out);
}
}

FL_TEST_CASE("wifi_portal - Link and portal use the same pairing key") {
    u8 key[32] = {};
    FL_CHECK(!deriveFleetKeyFromToken("1234567890123456789", key));
    FL_REQUIRE(deriveFleetKeyFromToken("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq", key));
    u8 expected[32] = {};
    FL_REQUIRE(deriveFleetKeyFromToken(
        "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1", expected));
    FL_CHECK(constantTimeEquals(key, expected));
    fl::net::link::PollJob job;
    const char* claim = "{\"fleet_token\":\"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq\"}";
    FL_REQUIRE(fl::net::link::parseClaimResponse(claim, fl::strlen(claim), job));
    FL_REQUIRE(job.has_fleet_token);
    FL_REQUIRE(deriveFleetKeyFromToken(job.fleet_token, key));
    FL_CHECK(constantTimeEquals(key, expected));
    FL_REQUIRE(deriveFleetKeyFromToken(
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef", key));
    FL_CHECK_EQ(key[0], 1u);
    FL_CHECK_EQ(key[31], 0xefu);
}

FL_TEST_CASE("wifi_portal - one-shot encrypted credential handoff") {
    u8 key[32] = {1}, wrong[32] = {2};
    WifiChallenge server, client;
    char reply[kChallengeBufCap], post[kPeerPostBufCap];
    Credentials src, dst;
    CredentialTable table;
    fl::memcpy(src.mSsid, "Private", 8);
    fl::memcpy(src.mPass, "hunter2!", 9);
    src.mGeneration = 42;
    src.mPriority = 180;
    FL_CHECK_FALSE(server.issue({}, "Kitchen", meshClient, meshNonce, 1, reply));
    FL_CHECK_FALSE(server.issue(key, "Kitchen", "short", meshNonce, 1, reply));
    const size_t issued = server.issue(key, "Kitchen", meshClient, meshNonce, 1, reply);
    FL_REQUIRE(issued);
    FL_CHECK_FALSE(client.verify(wrong, "Kitchen", meshClient, asBytes(reply)));
    FL_CHECK_FALSE(client.verify(key, "Bedroom", meshClient, asBytes(reply)));
    FL_CHECK_FALSE(client.verify(key, "Kitchen", meshNonce, asBytes(reply)));
    for (const char* field : {"name","client","nonce","proof","auth"}) {
        char* p = const_cast<char*>(fl::strstr(reply, field));  // ok const cast: reply is a mutable local buffer
        FL_REQUIRE(p);
        p += fl::strlen(field) + 3;
        *p ^= 1;
        FL_CHECK_FALSE(client.verify(key, "Kitchen", meshClient, asBytes(reply)));
        *p ^= 1;
    }
    FL_REQUIRE(client.verify(key, "Kitchen", meshClient, asBytes(reply)));
    const size_t n = client.seal(key, "Demo", src, 2, post);
    FL_REQUIRE(n > 0);
    FL_CHECK_EQ(n, fl::strlen(post));
    FL_CHECK_FALSE(fl::strstr(post, src.mPass));
    FL_CHECK_FALSE(fl::strstr(post, src.mSsid));
    char extra[kPeerPostBufCap];
    FL_CHECK_FALSE(client.seal(key, "Demo", src, 2, extra));
    for (const char* field : {"v","from","client","nonce","box"}) {
        WifiChallenge attempt = server;
        char* p = const_cast<char*>(fl::strstr(post, field));  // ok const cast: post is a mutable local buffer
        FL_REQUIRE(p);
        p += fl::strlen(field) + (field[0] == 'v' ? 2 : 3);
        *p ^= 1;
        FL_CHECK_FALSE(attempt.open(key, asBytes(post), 2, table, dst));
        *p ^= 1;
        FL_CHECK_FALSE(attempt.open(key, asBytes(post), 2, table, dst));
    }
    WifiChallenge attempt = server;
    FL_CHECK_FALSE(attempt.open({}, asBytes(post), 2, table, dst));
    attempt = server;
    FL_CHECK_FALSE(attempt.open(wrong, asBytes(post), 2, table, dst));
    attempt = server;
    FL_CHECK_FALSE(attempt.open(key, asBytes(post), 2 + kChallengeNonceTtlMs, table, dst));
    attempt = server;
    FL_CHECK_FALSE(attempt.open(key, asBytes("{\"ssid\":\"Private\",\"pass\":\"hunter2!\"}"), 2, table, dst));
    attempt = server;
    FL_REQUIRE(server.open(key, asBytes(post), 2, table, dst));
    FL_CHECK_EQ(fl::strcmp(dst.mPass, src.mPass), 0);
    FL_CHECK_EQ(fl::strcmp(dst.mSsid, src.mSsid), 0);
    FL_CHECK_EQ(fl::strcmp(dst.mFromPeer, "Demo"), 0);
    FL_CHECK_EQ(dst.mHopsLeft, 2);
    FL_CHECK_EQ(dst.mPriority, 180);
    FL_CHECK_EQ(dst.mGeneration, 42);
    FL_CHECK(dst.mShareWithPeers);
    FL_CHECK_FALSE(dst.mShareChoiceMade);
    FL_CHECK_FALSE(server.open(key, asBytes(post), 2, table, dst));
    FL_REQUIRE(table.upsert("Private", "original", 42, true));
    FL_REQUIRE(table.setShareAllowed("Private", false));
    FL_CHECK_FALSE(attempt.open(key, asBytes(post), 2, table, dst));
    FL_CHECK_EQ(table.find("Private")->mPriority, 42);
    fl::memset(src.mPass, '"', 64);
    fl::memset(src.mSsid, '\\', 32);
    FL_REQUIRE(server.issue(key, "Kitchen", meshNonce, meshClient, 3, reply));
    FL_REQUIRE(client.verify(key, "Kitchen", meshNonce, asBytes(reply)));
    FL_CHECK_EQ(client.seal(key, "Demo", src, 0, post), n);
    FL_REQUIRE(server.open(key, asBytes(post), 4, table, dst));
    FL_CHECK(dst.mShareChoiceMade);
    FL_CHECK_FALSE(dst.mShareWithPeers);
    FL_CHECK_EQ(fl::strcmp(src.mPass, dst.mPass), 0);
}

FL_TEST_CASE("wifi_portal - a sibling cannot evict private records from a full table") {
    CredentialTable table;
    for (size_t i = 0; i < kMaxSavedNetworks; ++i) {
        char ssid[] = "Private0";
        ssid[7] += i;
        FL_REQUIRE(table.upsert(ssid, "original", 1, false));
        FL_REQUIRE(table.setShareAllowed(ssid, false));
    }
    Credentials incoming, result;
    fl::memcpy(incoming.mSsid, "Guest", 6);
    fl::memcpy(incoming.mPass, "replacement", 12);
    u8 key[32] = {1};
    WifiChallenge server, client;
    char reply[kChallengeBufCap], post[kPeerPostBufCap];
    FL_REQUIRE(server.issue(key,"Kitchen",meshClient,meshNonce,1,reply));
    FL_REQUIRE(client.verify(key,"Kitchen",meshClient,asBytes(reply)));
    FL_REQUIRE(client.seal(key,"Demo",incoming,1,post));
    FL_CHECK_FALSE(server.open(key,asBytes(post),2,table,result));
}

FL_TEST_CASE("wifi_portal - lost ACK retry uses new keys and rotation discards pending state") {
    u8 key[32] = {1}, rotated[32] = {2};
    PeerSessionTable a, b;
    PeerFloodGuard ga, gb;
    char wire[kBeaconBufCap], reply[kBeaconBufCap], ack[kBeaconBufCap], plain[161];
    PeerPacket packet, stale;
    const char* initiator = "AAAAAAAAAAAAAAAAAA";
    const char* responder = "BBBBBBBBBBBBBBBBBB";
    u8 first[32];
    for (u32 now : {1u, 12001u}) {
        FL_REQUIRE(a.start(key,initiator,responder,now,ga,meshRandom,wire));
        FL_REQUIRE(parsePeerPacket(asBytes(wire),packet));
        FL_REQUIRE_EQ(b.receive(key,responder,packet,"1",now,gb,meshRandom,reply,plain),
                      MeshAction::REPLY);
        FL_REQUIRE(parsePeerPacket(asBytes(reply),packet));
        FL_REQUIRE_EQ(a.receive(key,initiator,packet,"2",now,ga,meshRandom,ack,plain),
                      MeshAction::OPEN_REPLY);
        FL_REQUIRE(parsePeerPacket(asBytes(ack),packet));
        const auto* session = a.findEstablished(responder);
        FL_REQUIRE(session);
        if (now == 1) {
            stale = packet;
            fl::memcpy(first, session->mSend, sizeof(first));
            continue;
        }
        FL_CHECK_FALSE(constantTimeEquals(first, session->mSend));
        FL_CHECK_EQ(b.receive(key,responder,stale,"1",now,gb,meshRandom,reply,plain),MeshAction::DROP);
        FL_REQUIRE_EQ(b.receive(key,responder,packet,"1",now,gb,meshRandom,reply,plain),MeshAction::OPEN);
        char max_payload[kMaxPeerMessageLen + 1] = {};
        fl::memset(max_payload, 'x', kMaxPeerMessageLen);
        FL_REQUIRE(a.sealMessage(initiator,responder,max_payload,now,wire));
        FL_REQUIRE(parsePeerPacket(asBytes(wire),packet));
        FL_REQUIRE_EQ(b.receive(key,responder,packet,"1",now,gb,meshRandom,reply,plain),MeshAction::MESSAGE);
        FL_CHECK_EQ(fl::strcmp(plain,max_payload),0);
        FL_CHECK_EQ(b.receive(key,responder,packet,"1",now,gb,meshRandom,reply,plain),MeshAction::DROP);
        FL_CHECK_EQ(plain[0], 0);
        // Seed the live session near exhaustion without sending billions of datagrams.
        auto* live = const_cast<PeerSession*>(session);  // ok const cast: a owns mutable storage
        live->mTxSeq = 0xfffffffdu;
        FL_REQUIRE(a.sealMessage(initiator,responder,max_payload,now,wire));
        FL_REQUIRE(parsePeerPacket(asBytes(wire),packet));
        FL_CHECK_EQ(packet.mSeq,0xfffffffeu);
        FL_CHECK_FALSE(a.sealMessage(initiator,responder,max_payload,now,wire));
        FL_CHECK_EQ(live->mTxSeq,0xfffffffeu);
    }
    FL_REQUIRE(a.start(key,initiator,responder,12002,ga,meshRandom,wire));
    FL_REQUIRE(parsePeerPacket(asBytes(wire),packet));
    FL_REQUIRE_EQ(b.receive(key,responder,packet,"1",12002,gb,meshRandom,reply,plain),MeshAction::REPLY);
    FL_REQUIRE(parsePeerPacket(asBytes(reply),packet));
    a.clear();
    b.clear();
    FL_CHECK_EQ(b.countActive(),0);
    FL_CHECK_EQ(a.receive(rotated,initiator,packet,"2",12003,ga,meshRandom,ack,plain),MeshAction::DROP);
    FL_CHECK_EQ(a.receive(key,initiator,packet,"2",12003,ga,meshRandom,ack,plain),MeshAction::DROP);
}

FL_TEST_CASE("wifi_portal - signed callbacks survive an SOS flood") {
    BulletinMessage q[2], signed_msg;
    size_t n = 0;
    BulletinMessage sos;
    sos.mOp = BulletinOp::SOS_NEED_CREDS;
    enqueueBulletin(q, n, sos);
    enqueueBulletin(q, n, sos);
    signed_msg.mAuthenticated = true;
    signed_msg.mOp = BulletinOp::CREDS_READY;
    enqueueBulletin(q, n, signed_msg);
    FL_CHECK_EQ(n, 2u);
    FL_CHECK((q[0].mAuthenticated || q[1].mAuthenticated));
}

FL_TEST_CASE("wifi_portal - encrypted LAN packets and authenticated recovery") {
    u8 key[32] = {1}, wrong[32] = {2};
    PeerSessionTable a, b;
    PeerFloodGuard ga, gb;
    char wire[kBeaconBufCap], reply[kBeaconBufCap], ack[kBeaconBufCap];
    char plain[kMaxPeerMessageLen + 1] = {};
    PeerPacket c, r, p;
    using Action = MeshAction;
    FL_CHECK_FALSE(a.start({}, "A", "B", 1, ga, meshRandom, wire));
    const size_t started = a.start(key, "A", "B", 1, ga, meshRandom, wire);
    FL_REQUIRE(started);
    FL_REQUIRE(parsePeerPacket(asBytes(wire), c));
    auto receiveB = [&](const PeerPacket& packet) {
        return b.receive(key, "B", packet, "1", 2, gb, meshRandom, reply, plain);
    };
    auto receiveA = [&](const PeerPacket& packet) {
        return a.receive(key, "A", packet, "2", 2, ga, meshRandom, ack, plain);
    };
    FL_CHECK_EQ(b.receive({}, "B", c, "1", 2, gb, meshRandom, reply, plain), Action::DROP);
    FL_CHECK_EQ(b.receive(wrong, "B", c, "1", 2, gb, meshRandom, reply, plain), Action::DROP);
    for (char* f : {c.mFrom,c.mTo,c.mKeyHalf,c.mClient,c.mProof}) {
        *f ^= 1;
        FL_CHECK_EQ(receiveB(c), Action::DROP);
        *f ^= 1;
    }
    FL_CHECK_EQ(b.countActive(), 0);
    FL_REQUIRE_EQ(receiveB(c), Action::REPLY);
    FL_REQUIRE(parsePeerPacket(asBytes(reply), r));
    for (char* f : {r.mFrom,r.mTo,r.mKeyHalf,r.mClient,r.mProof,r.mNonce}) {
        *f ^= 1;
        FL_CHECK_EQ(receiveA(r), Action::DROP);
        *f ^= 1;
    }
    FL_CHECK_EQ(a.countEstablished(), 0);
    FL_REQUIRE_EQ(receiveA(r), Action::OPEN_REPLY);
    FL_CHECK_EQ(receiveA(r), Action::DROP);
    FL_REQUIRE(parsePeerPacket(asBytes(ack), p));
    for (char* f : {p.mFrom,p.mTo,p.mProof,p.mNonce}) {
        *f ^= 1;
        FL_CHECK_EQ(receiveB(p), Action::DROP);
        *f ^= 1;
    }
    FL_REQUIRE_EQ(receiveB(p), Action::OPEN);
    FL_CHECK_EQ(receiveB(p), Action::DROP);
    FL_REQUIRE(a.sealMessage("A","B","hunter2!",3,wire));
    FL_CHECK_FALSE(fl::strstr(wire, "hunter2!"));
    FL_REQUIRE(parsePeerPacket(asBytes(wire), p));
    for (char* f : {p.mFrom,p.mTo,p.mBox}) {
        *f ^= 1;
        FL_CHECK(receiveB(p) != Action::MESSAGE);
        *f ^= 1;
    }
    ++p.mSeq;
    FL_CHECK(receiveB(p) != Action::MESSAGE);
    --p.mSeq;
    PeerPacket reflected = p;
    reflected.mFrom[0] = 'B';
    reflected.mTo[0] = 'A';
    FL_CHECK(receiveA(reflected) != Action::MESSAGE);
    FL_REQUIRE_EQ(receiveB(p), Action::MESSAGE);
    FL_CHECK_EQ(fl::strcmp(plain,"hunter2!"),0);
    FL_CHECK(receiveB(p) != Action::MESSAGE);
    for (PeerPacketType type : {PeerPacketType::DENY,PeerPacketType::REKEY,PeerPacketType::CHALLENGE}) {
        PeerPacket forged = c;
        forged.mType = type;
        forged.mSeq = 1;
        forged.mProof[0] ^= 1;
        FL_CHECK_EQ(receiveB(forged), Action::DROP);
    }
    PeerPacket beacon = c;
    beacon.mType = PeerPacketType::BEACON;
    FL_CHECK_EQ(b.receive(key,"B",beacon,"9",4,gb,meshRandom,reply,plain), Action::CHALLENGE);
    FL_REQUIRE(b.findEstablished("A"));
    FL_CHECK_EQ(fl::strcmp(b.findEstablished("A")->mIp,"1"),0);
    FL_REQUIRE_EQ(receiveB(c), Action::REPLY);
    FL_CHECK_EQ(b.countPending(),1);
    FL_CHECK_EQ(b.countEstablished(),1);
    FL_CHECK_EQ(b.countActive(),2);
    char payload[kMaxPeerMessageLen + 1] = {};
    fl::memset(payload, '"', kMaxPeerMessageLen);
    char small[384];
    FL_CHECK_FALSE(b.sealMessage("B","A",payload,5,small));
    FL_REQUIRE(b.sealMessage("B","A",payload,6,wire));
    FL_REQUIRE(parsePeerPacket(asBytes(wire),p));
    FL_REQUIRE_EQ(receiveA(p),Action::MESSAGE);
    FL_CHECK_EQ(fl::strcmp(plain,payload),0);
    PeerSessionTable reboot;
    PeerFloodGuard gc;
    FL_REQUIRE_EQ(reboot.receive(key,"A",p,"2",7,gc,meshRandom,reply,plain),Action::REPLY);
    FL_REQUIRE(parsePeerPacket(asBytes(reply),r));
    FL_CHECK_EQ(r.mType,PeerPacketType::REKEY);
    ++r.mSeq;
    FL_CHECK_EQ(receiveB(r),Action::DROP);
    --r.mSeq;
    FL_CHECK_EQ(receiveB(r),Action::CHALLENGE);
    FL_CHECK(b.findEstablished("A"));
    FL_CHECK(b.remove("A"));
    FL_CHECK_EQ(b.countActive(),0);
    a.clear();
    FL_CHECK_FALSE(a.sealMessage("A","B","password",8,wire));
}

FL_TEST_CASE("wifi_portal - DENY requires an active matching challenge") {
    u8 key[32] = {1};
    PeerSessionTable a, b;
    PeerFloodGuard ga, gb;
    char wire[kBeaconBufCap], reply[kBeaconBufCap], plain[161];
    PeerPacket c, deny;
    for (int i = 0; i < 8; ++i) {
        char peer[] = "N0";
        peer[1] += i;
        FL_REQUIRE(b.upsertEstablished(peer,"1",key,meshNonce,1));
    }
    const size_t started = a.start(key,"A","B",1,ga,meshRandom,wire);
    FL_REQUIRE(started);
    FL_REQUIRE(parsePeerPacket(asBytes(wire),c));
    FL_REQUIRE_EQ(b.receive(key,"B",c,"1",2,gb,meshRandom,reply,plain), MeshAction::REPLY);
    FL_REQUIRE(parsePeerPacket(asBytes(reply),deny));
    FL_REQUIRE_EQ(deny.mType,PeerPacketType::DENY);
    deny.mProof[0] ^= 1;
    a.receive(key,"A",deny,"2",3,ga,meshRandom,wire,plain);
    FL_CHECK_FALSE(ga.isPeerBackedOff("B",3));
    deny.mProof[0] ^= 1;
    a.receive(key,"A",deny,"2",4,ga,meshRandom,wire,plain);
    FL_CHECK(ga.isPeerBackedOff("B",4));
    ga.clearPeerBackoff("B");
    a.receive(key,"A",deny,"2",5,ga,meshRandom,wire,plain);
    FL_CHECK_FALSE(ga.isPeerBackedOff("B",5));
}

FL_TEST_CASE("wifi_portal - challenge query") {
    // Query parameter parsing for GET /api/peer-challenge?c=Demo-deadbeef
    const char* raw_req = "GET /api/peer-challenge?c=Demo-deadbeef&foo=1 HTTP/1.1\r\nHost: 192.168.4.1\r\n\r\n";
    HttpRequest req;
    FL_REQUIRE(parseHttpRequest(fl::span<const char>(raw_req, fl::strlen(raw_req)), req));
    FL_CHECK_EQ(fl::strcmp(req.mPath, "/api/peer-challenge"), 0);
    char client_str[kMaxChallengeClientLen + 1u] = {};
    FL_REQUIRE(extractQueryParam(req.mQuery, "c", client_str, sizeof(client_str)));
    FL_CHECK_EQ(fl::strcmp(client_str, "Demo-deadbeef"), 0);
}

FL_TEST_CASE("wifi_portal - bidirectional P2P session key exchange and 8-device lock") {
    constexpr const char* kOwnerShaKey =
        "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";
    u8 fleet_key[kFleetKeyBytes] = {};
    FL_REQUIRE(deriveFleetKeyFromToken(kOwnerShaKey,
                                       fl::span<u8, kFleetKeyBytes>(fleet_key)));

    FL_SUBCASE("8-key tenure-protected LRU cache prevents thrash and protects ESTABLISHED peers") {
        PeerSessionTable tbl;
        // Fill 8 established peers at t=1000
        for (u8 i = 0u; i < 8u; ++i) {
            char name[16] = "Node0";
            name[4] = static_cast<char>('0' + i);
            FL_CHECK(tbl.upsertEstablished(name, "192.168.1.10",
                                           fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                           "0123456789abcdef0123456789abcdef", 1000u));
        }
        FL_CHECK_EQ(tbl.countEstablished(), 8u);

        // Within 30 s min tenure (t=5000): 9th peer must NOT cause thrashing eviction
        FL_CHECK(!tbl.upsertEstablished("Node8", "192.168.1.18",
                                        fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                        "0123456789abcdef0123456789abcdef", 5000u));
        // Uncompleted PENDING handshake flood must NEVER evict an ESTABLISHED peer
        FL_CHECK(!tbl.upsertPending("Attacker", "192.168.1.99",
                                    fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                    "0123456789abcdef0123456789abcdef", 40000u));

        // Keep Node1..Node7 active at t=30000 while Node0 stays idle since t=1000
        for (u8 i = 1u; i < 8u; ++i) {
            char name[16] = "Node0";
            name[4] = static_cast<char>('0' + i);
            tbl.touch(name, "192.168.1.10", 30000u);
        }

        // At t=35000 (Node0 idle 34 s >= 30 s tenure): Node8 gracefully rotates out Node0!
        FL_CHECK(tbl.upsertEstablished("Node8", "192.168.1.18",
                                       fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                       "0123456789abcdef0123456789abcdef", 35000u));
        FL_CHECK_EQ(tbl.countEstablished(), 8u);
        FL_CHECK(tbl.findEstablished("Node0") == nullptr);
        FL_CHECK(tbl.findEstablished("Node8") != nullptr);
        FL_CHECK(tbl.findEstablished("Node1") != nullptr);

        // Pending handshake cap: at most kMaxPendingPeerSessions (2) concurrent PENDING slots
        PeerSessionTable fresh;
        FL_CHECK(fresh.upsertPending("P1", "192.168.1.21",
                                     fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                     "0123456789abcdef0123456789abcdef", 1000u));
        FL_CHECK(fresh.upsertPending("P2", "192.168.1.22",
                                     fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                     "0123456789abcdef0123456789abcdef", 1000u));
        FL_CHECK(!fresh.upsertPending("P3", "192.168.1.23",
                                      fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                      "0123456789abcdef0123456789abcdef", 1500u));
        FL_CHECK_EQ(fresh.countPending(), 2u);

        // Inactive sessions expire cleanly after TTL (reproducible on demand)
        FL_CHECK_EQ(tbl.pruneExpired(35000u + kPeerSessionExpiryMs + 1u), 8u);
        FL_CHECK_EQ(tbl.countEstablished(), 0u);
    }

    FL_SUBCASE("SwarmEstimator tracks N > 8 swarm size and resists single-IP spam") {
        SwarmEstimator est;
        // 20 real peers on 20 distinct IPs -> estimate ~20 even with only 8 keys cached
        for (int i = 0; i < 20; ++i) {
            char ip[16] = {};
            fl::snprintf(ip, sizeof(ip), "192.168.1.%d", 10 + i);
            est.observeIp(ip, 1000u);
        }
        const u16 sz = est.estimateSwarmSize(2000u);
        FL_CHECK(sz >= 14u);
        FL_CHECK(sz <= 28u);

        // Self-healing decay after 2 full epochs of silence
        FL_CHECK_EQ(est.estimateSwarmSize(1000u + kSwarmEpochMs * 2u + 1u), 0u);

        // Single bad-actor IP spamming 100 beacons only sets 1 bit
        SwarmEstimator spam_est;
        for (int i = 0; i < 100; ++i) {
            spam_est.observeIp("192.168.1.99", 5000u);
        }
        FL_CHECK_EQ(spam_est.estimateObserved(5000u), 1u);
    }

    FL_SUBCASE("PeerFloodGuard quarantines bad-actor rapid name-flood and self-heals") {
        PeerFloodGuard guard;
        // Bad actor on 192.168.1.99 advertises 3 distinct names rapidly -> quarantined on #3!
        FL_CHECK(guard.allowInbound("192.168.1.99", "Fake-01", 1000u));
        FL_CHECK(guard.allowInbound("192.168.1.99", "Fake-02", 1100u));
        FL_CHECK(!guard.allowInbound("192.168.1.99", "Fake-03", 1200u));
        FL_CHECK(guard.isIpQuarantined("192.168.1.99", 1200u));
        FL_CHECK_EQ(guard.quarantinedIpCount(1200u), 1u);

        // Further spam packets are dropped immediately
        for (int i = 4; i < 20; ++i) {
            char nm[16] = {};
            fl::snprintf(nm, sizeof(nm), "Fake-%02d", i);
            FL_CHECK(!guard.allowInbound("192.168.1.99", nm, 1200u + static_cast<u32>(i * 10)));
        }
        FL_CHECK(guard.droppedPackets() >= 17u);

        // Legitimate neighbor on a different IP is completely unaffected
        FL_CHECK(guard.allowInbound("192.168.1.50", "Kitchen", 1500u));
        FL_CHECK(!guard.isIpQuarantined("192.168.1.50", 1500u));

        // Self-healing: after 60 s quarantine expires, IP is allowed again
        const u32 healed_t = 1200u + kQuarantineBaseMs + 100u;
        FL_CHECK(!guard.isIpQuarantined("192.168.1.99", healed_t));
        FL_CHECK(guard.allowInbound("192.168.1.99", "RecoveredNode", healed_t));

        // Global handshake & rekey token buckets cap storm rates
        for (u8 i = 0u; i < kGlobalMaxHandshakesPerWindow; ++i) {
            FL_CHECK(guard.allowGlobalHandshake(200000u));
        }
        FL_CHECK(!guard.allowGlobalHandshake(200100u));
        for (u8 i = 0u; i < kGlobalMaxRekeysPerWindow; ++i) {
            FL_CHECK(guard.allowGlobalRekey(200000u));
        }
        FL_CHECK(!guard.allowGlobalRekey(200100u));

        // Per-peer exponential rejoin backoff on busy/deny
        guard.recordPeerBackoff("BusyNode", 300000u);
        FL_CHECK(guard.isPeerBackedOff("BusyNode", 301000u));
        FL_CHECK(!guard.isPeerBackedOff("BusyNode", 300000u + kRejoinBackoffMaxMs + 1u));
    }

    FL_SUBCASE("PeerTable deduplicates online peers by IP against single-IP name spam") {
        PeerTable pt;
        pt.upsertOnlinePeer("Real1", "192.168.1.11", -55, 1000u);
        pt.upsertOnlinePeer("SpamA", "192.168.1.99", -60, 1000u);
        pt.upsertOnlinePeer("SpamB", "192.168.1.99", -60, 1010u);
        pt.upsertOnlinePeer("SpamC", "192.168.1.99", -60, 1020u);
        FL_CHECK_EQ(pt.count(), 2u);
    }

    FL_SUBCASE("PeerHealScheduler periodic self-heal dwell, OTA inhibit, stagger, and evil-twin cooldown") {
        Options opts;
        opts.enable_peer_sharing = true;
        opts.enable_periodic_peer_heal = true;
        opts.min_dwell_ms = 60000u;
        opts.peer_heal_scan_interval_ms = 120000u;
        opts.peer_heal_cooldown_ms = 180000u;

        PeerHealScheduler sched;
        sched.reset("Demo", 0u);
        sched.onOnline(1000u);
        const u32 stagger = sched.staggerMs();
        FL_CHECK(stagger <= kPeerHealStaggerMaxMs);

        // Must NOT scan during initial online dwell
        FL_CHECK(!sched.shouldStartScan(1000u + 30000u, true, false, opts));
        // Must NOT scan while OTA inhibit is active
        FL_CHECK(!sched.shouldStartScan(1000u + opts.min_dwell_ms + stagger + 1000u,
                                        true, true, opts));
        // Once dwell + stagger passes and not inhibited -> triggers periodic self-heal scan!
        const u32 first_scan = 1000u + opts.min_dwell_ms + stagger + 1000u;
        FL_CHECK(sched.shouldStartScan(first_scan, true, false, opts));
        // Immediately afterward -> respects peer_heal_scan_interval_ms + stagger
        FL_CHECK(!sched.shouldStartScan(first_scan + 60000u, true, false, opts));
        FL_CHECK(sched.shouldStartScan(first_scan + opts.peer_heal_scan_interval_ms + stagger,
                                       true, false, opts));

        // Selects strongest distressed FastLED-*-Setup peer not on cooldown
        PeerTable pt;
        pt.upsertSetupPeer("Hallway", "FastLED-Hallway-Setup", -58, first_scan);
        pt.upsertSetupPeer("Garage", "FastLED-Garage-Setup", -74, first_scan);
        PeerInfo chosen;
        FL_REQUIRE(sched.selectDistressedPeer(pt, first_scan, chosen));
        FL_CHECK_EQ(fl::strcmp(chosen.mApSsid, "FastLED-Hallway-Setup"), 0);

        // Failed / evil-twin challenge puts Hallway on exponential cooldown -> picks Garage next
        sched.recordAttempt("FastLED-Hallway-Setup", false, first_scan, opts.peer_heal_cooldown_ms);
        FL_CHECK(sched.isOnCooldown("FastLED-Hallway-Setup", first_scan + 10000u));
        FL_REQUIRE(sched.selectDistressedPeer(pt, first_scan + 10000u, chosen));
        FL_CHECK_EQ(fl::strcmp(chosen.mApSsid, "FastLED-Garage-Setup"), 0);

        // Second consecutive failure doubles cooldown (180 s -> 360 s)
        const u32 t2 = first_scan + opts.peer_heal_cooldown_ms + 100u;
        FL_CHECK(!sched.isOnCooldown("FastLED-Hallway-Setup", t2));
        sched.recordAttempt("FastLED-Hallway-Setup", false, t2, opts.peer_heal_cooldown_ms);
        FL_CHECK(sched.isOnCooldown("FastLED-Hallway-Setup", t2 + 250000u));
        FL_CHECK(!sched.isOnCooldown("FastLED-Hallway-Setup", t2 + 360001u));
    }
}

FL_TEST_CASE("wifi_portal - recovery limits and timer rollover") {
    FL_SUBCASE("maximum failure threshold triggers and saturates") {
        Options opts;
        opts.zombie_timeout_ms = 1u;
        opts.zombie_fail_threshold = 255u;
        LinkHealthWatchdog wd;
        wd.onOnline(0u);
        for (u32 i = 1u; i <= 254u; ++i) wd.reportHealth(false, i);
        FL_CHECK_EQ(wd.evaluate(254u, true, false, opts), HealthAction::NONE);
        wd.reportHealth(false, 255u);
        FL_CHECK_EQ(wd.evaluate(255u, true, false, opts), HealthAction::SOFT_RECONNECT);
        wd.reportHealth(false, 256u);
        FL_CHECK_EQ(wd.consecutiveFailures(), 255u);
    }

    FL_SUBCASE("oversized flap budget stays bounded and expired history cannot revive") {
        RoamController roam;
        for (u32 i = 0u; i < 8u; ++i) roam.recordSwitch(i);
        FL_CHECK(roam.isFlapBudgetExhausted(10u, 9u, 100u));
        FL_CHECK(!roam.isFlapBudgetExhausted(110u, 1u, 100u));
        FL_CHECK(!roam.isFlapBudgetExhausted(10u, 1u, 100u));
    }

    FL_SUBCASE("pruning between attempts preserves exponential backoff") {
        PeerFloodGuard guard;
        guard.recordPeerBackoff("Busy", 0u);
        guard.prune(6000u);
        FL_CHECK(!guard.isPeerBackedOff("Busy", 6000u));
        guard.recordPeerBackoff("Busy", 6000u);
        FL_CHECK(guard.isPeerBackedOff("Busy", 12000u));
        guard.clearPeerBackoff("Busy");
        FL_CHECK(!guard.isPeerBackedOff("Busy", 12000u));

        PeerHealScheduler sched;
        sched.recordAttempt("Setup", false, 0u, 1000u);
        sched.prune(1100u);
        FL_CHECK(!sched.isOnCooldown("Setup", 1100u));
        sched.recordAttempt("Setup", false, 1100u, 1000u);
        FL_CHECK(sched.isOnCooldown("Setup", 2200u));
        sched.recordAttempt("Setup", true, 3200u, 1000u);
        FL_CHECK(!sched.isOnCooldown("Setup", 4200u));
    }
}

FL_TEST_CASE("wifi_portal - Round 1 Anti-Wedge: LinkHealthWatchdog and pinned golden credentials") {
    FL_SUBCASE("LinkHealthWatchdog progressive escalation, OTA inhibit, cooldown, and recovery") {
        Options opts;
        opts.zombie_timeout_ms = 90000u;
        opts.zombie_fail_threshold = 3u;
        opts.health_escalation_cooldown_ms = 60000u;

        LinkHealthWatchdog wd;
        wd.onOnline(1000u);
        FL_CHECK(!wd.isZombie());
        FL_CHECK_EQ(wd.escalationLevel(), 0u);

        // Healthy reports keep watchdog calm
        wd.reportHealth(true, 10000u);
        FL_CHECK_EQ(wd.evaluate(10000u, true, false, opts), HealthAction::NONE);

        // Failures below threshold or before zombie_timeout_ms do not trigger yet
        wd.reportHealth(false, 20000u);
        wd.reportHealth(false, 40000u);
        FL_CHECK_EQ(wd.evaluate(40000u, true, false, opts), HealthAction::NONE);
        wd.reportHealth(false, 60000u);  // 3rd failure, only 40 s elapsed since first fail
        FL_CHECK_EQ(wd.evaluate(60000u, true, false, opts), HealthAction::NONE);

        // Inhibited (e.g. active OTA download) must NEVER interrupt even past timeout
        FL_CHECK_EQ(wd.evaluate(120000u, true, true, opts), HealthAction::NONE);

        // Past zombie_timeout_ms (20000 + 90000 = 110000) and >= 3 failures -> Level 1 SOFT_RECONNECT
        FL_CHECK_EQ(wd.evaluate(120000u, true, false, opts), HealthAction::SOFT_RECONNECT);
        FL_CHECK(wd.isZombie());
        FL_CHECK_EQ(wd.escalationLevel(), 1u);

        // Within cooldown (60 s) -> suppressed (no thrashing)
        wd.reportHealth(false, 130000u);
        FL_CHECK_EQ(wd.evaluate(150000u, true, false, opts), HealthAction::NONE);

        // After cooldown + still failing -> Level 2 RADIO_CYCLE_FAILOVER
        wd.reportHealth(false, 185000u);
        FL_CHECK_EQ(wd.evaluate(185000u, true, false, opts), HealthAction::RADIO_CYCLE_FAILOVER);
        FL_CHECK_EQ(wd.escalationLevel(), 2u);

        // After cooldown + still failing -> Level 3 OPEN_PORTAL_SOS
        wd.reportHealth(false, 250000u);
        FL_CHECK_EQ(wd.evaluate(250000u, true, false, opts), HealthAction::OPEN_PORTAL_SOS);
        FL_CHECK_EQ(wd.escalationLevel(), 3u);

        // Any healthy report immediately clears zombie state and escalation
        wd.reportHealth(true, 260000u);
        FL_CHECK(!wd.isZombie());
        FL_CHECK_EQ(wd.escalationLevel(), 0u);
        FL_CHECK_EQ(wd.consecutiveFailures(), 0u);
    }

    FL_SUBCASE("CredentialTable pinned golden credential survives eviction and v2/v1 blob round-trip") {
        CredentialTable tbl;
        FL_REQUIRE(tbl.upsert("GoldenHome", "homepass", 50u, false));
        FL_REQUIRE(tbl.pin("GoldenHome", true));
        FL_REQUIRE(tbl.upsert("TempGuest", "guestpass", 180u, true));
        FL_REQUIRE(tbl.upsert("Net2", "p2", 100u, false));
        FL_REQUIRE(tbl.upsert("Net3", "p3", 110u, false));
        FL_REQUIRE(tbl.upsert("Net4", "p4", 120u, false));
        FL_REQUIRE(tbl.upsert("Net5", "p5", 130u, false));
        FL_CHECK_EQ(tbl.count(), kMaxSavedNetworks);

        // Adding a 7th network must NOT evict GoldenHome (pinned) OR TempGuest (mLastGood);
        // it must evict Net2 (lowest priority unpinned non-last-good).
        FL_REQUIRE(tbl.upsert("Net6", "p6", 200u, false));
        const NetworkRecord* g_before = tbl.find("GoldenHome");
        FL_REQUIRE(g_before != nullptr);
        FL_CHECK(g_before->mPinned);
        FL_CHECK(tbl.find("TempGuest") != nullptr);
        FL_CHECK(tbl.find("Net2") == nullptr);

        // v2 CRC32 blob round-trip preserves mPinned
        fl::u8 blob[kCredentialBlobCap] = {};
        const size_t blen = tbl.encodeBlob(fl::span<fl::u8>(blob, sizeof(blob)));
        FL_REQUIRE(blen > 0u);

        CredentialTable loaded;
        FL_REQUIRE(loaded.decodeBlob(fl::span<const fl::u8>(blob, blen)));
        const NetworkRecord* g = loaded.find("GoldenHome");
        FL_REQUIRE(g != nullptr);
        FL_CHECK(g->mPinned);
        const NetworkRecord* t = loaded.find("TempGuest");
        FL_REQUIRE(t != nullptr);
        FL_CHECK(!t->mPinned);
        FL_CHECK(t->mLastGood);
    }
}

FL_TEST_CASE("wifi_portal - Round 2 SSID Bulletin Punch-Through (FLB1-*), Single-AP Mux, and Non-Duplicate SSIDs") {
    u8 fleet_key[kFleetKeyBytes] = {};
    u8 rogue_key[kFleetKeyBytes] = {};
    FL_REQUIRE(deriveFleetKeyFromToken("fastled-fleet-secret-2026",
                                       fl::span<u8, kFleetKeyBytes>(fleet_key)));
    FL_REQUIRE(deriveFleetKeyFromToken("wrong-rogue-key-9999",
                                       fl::span<u8, kFleetKeyBytes>(rogue_key)));

    FL_SUBCASE("FLB1-* SSID encode/decode fits <=32 ASCII bytes and authenticates with fleet key") {
        char ssid[33] = {};
        const u16 src_hash = bulletinNodeHash("Demo");
        const u16 target_hash = bulletinNodeHash("Bathroom-Hallway");
        FL_CHECK(src_hash != 0u);
        FL_CHECK(target_hash != 0u);

        const size_t n = formatBulletinSsid(
            BulletinOp::RECONNECT_NUDGE, 0x002Au, src_hash, target_hash,
            fl::span<const u8, kFleetKeyBytes>(fleet_key), true,
            ssid, sizeof(ssid));
        FL_REQUIRE(n > 0u);
        FL_CHECK(n <= 32u);
        FL_CHECK(isBulletinSsid(ssid));
        FL_CHECK(!isBulletinSsid("FastLED-Demo-Setup"));
        FL_CHECK(!isBulletinSsid("Zackee.NET"));

        BulletinMessage msg;
        FL_REQUIRE(parseBulletinSsid(ssid, -63, msg));
        FL_CHECK_EQ(msg.mOp, BulletinOp::RECONNECT_NUDGE);
        FL_CHECK_EQ(msg.mSeq, 0x002Au);
        FL_CHECK_EQ(msg.mSourceHash, src_hash);
        FL_CHECK_EQ(msg.mArg, target_hash);
        FL_CHECK_EQ(msg.mRssi, -63);

        // Valid fleet key verifies; rogue key and tampered bytes fail closed!
        FL_CHECK(verifyBulletinSignature(
            fl::span<const u8, kFleetKeyBytes>(fleet_key), msg));
        FL_CHECK(!verifyBulletinSignature(
            fl::span<const u8, kFleetKeyBytes>(rogue_key), msg));

        BulletinMessage tampered = msg;
        tampered.mArg ^= 0x0001u;
        FL_CHECK(!verifyBulletinSignature(
            fl::span<const u8, kFleetKeyBytes>(fleet_key), tampered));
    }

    FL_SUBCASE("BulletinInbox rejects forged control beacons, replays, self-echo, and 500-beacon floods") {
        BulletinInbox inbox;
        const u16 my_hash = bulletinNodeHash("Bathroom-Hallway");
        const u16 peer_hash = bulletinNodeHash("Demo");
        const u16 other_hash = bulletinNodeHash("Kitchen");

        // 1. Forged RECONNECT_NUDGE signed with rogue key MUST be rejected
        char forged[33] = {};
        FL_REQUIRE(formatBulletinSsid(
            BulletinOp::RECONNECT_NUDGE, 1u, peer_hash, my_hash,
            fl::span<const u8, kFleetKeyBytes>(rogue_key), true,
            forged, sizeof(forged)) > 0u);
        BulletinMessage parsed;
        FL_REQUIRE(parseBulletinSsid(forged, -55, parsed));
        FL_CHECK(!inbox.accept(parsed, my_hash,
                               fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 1000u));

        // 2. Valid fleet-signed RECONNECT_NUDGE directed to another node is ignored
        char for_other[33] = {};
        FL_REQUIRE(formatBulletinSsid(
            BulletinOp::RECONNECT_NUDGE, 1u, peer_hash, other_hash,
            fl::span<const u8, kFleetKeyBytes>(fleet_key), true,
            for_other, sizeof(for_other)) > 0u);
        FL_REQUIRE(parseBulletinSsid(for_other, -55, parsed));
        FL_CHECK(!inbox.accept(parsed, my_hash,
                               fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 1100u));

        // 3. Valid fleet-signed RECONNECT_NUDGE directed to us (or broadcast 0x0000) is accepted!
        char valid_nudge[33] = {};
        FL_REQUIRE(formatBulletinSsid(
            BulletinOp::RECONNECT_NUDGE, 1u, peer_hash, my_hash,
            fl::span<const u8, kFleetKeyBytes>(fleet_key), true,
            valid_nudge, sizeof(valid_nudge)) > 0u);
        FL_REQUIRE(parseBulletinSsid(valid_nudge, -58, parsed));
        FL_CHECK(inbox.accept(parsed, my_hash,
                              fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 1200u));
        FL_CHECK(parsed.mAuthenticated);

        // 4. Replay of same seq=1 is rejected!
        FL_CHECK(!inbox.accept(parsed, my_hash,
                               fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 1300u));

        // 5. Self-echo (source == my_hash) is always rejected
        char self_echo[33] = {};
        FL_REQUIRE(formatBulletinSsid(
            BulletinOp::BULLETIN_CHECK, 2u, my_hash, 0x0042u,
            fl::span<const u8, kFleetKeyBytes>(fleet_key), true,
            self_echo, sizeof(self_echo)) > 0u);
        FL_REQUIRE(parseBulletinSsid(self_echo, -40, parsed));
        FL_CHECK(!inbox.accept(parsed, my_hash,
                               fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 1400u));

        // 6. Signed BULLETIN_CHECK with topic code 0x0042 punches through cleanly!
        char valid_check[33] = {};
        FL_REQUIRE(formatBulletinSsid(
            BulletinOp::BULLETIN_CHECK, 2u, peer_hash, 0x0042u,
            fl::span<const u8, kFleetKeyBytes>(fleet_key), true,
            valid_check, sizeof(valid_check)) > 0u);
        FL_REQUIRE(parseBulletinSsid(valid_check, -62, parsed));
        FL_CHECK(inbox.accept(parsed, my_hash,
                              fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 1500u));
        FL_CHECK_EQ(parsed.mArg, 0x0042u);

        // 7. Unkeyed SOS_NEED_CREDS is discoverable (with mAuthenticated == false)
        char open_sos[33] = {};
        FL_REQUIRE(formatBulletinSsid(
            BulletinOp::SOS_NEED_CREDS, 1u, other_hash, 0u,
            fl::span<const u8, kFleetKeyBytes>(fleet_key), false,
            open_sos, sizeof(open_sos)) > 0u);
        FL_REQUIRE(parseBulletinSsid(open_sos, -70, parsed));
        FL_CHECK(inbox.accept(parsed, my_hash,
                              fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 1600u));
        FL_CHECK(!parsed.mAuthenticated);

        // 8. 500-beacon unauthenticated SOS flood in one scan is strictly capped
        //    AND CANNOT starve or evict authenticated fleet-signed beacons!
        inbox.beginScan();
        u32 accepted_in_flood = 0u;
        for (u16 i = 10u; i < 510u; ++i) {
            char flood_ssid[33] = {};
            const u16 fake_src = static_cast<u16>(0x1000u + i);
            formatBulletinSsid(BulletinOp::SOS_NEED_CREDS, 1u, fake_src, 0u,
                               fl::span<const u8, kFleetKeyBytes>(fleet_key), false,
                               flood_ssid, sizeof(flood_ssid));
            BulletinMessage fm;
            if (parseBulletinSsid(flood_ssid, -75, fm) &&
                inbox.accept(fm, my_hash,
                             fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 2000u)) {
                ++accepted_in_flood;
            }
        }
        FL_CHECK(accepted_in_flood <= kMaxBulletinsPerScan);

        // Even right after 500 unauthenticated SOS beacons in the SAME scan:
        // (a) A legitimate signed BULLETIN_CHECK (seq=3) MUST STILL be accepted (not starved!)
        char signed_after_flood[33] = {};
        FL_REQUIRE(formatBulletinSsid(
            BulletinOp::BULLETIN_CHECK, 3u, peer_hash, 0x0077u,
            fl::span<const u8, kFleetKeyBytes>(fleet_key), true,
            signed_after_flood, sizeof(signed_after_flood)) > 0u);
        FL_REQUIRE(parseBulletinSsid(signed_after_flood, -60, parsed));
        FL_CHECK(inbox.accept(parsed, my_hash,
                              fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 2005u));
        // (b) Replaying old seq=1 RECONNECT_NUDGE MUST STILL be rejected (mAuthDedup untouched!)
        FL_REQUIRE(parseBulletinSsid(valid_nudge, -58, parsed));
        FL_CHECK(!inbox.accept(parsed, my_hash,
                               fl::span<const u8, kFleetKeyBytes>(fleet_key), true, 2010u));

        // 9. Anti-thrash nudge cooldown prevents rapid reconnect storms
        FL_CHECK(inbox.canExecuteNudge(5000u));
        inbox.recordNudgeExecuted(5000u);
        FL_CHECK(!inbox.canExecuteNudge(10000u));
        FL_CHECK(inbox.canExecuteNudge(5000u + kBulletinNudgeCooldownMs + 1u));
    }

    FL_SUBCASE("SoftApBeaconMux time-slices single SoftAP without kicking connected clients") {
        SoftApBeaconMux mux;
        mux.reset(1000u);

        // Starts in SETUP_PORTAL mode
        FL_CHECK_EQ(mux.activeRole(), SoftApRole::SETUP_PORTAL);
        // After 25 s with ZERO clients and ZERO recent HTTP -> switches to SOS_BULLETIN
        FL_CHECK(mux.tick(27000u, true, 0u, false));
        FL_CHECK_EQ(mux.activeRole(), SoftApRole::SOS_BULLETIN);
        // After 5 s in SOS_BULLETIN -> returns cleanly to SETUP_PORTAL
        FL_CHECK(mux.tick(33000u, true, 0u, false));
        FL_CHECK_EQ(mux.activeRole(), SoftApRole::SETUP_PORTAL);

        // When a phone or sibling IS connected (ap_sta_count > 0) or HTTP is active ->
        // MUST NEVER switch away from SETUP_PORTAL!
        FL_CHECK(!mux.tick(70000u, true, 1u, false));
        FL_CHECK_EQ(mux.activeRole(), SoftApRole::SETUP_PORTAL);
        FL_CHECK(!mux.tick(95000u, true, 0u, true));
        FL_CHECK_EQ(mux.activeRole(), SoftApRole::SETUP_PORTAL);
    }

    FL_SUBCASE("CredentialTable::selectAlternateCandidate handles non-duplicate distinct SSIDs") {
        CredentialTable tbl;
        FL_REQUIRE(tbl.upsert("HomeNet-A", "pass1", 200u, true));
        FL_REQUIRE(tbl.upsert("HomeNet-B", "pass2", 180u, false));
        FL_REQUIRE(tbl.upsert("GuestBackup", "pass3", 80u, false));

        ScanEntry scan[3];
        fl::memcpy(scan[0].mSsid, "HomeNet-A", 10u);
        scan[0].mRssi = -50;
        fl::memcpy(scan[1].mSsid, "HomeNet-B", 10u);
        scan[1].mRssi = -42;
        fl::memcpy(scan[2].mSsid, "GuestBackup", 12u);
        scan[2].mRssi = -60;

        // Currently wedged on HomeNet-A -> selects highest-priority DISTINCT SSID (HomeNet-B)
        NetworkRecord alt;
        FL_REQUIRE(tbl.selectAlternateCandidate(
            "HomeNet-A", 1000u, fl::span<const ScanEntry>(scan, 3u), alt));
        FL_CHECK_EQ(fl::strcmp(alt.mSsid, "HomeNet-B"), 0);

        // If only HomeNet-A exists, returns false so caller does a radio-cycle reconnect on same SSID
        CredentialTable single;
        FL_REQUIRE(single.upsert("HomeNet-A", "pass1", 200u, true));
        FL_CHECK(!single.selectAlternateCandidate(
            "HomeNet-A", 1000u, fl::span<const ScanEntry>(scan, 3u), alt));
    }
}

FL_TEST_CASE("wifi_portal - JSON unicode escapes keep the SSID") {
    Credentials creds;
    char err[64] = {};
    const char* body = "{\"ssid\":\"Caf\\u00e9 \\ud83d\\ude00\",\"pass\":\"password1\"}";
    FL_REQUIRE(parseWifiPostJson(
        asBytes(body), creds, err, sizeof(err)));
    FL_CHECK_EQ(fl::strcmp(creds.mSsid, "Caf\xc3\xa9 \xf0\x9f\x98\x80"), 0);

    // A character that does not fit ends the value; later ASCII is not glued on.
    const char* beacon =
        "{\"v\":1,\"t\":\"fl_peer\",\"name\":\"abcdefghijklmnopqrstuv\\u20acz\"}";
    BeaconMessage msg;
    FL_REQUIRE(parseBeaconJson(asBytes(beacon), msg));
    FL_CHECK_EQ(fl::strcmp(msg.mName, "abcdefghijklmnopqrstuv"), 0);

    const char* lone = "{\"ssid\":\"a\\ud83d\",\"pass\":\"password1\"}";
    FL_CHECK(!parseWifiPostJson(
        asBytes(lone), creds, err, sizeof(err)));
}

FL_TEST_CASE("wifi_portal - full peer list stays well formed") {
    PeerTable peers;
    for (int i = 0; i < 8; ++i) {
        char name[] = "AAAAAAAAAAAAAAAAA0";
        char ap[] = "FastLED-AAAAAAAAAAAAAAAAA0-Setup";
        name[17] = static_cast<char>('0' + i);
        ap[25] = static_cast<char>('0' + i);
        peers.upsertSetupPeer(name, ap, -50, 1000u);
    }
    char json[512];
    const size_t n = formatPeersJson(peers, json, sizeof(json));
    FL_REQUIRE(n >= 3u);
    FL_CHECK_EQ(fl::strcmp(json + n - 3u, "}]}"), 0);

}

FL_TEST_CASE("wifi_portal - a fully pinned table rejects a new network") {
    CredentialTable tbl;
    for (size_t i = 0u; i < kMaxSavedNetworks; ++i) {
        char ssid[] = "Net0";
        ssid[3] = static_cast<char>('0' + i);
        FL_REQUIRE(tbl.upsert(ssid, "password1", 100u, false));
        FL_REQUIRE(tbl.pin(ssid, true));
    }
    FL_CHECK(!tbl.upsert("NewNet", "password1", 200u, true));
    FL_CHECK_EQ(tbl.count(), kMaxSavedNetworks);
    FL_CHECK(tbl.find("NewNet") == nullptr);
    FL_CHECK(tbl.upsert("Net0", "password2", 100u, false));
}

FL_TEST_CASE("wifi_portal - sharing is off by default") {
    Options opts;
    FL_CHECK(!opts.enable_peer_sharing);
    FL_CHECK(!mayShareCredentials(opts, true));
}

FL_TEST_CASE("wifi_portal - credential sharing requires both opt-in and a fleet key") {
    CredentialTable tbl;
    FL_REQUIRE(tbl.upsert("HomeNet", "password1", 100u, true));
    Options opts;
    opts.enable_peer_sharing = true;
    FL_CHECK(!mayShareCredentials(opts, false));
    FL_CHECK(!mayShareNetwork(opts, false, tbl, "HomeNet"));
    FL_CHECK(mayShareCredentials(opts, true));
    FL_CHECK(mayShareNetwork(opts, true, tbl, "HomeNet"));
    opts.enable_peer_sharing = false;
    FL_CHECK(!mayShareCredentials(opts, true));
    FL_CHECK(!mayShareNetwork(opts, true, tbl, "HomeNet"));
}

FL_TEST_CASE("wifi_portal - an unticked share box is kept and honored") {
    Options opts;
    opts.enable_peer_sharing = true;
    CredentialTable tbl;
    FL_REQUIRE(tbl.upsert("Private", "password1", 100u, true));
    FL_CHECK(!mayShareNetwork(opts, true, tbl, "Unsaved"));
    FL_REQUIRE(tbl.setShareAllowed("Private", false));
    FL_CHECK(!mayShareNetwork(opts, true, tbl, "Private"));

    // A later password update or reboot must not turn sharing back on.
    FL_REQUIRE(tbl.upsert("Private", "password2", 100u, true));
    FL_REQUIRE(tbl.upsert("Public", "password3", 90u, false));
    u8 blob[1024] = {};
    const size_t n = tbl.encodeBlob(fl::span<u8>(blob, sizeof(blob)));
    FL_REQUIRE(n > 0u);
    CredentialTable loaded;
    FL_REQUIRE(loaded.decodeBlob(fl::span<const u8>(blob, n)));
    FL_CHECK(!mayShareNetwork(opts, true, loaded, "Private"));
    FL_CHECK(mayShareNetwork(opts, true, loaded, "Public"));

    FL_REQUIRE(loaded.setShareAllowed("Private", true));
    FL_CHECK(mayShareNetwork(opts, true, loaded, "Private"));
}

FL_TEST_CASE("wifi_portal - share choice parsing and status flag") {
    Credentials creds;
    char err[64] = {};
    FL_REQUIRE(parseWifiPostJson(asBytes("{\"ssid\":\"A\",\"pass\":\"password1\"}"),
                                 creds, err, sizeof(err)));
    FL_CHECK(!creds.mShareChoiceMade);
    FL_REQUIRE(parseWifiPostJson(
        asBytes("{\"ssid\":\"A\",\"pass\":\"password1\",\"share\":false}"), creds,
        err, sizeof(err)));
    FL_CHECK(creds.mShareChoiceMade);
    FL_CHECK(!creds.mShareWithPeers);

    Snapshot snap;
    char json[1024];
    FL_REQUIRE(formatStatusJson(snap, json, sizeof(json)) > 0u);
    FL_CHECK(fl::strstr(json, "\"can_share\":false") != nullptr);
}

FL_TEST_CASE("wifi_portal mesh - long names stay distinct") {
    char one[25], two[25], again[25], ssid[33], parsed[25];
    sanitizeDeviceName("Kitchen Ceiling Lamp 1", one, sizeof(one));
    sanitizeDeviceName("Kitchen Ceiling Lamp 2", two, sizeof(two));
    FL_CHECK(fl::strcmp(one, two) != 0);
    FL_CHECK_EQ(fl::strncmp(one, "Kitchen-Ceili-", 14), 0);
    FL_CHECK_EQ(fl::strlen(one), 18u);
    for (const char* raw : {"Kitchen Ceiling Lamp 1", "Living Room", "a -b", "--x--", "x", "   ",
                            "ABCDEFGHIJKLMNOPQR", "ABCDEFGHIJKLM------------Z", "\xc3\xa9t\xc3\xa9"}) {
        sanitizeDeviceName(raw, one, sizeof(one));
        sanitizeDeviceName(one, again, sizeof(again));
        FL_CHECK_EQ(fl::strcmp(one, again), 0);
        FL_CHECK(fl::strlen(one) <= 18u);
        formatSetupApSsid(raw, ssid, sizeof(ssid));
        FL_REQUIRE(parseSetupApSsid(ssid, parsed, sizeof(parsed)));
        FL_CHECK_EQ(fl::strcmp(parsed, one), 0);
    }
    // Dropped symbols and trailing separators are not truncation.
    sanitizeDeviceName("ABCDEFGHIJKLMNOPQR!  ", one, sizeof(one));
    FL_CHECK_EQ(fl::strcmp(one, "ABCDEFGHIJKLMNOPQR"), 0);
    char small[5];
    sanitizeDeviceName("Kitchen", small, sizeof(small));
    FL_CHECK_EQ(fl::strcmp(small, "Kitc"), 0);
}
