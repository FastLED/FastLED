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

FL_TEST_CASE("wifi_portal - rotating-XOR + MurmurHash3 keyed hash properties") {
    constexpr const char* kSha256HexKey =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    u8 key_a[kFleetKeyBytes] = {};
    u8 key_b[kFleetKeyBytes] = {};
    FL_REQUIRE(deriveFleetKeyFromToken(kSha256HexKey, fl::span<u8, kFleetKeyBytes>(key_a)));
    FL_CHECK_EQ(key_a[0], 0x01u);
    FL_CHECK_EQ(key_a[31], 0xefu);

    // Single-bit key flip must produce a completely different 128-bit signature
    fl::memcpy(key_b, key_a, sizeof(key_a));
    key_b[17] ^= 0x01u;

    const char* msg = "fastled-peer-v1:Kitchen:Demo-deadbeef";
    const fl::span<const u8> msg_span(
        static_cast<const u8*>(static_cast<const void*>(msg)), fl::strlen(msg));
    u8 sig1[kPeerProofBytes] = {};
    u8 sig2[kPeerProofBytes] = {};
    u8 sig_bad_key[kPeerProofBytes] = {};
    xorMurmurHash128(fl::span<const u8, kFleetKeyBytes>(key_a), msg_span,
                     fl::span<u8, kPeerProofBytes>(sig1));
    xorMurmurHash128(fl::span<const u8, kFleetKeyBytes>(key_a), msg_span,
                     fl::span<u8, kPeerProofBytes>(sig2));
    xorMurmurHash128(fl::span<const u8, kFleetKeyBytes>(key_b), msg_span,
                     fl::span<u8, kPeerProofBytes>(sig_bad_key));
    FL_CHECK(constantTimeEquals(fl::span<const u8>(sig1, sizeof(sig1)),
                                fl::span<const u8>(sig2, sizeof(sig2))));
    FL_CHECK(!constantTimeEquals(fl::span<const u8>(sig1, sizeof(sig1)),
                                 fl::span<const u8>(sig_bad_key, sizeof(sig_bad_key))));

    // Single-character input change must change signature
    const char* msg_flip = "fastled-peer-v1:Kitchen:Demo-deadbeee";
    u8 sig_flip[kPeerProofBytes] = {};
    xorMurmurHash128(fl::span<const u8, kFleetKeyBytes>(key_a),
                     fl::span<const u8>(
                         static_cast<const u8*>(static_cast<const void*>(msg_flip)),
                         fl::strlen(msg_flip)),
                     fl::span<u8, kPeerProofBytes>(sig_flip));
    FL_CHECK(!constantTimeEquals(fl::span<const u8>(sig1, sizeof(sig1)),
                                 fl::span<const u8>(sig_flip, sizeof(sig_flip))));
}

FL_TEST_CASE("wifi_portal - rotating-XOR + MurmurHash3 challenge-response and mutual peer-wifi proof") {
    // High-entropy 256-bit SHA-256 key from fbuild/fastled.dev pairing
    constexpr const char* kOwnerShaKey =
        "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";
    u8 fleet_key[kFleetKeyBytes] = {};
    u8 wrong_key[kFleetKeyBytes] = {};
    FL_REQUIRE(deriveFleetKeyFromToken(kOwnerShaKey,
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

    // Setup AP responds to client_str with rotating-XOR + MurmurHash3 proof
    char chal_proof[kPeerProofHexLen + 1u] = {};
    FL_REQUIRE(computeChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                     "Kitchen", client_str,
                                     fl::span<char, kPeerProofHexLen + 1u>(chal_proof)));
    FL_CHECK_EQ(fl::strlen(chal_proof), kPeerProofHexLen);
    FL_CHECK(verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                  "Kitchen", client_str, chal_proof));
    // Evil twin / wrong key / wrong name / wrong client string must fail
    FL_CHECK(!verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(wrong_key),
                                   "Kitchen", client_str, chal_proof));
    FL_CHECK(!verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                   "Hallway", client_str, chal_proof));
    FL_CHECK(!verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                   "Kitchen", "Demo-00000000", chal_proof));

    // JSON round-trip for GET /api/peer-challenge response ("auth":"xor-murmur3")
    char chal_json[kChallengeBufCap] = {};
    const char* server_nonce = "0123456789abcdef0123456789abcdef";
    const size_t cj_len = formatPeerChallengeJson("Kitchen", client_str, server_nonce,
                                                  chal_proof, chal_json, sizeof(chal_json));
    FL_REQUIRE(cj_len > 0u);
    FL_CHECK(fl::strstr(chal_json, "\"auth\":\"xor-murmur3\"") != nullptr);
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
                                    fl::span<char, kPeerProofHexLen + 1u>(out_creds.mProof)));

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

FL_TEST_CASE("wifi_portal - bidirectional P2P session key exchange and 8-device lock") {
    constexpr const char* kOwnerShaKey =
        "9f86d081884c7d659a2feaa0c55ad015a3bf4f1b2b0b822cd15d6c15b0f00a08";
    u8 fleet_key[kFleetKeyBytes] = {};
    FL_REQUIRE(deriveFleetKeyFromToken(kOwnerShaKey,
                                       fl::span<u8, kFleetKeyBytes>(fleet_key)));

    FL_SUBCASE("3-way handshake derives matching RAM session key and authenticates both directions") {
        // 1. Demo -> Kitchen: fl_chal
        char pkt_buf[kBeaconBufCap] = {};
        const char* c_str = "Demo-a1b2c3d4";
        const char* k_client = "11112222333344445555666677778888";
        size_t len = formatPeerChallengeUdp("Demo", "Kitchen", c_str, k_client,
                                            pkt_buf, sizeof(pkt_buf));
        FL_REQUIRE(len > 0u);
        PeerPacket chal_pkt;
        FL_REQUIRE(parsePeerPacket(
            fl::span<const u8>(
                static_cast<const u8*>(static_cast<const void*>(pkt_buf)), len),
            chal_pkt));
        FL_CHECK_EQ(chal_pkt.mType, PeerPacketType::CHALLENGE);
        FL_CHECK_EQ(fl::strcmp(chal_pkt.mFrom, "Demo"), 0);
        FL_CHECK_EQ(fl::strcmp(chal_pkt.mTo, "Kitchen"), 0);

        // 2. Kitchen computes challenge proof + derives RAM session key (PENDING) -> sends fl_resp
        const char* srv_nonce = "aaaabbbbccccddddeeeeffff00001111";
        const char* k_server = "99998888777766665555444433332222";
        char resp_proof[kPeerProofHexLen + 1u] = {};
        FL_REQUIRE(computeChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                         "Kitchen", chal_pkt.mClient,
                                         fl::span<char, kPeerProofHexLen + 1u>(resp_proof)));
        u8 kitchen_sess_key[kFleetKeyBytes] = {};
        FL_REQUIRE(derivePeerSessionKey(
            fl::span<const u8, kFleetKeyBytes>(fleet_key), true,
            "Demo", "Kitchen", chal_pkt.mClient, srv_nonce,
            chal_pkt.mKeyHalf, k_server,
            fl::span<u8, kFleetKeyBytes>(kitchen_sess_key)));

        PeerSessionTable kitchen_tbl;
        FL_REQUIRE(kitchen_tbl.upsertPending("Demo", "192.168.1.117",
                                             fl::span<const u8, kFleetKeyBytes>(kitchen_sess_key),
                                             srv_nonce, 1000u));
        FL_CHECK_EQ(kitchen_tbl.countEstablished(), 0u);

        len = formatPeerResponseUdp("Kitchen", "Demo", chal_pkt.mClient, srv_nonce,
                                    k_server, resp_proof, pkt_buf, sizeof(pkt_buf));
        PeerPacket resp_pkt;
        FL_REQUIRE(parsePeerPacket(
            fl::span<const u8>(
                static_cast<const u8*>(static_cast<const void*>(pkt_buf)), len),
            resp_pkt));
        FL_CHECK_EQ(resp_pkt.mType, PeerPacketType::RESPONSE);
        FL_CHECK(resp_pkt.mHasAuth);
        FL_REQUIRE(verifyChallengeProof(fl::span<const u8, kFleetKeyBytes>(fleet_key),
                                        resp_pkt.mFrom, resp_pkt.mClient, resp_pkt.mProof));

        // 3. Demo derives identical RAM session key, establishes session, sends fl_ack
        u8 demo_sess_key[kFleetKeyBytes] = {};
        FL_REQUIRE(derivePeerSessionKey(
            fl::span<const u8, kFleetKeyBytes>(fleet_key), true,
            "Demo", "Kitchen", resp_pkt.mClient, resp_pkt.mNonce,
            k_client, resp_pkt.mKeyHalf,
            fl::span<u8, kFleetKeyBytes>(demo_sess_key)));
        FL_CHECK(constantTimeEquals(fl::span<const u8>(demo_sess_key, sizeof(demo_sess_key)),
                                    fl::span<const u8>(kitchen_sess_key, sizeof(kitchen_sess_key))));

        PeerSessionTable demo_tbl;
        FL_REQUIRE(demo_tbl.upsertEstablished("Kitchen", "192.168.1.33",
                                              fl::span<const u8, kFleetKeyBytes>(demo_sess_key),
                                              resp_pkt.mNonce, 1010u));
        char ack_proof[kPeerProofHexLen + 1u] = {};
        FL_REQUIRE(computePeerAckProof(fl::span<const u8, kFleetKeyBytes>(demo_sess_key),
                                       "Demo", "Kitchen", resp_pkt.mNonce,
                                       fl::span<char, kPeerProofHexLen + 1u>(ack_proof)));
        len = formatPeerAckUdp("Demo", "Kitchen", resp_pkt.mNonce, ack_proof,
                               pkt_buf, sizeof(pkt_buf));
        PeerPacket ack_pkt;
        FL_REQUIRE(parsePeerPacket(
            fl::span<const u8>(
                static_cast<const u8*>(static_cast<const void*>(pkt_buf)), len),
            ack_pkt));
        FL_CHECK_EQ(ack_pkt.mType, PeerPacketType::ACK);
        FL_REQUIRE(verifyPeerAckProof(fl::span<const u8, kFleetKeyBytes>(kitchen_sess_key),
                                      "Demo", "Kitchen", ack_pkt.mNonce, ack_pkt.mProof));
        FL_REQUIRE(kitchen_tbl.promoteToEstablished("Demo", 1020u));
        FL_CHECK_EQ(kitchen_tbl.countEstablished(), 1u);

        // 4. Bidirectional P2P messages: Demo -> Kitchen AND Kitchen -> Demo
        u32 seq_ab = 0u;
        FL_REQUIRE(demo_tbl.nextTxSeq("Kitchen", seq_ab, 2000u));
        char msg_proof[kPeerProofHexLen + 1u] = {};
        FL_REQUIRE(computePeerMsgProof(fl::span<const u8, kFleetKeyBytes>(demo_sess_key),
                                       "Demo", "Kitchen", seq_ab, "sync:fire=1",
                                       fl::span<char, kPeerProofHexLen + 1u>(msg_proof)));
        len = formatPeerMessageUdp("Demo", "Kitchen", seq_ab, "sync:fire=1",
                                   msg_proof, pkt_buf, sizeof(pkt_buf));
        PeerPacket msg_pkt;
        FL_REQUIRE(parsePeerPacket(
            fl::span<const u8>(
                static_cast<const u8*>(static_cast<const void*>(pkt_buf)), len),
            msg_pkt));
        FL_CHECK_EQ(msg_pkt.mType, PeerPacketType::MESSAGE);
        FL_CHECK(verifyPeerMsgProof(fl::span<const u8, kFleetKeyBytes>(kitchen_sess_key),
                                    msg_pkt.mFrom, msg_pkt.mTo, msg_pkt.mSeq,
                                    msg_pkt.mPayload, msg_pkt.mProof));
        FL_CHECK(kitchen_tbl.acceptRxSeq("Demo", msg_pkt.mSeq, "192.168.1.117", 2005u));
        // Replay of same seq must be rejected!
        FL_CHECK(!kitchen_tbl.acceptRxSeq("Demo", msg_pkt.mSeq, "192.168.1.117", 2006u));
        // Tampered payload must fail verification!
        FL_CHECK(!verifyPeerMsgProof(fl::span<const u8, kFleetKeyBytes>(kitchen_sess_key),
                                     msg_pkt.mFrom, msg_pkt.mTo, msg_pkt.mSeq,
                                     "sync:fire=0", msg_pkt.mProof));

        // Reverse direction: Kitchen -> Demo
        u32 seq_ba = 0u;
        FL_REQUIRE(kitchen_tbl.nextTxSeq("Demo", seq_ba, 2100u));
        FL_REQUIRE(computePeerMsgProof(fl::span<const u8, kFleetKeyBytes>(kitchen_sess_key),
                                       "Kitchen", "Demo", seq_ba, "ack:bright=200",
                                       fl::span<char, kPeerProofHexLen + 1u>(msg_proof)));
        FL_CHECK(verifyPeerMsgProof(fl::span<const u8, kFleetKeyBytes>(demo_sess_key),
                                    "Kitchen", "Demo", seq_ba, "ack:bright=200", msg_proof));
        FL_CHECK(demo_tbl.acceptRxSeq("Kitchen", seq_ba, "192.168.1.33", 2105u));
    }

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

FL_TEST_CASE("wifi_portal - full peer list and oversized messages stay well formed") {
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

    char payload[161];
    fl::memset(payload, '"', sizeof(payload) - 1u);
    payload[sizeof(payload) - 1u] = '\0';
    char pkt[384];
    FL_CHECK_EQ(formatPeerMessageUdp("Demo", "Kitchen", 1u, payload, "00", pkt,
                                     sizeof(pkt)),
                0u);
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

FL_TEST_CASE("wifi_portal - no fleet key means no credential sharing in any mode") {
    const PeerAuthMode modes[] = {PeerAuthMode::AUTO, PeerAuthMode::REQUIRED,
                                  PeerAuthMode::PERMISSIVE};
    CredentialTable tbl;
    FL_REQUIRE(tbl.upsert("HomeNet", "password1", 100u, true));
    for (PeerAuthMode mode : modes) {
        Options opts;
        opts.enable_peer_sharing = true;
        opts.peer_auth_mode = mode;
        FL_CHECK(!mayShareCredentials(opts, false));
        FL_CHECK(!mayShareNetwork(opts, false, tbl, "HomeNet"));
        FL_CHECK(mayShareCredentials(opts, true));
        FL_CHECK(mayShareNetwork(opts, true, tbl, "HomeNet"));
        opts.enable_peer_sharing = false;
        FL_CHECK(!mayShareCredentials(opts, true));
        FL_CHECK(!mayShareNetwork(opts, true, tbl, "HomeNet"));
    }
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

FL_TEST_CASE("wifi_portal - a sibling handoff cannot re-allow an unticked network") {
    Credentials src;
    fl::memcpy(src.mSsid, "Private", 8u);
    fl::memcpy(src.mPass, "password1", 10u);
    char buf[384];
    char err[64] = {};

    Credentials relayable;
    size_t n = formatPeerWifiJson(src, "Kitchen", 2u, buf, sizeof(buf));
    FL_REQUIRE(n > 0u);
    FL_REQUIRE(parsePeerWifiJson(asBytes(buf), relayable, err, sizeof(err)));
    FL_CHECK(!relayable.mShareChoiceMade);  // Keeps the local user's choice.

    Credentials last_hop;
    n = formatPeerWifiJson(src, "Kitchen", 0u, buf, sizeof(buf));
    FL_REQUIRE(n > 0u);
    FL_REQUIRE(parsePeerWifiJson(asBytes(buf), last_hop, err, sizeof(err)));
    FL_CHECK(last_hop.mShareChoiceMade);  // The hop limit may only restrict.
    FL_CHECK(!last_hop.mShareWithPeers);
}
