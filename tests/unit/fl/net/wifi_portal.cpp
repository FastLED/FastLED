#include "test.h"

#include "fl/net/link/protocol.h"
#include "fl/net/wifi_portal.h"
#include "fl/net/wifi_portal/crypto.h"
#include "fl/net/wifi_portal/protocol.h"
#include "fl/net/wifi_portal/radio_share.h"
#include "fl/stl/cstring.h"
#include "fl/stl/function.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"
#include "fl/stl/thread.h"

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
    pt.upsertSetupPeer("Hallway", "FastLED-Hallway-Setup", -72, 1100u, true);
    pt.upsertSetupPeer("Demo", "FastLED-Demo-Setup", -48, 1200u, true);

    FL_CHECK_EQ(pt.count(), 3u);
    FL_CHECK_EQ(pt.countNeedingWifi(), 2u);

    PeerInfo next;
    PeerHealScheduler sched;
    FL_REQUIRE(sched.selectPeer(pt, 1200u, true, next));
    FL_CHECK_EQ(fl::strcmp(next.mName, "Demo"), 0);

    pt.markShared("FastLED-Demo-Setup", 1u);
    FL_CHECK_EQ(pt.countShared(), 1u);
    FL_REQUIRE(sched.selectPeer(pt, 1200u, true, next));
    FL_CHECK_EQ(fl::strcmp(next.mName, "Hallway"), 0);

    pt.markShared("FastLED-Hallway-Setup", 1u);
    FL_CHECK(!sched.selectPeer(pt, 1200u, true, next));

    pt.resetSharedForGeneration(2u);
    FL_CHECK_EQ(pt.countShared(), 0u);
    FL_CHECK(sched.selectPeer(pt, 1200u, true, next));

    pt.pruneExpired(100000u, 90000u);
    FL_CHECK_EQ(pt.count(), 0u);
}

FL_TEST_CASE("wifi_portal - a new peer does not inherit the old one's flags") {
    PeerTable pt;
    const auto find = [&](const char* name) {
        for (size_t i = 0; i < pt.count(); ++i) {
            if (fl::strcmp(pt.data()[i].mName, name) == 0) return pt.data()[i];
        }
        return PeerInfo{};
    };
    const auto share = [&](const char* name, const char* ap) {
        pt.upsertSetupPeer(name, ap, -50, 1000u, true);
        pt.markShared(ap, 1u);
    };
    share("Old", "FastLED-Old-Setup");
    pt.upsertOnlinePeer("Old", "192.168.1.9", -50, 2000u, true);
    FL_CHECK(find("Old").mShared);  // The same peer keeps them

    pt.upsertOnlinePeer("New", "192.168.1.9", -50, 3000u);
    FL_CHECK_EQ(pt.count(), 1u);
    FL_CHECK_EQ(fl::strcmp(find("New").mIp, "192.168.1.9"), 0);
    FL_CHECK_FALSE(find("New").mShared);
    FL_CHECK_FALSE(find("New").mSecured);

    // A full table reuses the oldest entry.
    pt.clear();
    for (size_t i = 0; i < kMaxPeers; ++i) {
        char name[8] = {'P', static_cast<char>('a' + i)};
        char ap[33];
        formatSetupApSsid(name, ap, sizeof(ap));
        share(name, ap);
        pt.upsertOnlinePeer(name, "", -50, 2000u, true);
    }
    FL_REQUIRE_EQ(pt.countShared(), kMaxPeers);
    pt.upsertOnlinePeer("New", "192.168.1.77", -50, 3000u);
    FL_CHECK_EQ(pt.count(), kMaxPeers);
    FL_CHECK_FALSE(find("New").mShared);
    FL_CHECK_EQ(pt.countShared(), kMaxPeers - 1);
}

FL_TEST_CASE("wifi_portal - CredentialTxn RAM-test commit, auth rollback, and timeout") {
    CredentialTable table;
    Credentials done;
    CredentialTxn txn;
    Credentials c;
    fl::memcpy(c.mSsid, "NewWiFi", 8u);
    fl::memcpy(c.mPass, "secret123", 10u);

    txn.start(c, 5000u, 15000u);
    FL_CHECK(txn.isActive());
    // The same name on the old settings proves nothing about the new password.
    FL_CHECK_EQ(txn.onWifiConnected("NewWiFi", table, done), TxnAction::NONE);
    FL_CHECK_EQ(txn.onDriverConfig(false), TxnAction::ROLLBACK_REFUSED);
    FL_CHECK_EQ(txn.onWifiConnected("NewWiFi", table, done), TxnAction::NONE);
    FL_CHECK_FALSE(table.find("NewWiFi"));
    txn.cancel();
    FL_CHECK_EQ(txn.onDriverConfig(true), TxnAction::NONE);

    txn.start(c, 5000u, 15000u);
    FL_CHECK_EQ(txn.onDriverConfig(true), TxnAction::NONE);
    FL_CHECK_EQ(txn.onWifiConnected("OldWiFi", table, done), TxnAction::NONE);
    FL_CHECK_EQ(txn.onWifiConnected("NewWiFi", table, done), TxnAction::COMMIT);
    FL_CHECK(!txn.isActive());
    FL_CHECK_EQ(txn.pending().mPass[0], 0);

    txn.start(c, 0xFFFFFF00u, 1000u);
    FL_CHECK_EQ(txn.onWifiConnected("NewWiFi", table, done), TxnAction::NONE);  // A new test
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
    WifiChallengeSet server;
    WifiChallenge client;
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
        WifiChallengeSet attempt = server;
        char* p = const_cast<char*>(fl::strstr(post, field));  // ok const cast: post is a mutable local buffer
        FL_REQUIRE(p);
        p += fl::strlen(field) + (field[0] == 'v' ? 2 : 3);
        *p ^= 1;
        FL_CHECK_FALSE(attempt.open(key, asBytes(post), 2, table, dst));
        *p ^= 1;
        // Only a handoff that names the challenge uses it up.
        const bool named = !fl::strcmp(field,"from") || !fl::strcmp(field,"box");
        FL_CHECK_EQ(attempt.open(key, asBytes(post), 2, table, dst), !named);
    }
    WifiChallengeSet attempt = server;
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
    FL_CHECK_FALSE(dst.mShareChoiceMade);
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
    WifiChallengeSet server;
    WifiChallenge client;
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
        FL_REQUIRE(a.start(key, initiator, responder, "2", MeshStart::REQUEST, now, ga, meshRandom,wire));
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
    FL_REQUIRE(a.start(key, initiator, responder, "2", MeshStart::REQUEST, 12002, ga, meshRandom,wire));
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
    FL_CHECK_FALSE(a.start({}, "A", "B", "2", MeshStart::REQUEST, 1, ga, meshRandom, wire));
    const size_t started = a.start(key, "A", "B", "2", MeshStart::REQUEST, 1, ga, meshRandom, wire);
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
    FL_CHECK_EQ(receiveB(c), Action::DROP);  // Already answered
    FL_CHECK_EQ(b.countPending(),0);
    FL_REQUIRE(a.start(key, "A", "B", "2", MeshStart::REQUEST, 4, ga, meshRandom, wire));
    FL_REQUIRE(parsePeerPacket(asBytes(wire), c));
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
    FL_REQUIRE_EQ(reboot.receive(key,"A",p,"1",7,gc,meshRandom,reply,plain),Action::REPLY);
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
    const size_t started = a.start(key, "A", "B", "2", MeshStart::REQUEST, 1, ga, meshRandom,wire);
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
        FL_CHECK(guard.allowRekeyReply("Kitchen", "192.168.1.50", 200000u));
        FL_CHECK(!guard.allowRekeyReply("Kitchen", "192.168.1.50", 200100u));
        FL_CHECK(guard.allowRekeyReply("Kitchen", "192.168.1.51", 200100u));
        FL_CHECK(guard.allowRekeyReply("Kitchen", "192.168.1.50", 200000u + kRekeyReplyIntervalMs));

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
        pt.upsertSetupPeer("Hallway", "FastLED-Hallway-Setup", -58, first_scan, true);
        pt.upsertSetupPeer("Garage", "FastLED-Garage-Setup", -74, first_scan, true);
        PeerInfo chosen;
        FL_REQUIRE(sched.selectPeer(pt, first_scan, false, chosen));
        FL_CHECK_EQ(fl::strcmp(chosen.mApSsid, "FastLED-Hallway-Setup"), 0);

        // Failed / evil-twin challenge puts Hallway on exponential cooldown -> picks Garage next
        sched.recordAttempt("FastLED-Hallway-Setup", HealOutcome::FAILED, first_scan, opts.peer_heal_cooldown_ms);
        FL_CHECK(sched.isOnCooldown("FastLED-Hallway-Setup", first_scan + 10000u));
        FL_REQUIRE(sched.selectPeer(pt, first_scan + 10000u, false, chosen));
        FL_CHECK_EQ(fl::strcmp(chosen.mApSsid, "FastLED-Garage-Setup"), 0);

        // Second consecutive failure doubles cooldown (180 s -> 360 s)
        const u32 t2 = first_scan + opts.peer_heal_cooldown_ms + 100u;
        FL_CHECK(!sched.isOnCooldown("FastLED-Hallway-Setup", t2));
        sched.recordAttempt("FastLED-Hallway-Setup", HealOutcome::FAILED, t2, opts.peer_heal_cooldown_ms);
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
        sched.recordAttempt("Setup", HealOutcome::FAILED, 0u, 1000u);
        sched.prune(1100u);
        FL_CHECK(!sched.isOnCooldown("Setup", 1100u));
        sched.recordAttempt("Setup", HealOutcome::FAILED, 1100u, 1000u);
        FL_CHECK(sched.isOnCooldown("Setup", 2200u));
        sched.recordAttempt("Setup", HealOutcome::DELIVERED, 3200u, 1000u);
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
        peers.upsertSetupPeer(name, ap, -50, 1000u, true);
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

// ---------------------------------------------------------------------------
// Attacks by someone without the fleet key. Each packet goes through the same
// two calls as on the ESP32: parsePeerPacket() and PeerSessionTable::receive().
// ---------------------------------------------------------------------------

namespace {

constexpr const char* kIpA = "10.0.0.1";
constexpr const char* kIpB = "10.0.0.2";
constexpr const char* kStranger = "10.0.0.66";
const u8 kFleet[32] = {7};

struct MeshNode {
    const char* name;
    const char* ip;
    PeerSessionTable table;
    PeerFloodGuard guard;
    char out[kBeaconBufCap] = {};
    char plain[kMaxPeerMessageLen + 1] = {};
    MeshRandom random = meshRandom;

    MeshNode(const char* node_name, const char* node_ip) FL_NO_EXCEPT : name(node_name), ip(node_ip) {}

    bool start(const char* peer, const char* to, u32 now, MeshStart why = MeshStart::REQUEST) {
        return table.start(kFleet, name, peer, to, why, now, guard, random, out) != 0;
    }
    MeshAction rx(const char* wire, const char* from, u32 now) {
        PeerPacket packet;
        out[0] = 0;
        if (!parsePeerPacket(asBytes(wire), packet)) return MeshAction::DROP;
        return table.receive(kFleet, name, packet, from, now, guard, random, out, plain);
    }
    MeshAction beacon(const char* from_name, const char* from, u32 now) {
        char wire[kBeaconBufCap];
        formatBeaconJson(from_name, from, -50, wire, sizeof(wire));
        return rx(wire, from, now);
    }
};

struct Wire {
    char text[kBeaconBufCap] = {};
    Wire() FL_NO_EXCEPT = default;
    explicit Wire(const char* s) FL_NO_EXCEPT { fl::memcpy(text, s, fl::strlen(s) + 1); }
};

// Answer a CHALLENGE that `a` has just written to a.out.
bool finish(MeshNode& a, MeshNode& b, u32 now) {
    Wire w(a.out);
    if (b.rx(w.text, a.ip, now) != MeshAction::REPLY) return false;
    w = Wire(b.out);
    if (a.rx(w.text, b.ip, now) != MeshAction::OPEN_REPLY) return false;
    w = Wire(a.out);
    return b.rx(w.text, a.ip, now) == MeshAction::OPEN;
}

bool connect(MeshNode& a, MeshNode& b, u32 now) {
    return a.start(b.name, b.ip, now) && finish(a, b, now);
}

bool delivers(MeshNode& a, MeshNode& b, u32 now) {
    return a.table.sealMessage(a.name, b.name, "hello", now, a.out) &&
           b.rx(Wire(a.out).text, a.ip, now) == MeshAction::MESSAGE &&
           !fl::strcmp(b.plain, "hello");
}

bool sameKeys(const MeshNode& a, const MeshNode& b) {
    const auto* x = a.table.findEstablished(b.name);
    const auto* y = b.table.findEstablished(a.name);
    return x && y && constantTimeEquals(x->mSend, y->mReceive) &&
           constantTimeEquals(x->mReceive, y->mSend);
}

const char* kGarbage = "{\"t\":\"fl_msg\",\"from\":\"A\",\"to\":\"B\",\"seq\":1,"
                       "\"box\":\"00000000000000000000000000000000\"}";

// True if `secret` is in `json`, as text or inside any run of hex digits.
bool leaks(const char* json, const char* secret) {
    if (fl::strstr(json, secret)) return true;
    const size_t want = fl::strlen(secret);
    for (const char* p = json; *p; ++p) {
        size_t n = 0;
        for (; n < want; ++n) {
            char two[3] = {p[2 * n], 0, 0};
            if (!two[0]) break;
            two[1] = p[2 * n + 1];
            u8 value = 0;
            if (!hexToBytes(two, {&value, 1}) || value != static_cast<u8>(secret[n])) break;
        }
        if (n == want) return true;
    }
    return false;
}

Credentials credentials(const char* ssid, const char* pass) {
    Credentials c;
    fl::memcpy(c.mSsid, ssid, fl::strlen(ssid) + 1);
    fl::memcpy(c.mPass, pass, fl::strlen(pass) + 1);
    return c;
}

// One sibling, from challenge to sealed box.
struct Helper {
    char client[33] = {}, nonce[33] = {}, reply[kChallengeBufCap] = {}, post[kPeerPostBufCap] = {};
    bool ask(WifiChallengeSet& page, u32 now) {
        return meshRandom(client) && meshRandom(nonce) &&
               page.issue(kFleet, "Kitchen", client, nonce, now, reply) != 0;
    }
    bool box(const Credentials& creds, u8 hops, const char* from = "Demo") {
        WifiChallenge mine;
        return mine.verify(kFleet, "Kitchen", client, asBytes(reply)) &&
               mine.seal(kFleet, from, creds, hops, post) != 0;
    }
};

}  // namespace

FL_TEST_CASE("wifi_portal mesh - forged packets never block verified traffic") {
    FL_SUBCASE("42 forged beacons an hour") {
        MeshNode a("A", kIpA), b("B", kIpB);
        FL_REQUIRE(connect(a, b, 1000));
        int delivered = 0, sent = 0;
        for (u32 now = 2000; now < 3600000u; now += 1000) {
            if (!b.guard.isIpQuarantined(kIpA, now)) {
                for (const char* n : {"X1", "X2", "X3"}) b.beacon(n, kIpA, now);
            }
            if (now % 10000 == 0) {
                ++sent;
                delivered += delivers(a, b, now);
            }
        }
        FL_CHECK_EQ(delivered, sent);
    }
    FL_SUBCASE("handshakes verify while the address is quarantined") {
        MeshNode a("A", kIpA), b("B", kIpB);
        for (const char* n : {"X1", "X2", "X3"}) {
            a.beacon(n, kIpB, 900);
            b.beacon(n, kIpA, 900);
        }
        FL_REQUIRE(a.guard.isIpQuarantined(kIpB, 1000));
        FL_REQUIRE(b.guard.isIpQuarantined(kIpA, 1000));
        FL_CHECK(connect(a, b, 1000));
        b.table.clear();
        // REKEY after a restart passes as well.
        FL_REQUIRE(a.table.sealMessage("A", "B", "x", 7000, a.out));
        FL_REQUIRE_EQ(b.rx(Wire(a.out).text, kIpA, 7000), MeshAction::REPLY);
        FL_REQUIRE_EQ(a.rx(Wire(b.out).text, kIpB, 7000), MeshAction::CHALLENGE);
        FL_CHECK(finish(a, b, 7000));
    }
    FL_SUBCASE("two messages a second all arrive and are not counted") {
        MeshNode a("A", kIpA), b("B", kIpB);
        FL_REQUIRE(connect(a, b, 1000));
        for (u32 now = 12000; now < 72000; now += 500) FL_CHECK(delivers(a, b, now));
        FL_CHECK_FALSE(b.guard.isIpQuarantined(kIpA, 72000));
        FL_CHECK_EQ(b.guard.droppedPackets(), 0u);
    }
    FL_SUBCASE("packets that fail authentication are counted") {
        MeshNode a("A", kIpA), b("B", kIpB);
        FL_REQUIRE(connect(a, b, 1000));
        for (u32 i = 0; i < 20; ++i) b.rx(kGarbage, kStranger, 2000 + i);
        FL_CHECK(b.guard.isIpQuarantined(kStranger, 2100));
        FL_CHECK(delivers(a, b, 2100));
    }
}

FL_TEST_CASE("wifi_portal mesh - forged beacons do not starve handshakes") {
    FL_SUBCASE("four forged beacons per 10 s") {
        MeshNode a("A", kIpA), b("B", kIpB);
        int opened = 0, tries = 0;
        for (u32 now = 1000; now < 600000u; now += 100) {
            if ((now - 1000) % 10100 == 0) {
                a.beacon("z1", kStranger, now);
                a.beacon("z2", kStranger, now);
                a.beacon("z3", "10.0.0.67", now);
                a.beacon("z4", "10.0.0.67", now);
            }
            if (now % 10000 == 500) {
                ++tries;
                a.table.remove("B");
                b.table.clear();
                opened += a.beacon("B", kIpB, now) == MeshAction::CHALLENGE && finish(a, b, now);
            }
        }
        FL_CHECK_EQ(opened, tries);
    }
    FL_SUBCASE("one slot stays free for requests, old beacon slots are evicted") {
        MeshNode a("A", kIpA);
        const char* names[] = {"z1", "z2", "z3", "z4"};
        const char* ips[] = {"1.0.0.1", "1.0.0.2", "1.0.0.3", "1.0.0.4"};
        for (int i = 0; i < 4; ++i) {
            FL_CHECK_EQ(a.beacon(names[i], ips[i], 1000),
                        i < 3 ? MeshAction::CHALLENGE : MeshAction::BEACON);
        }
        FL_CHECK(a.start("Sketch", "10.0.0.9", 1000));
        FL_CHECK_FALSE(a.start("Sketch2", "10.0.0.10", 1100));
        FL_CHECK_EQ(a.beacon("B", kIpB, 1000 + kHandshakeEvictMs - 1), MeshAction::BEACON);
        FL_CHECK_EQ(a.beacon("C", "10.0.0.3", 1000 + kHandshakeEvictMs), MeshAction::CHALLENGE);
        FL_CHECK(a.start("Sketch2", "10.0.0.10", 1000 + kHandshakeEvictMs));
    }
    FL_SUBCASE("one address gets one handshake per retry interval") {
        MeshNode a("A", kIpA);
        FL_CHECK_EQ(a.beacon("z1", kStranger, 1000), MeshAction::CHALLENGE);
        FL_CHECK_EQ(a.beacon("z2", kStranger, 1000), MeshAction::BEACON);
        FL_CHECK_EQ(a.beacon("z3", "10.0.0.67", 1000), MeshAction::CHALLENGE);
        FL_CHECK_EQ(a.beacon("z2", kStranger, 1000 + kHandshakeRetryMs), MeshAction::CHALLENGE);
    }
    FL_SUBCASE("a real name at another address") {
        MeshNode a("A", kIpA), b("B", kIpB);
        FL_REQUIRE_EQ(a.beacon("B", kStranger, 1000), MeshAction::CHALLENGE);
        FL_REQUIRE_EQ(a.beacon("B", kIpB, 1001), MeshAction::CHALLENGE);
        FL_CHECK(finish(a, b, 1002));
        FL_CHECK(delivers(b, a, 1003));
    }
}

FL_TEST_CASE("wifi_portal mesh - replayed CHALLENGE") {
    MeshNode a("A", kIpA), b("B", kIpB), c("C", "10.0.0.3");
    FL_REQUIRE(a.start("B", kIpB, 1000));
    const Wire old(a.out);
    FL_REQUIRE(finish(a, b, 1000));

    FL_SUBCASE("costs the responder nothing") {
        for (u32 i = 0; i < 8; ++i) b.rx(old.text, kStranger, 2000 + i);
        FL_CHECK_EQ(b.table.countPending(), 0u);
        FL_CHECK(delivers(a, b, 2100));
    }
    FL_SUBCASE("after a restart it is answered once, and others still connect") {
        b.table.clear();
        int answered = 0;
        for (u32 i = 0; i < 8; ++i) answered += b.rx(old.text, kStranger, 3000 + i) == MeshAction::REPLY;
        FL_CHECK_EQ(answered, 1);
        FL_CHECK(connect(c, b, 3100));
        FL_CHECK(connect(a, b, 7000));
        FL_CHECK(b.start("Z", "10.0.0.5", 7000));
    }
    FL_SUBCASE("does not displace a handshake in flight, from any address") {
        for (const char* source : {kStranger, kIpA}) {
            a.table.clear();
            b.table.clear();
            FL_REQUIRE(a.start("B", kIpB, 300000));
            FL_REQUIRE_EQ(b.rx(Wire(a.out).text, kIpA, 300000), MeshAction::REPLY);
            const Wire response(b.out);
            FL_CHECK_EQ(b.rx(old.text, source, 300001), MeshAction::REPLY);
            FL_REQUIRE_EQ(a.rx(response.text, kIpB, 300002), MeshAction::OPEN_REPLY);
            FL_CHECK_EQ(b.rx(Wire(a.out).text, kIpA, 300003), MeshAction::OPEN);
            FL_CHECK(sameKeys(a, b));
        }
    }
    FL_SUBCASE("does not end our own handshake") {
        b.table.clear();
        a.table.clear();
        FL_REQUIRE(b.start("A", kIpA, 300000));
        const Wire own(b.out);
        b.rx(old.text, kIpA, 300001);
        FL_REQUIRE_EQ(a.rx(own.text, kIpB, 300002), MeshAction::REPLY);
        FL_REQUIRE_EQ(b.rx(Wire(a.out).text, kIpA, 300003), MeshAction::OPEN_REPLY);
        FL_CHECK_EQ(a.rx(Wire(b.out).text, kIpB, 300004), MeshAction::OPEN);
        FL_CHECK(sameKeys(a, b));
    }
    FL_SUBCASE("answers are budgeted per name, apart from our own handshakes") {
        b.table.clear();
        PeerPacket packet;
        int answered = 0;
        for (u32 i = 0; i < 10; ++i) {
            MeshNode again("A", kIpA);
            FL_REQUIRE(again.start("B", kIpB, 400000));
            FL_REQUIRE(parsePeerPacket(asBytes(again.out), packet));
            answered += b.rx(again.out, kStranger, 400000) == MeshAction::REPLY;
        }
        FL_CHECK(answered <= static_cast<int>(kMaxPendingPeerSessions));
        for (u8 i = 0; i < kGlobalMaxHandshakesPerWindow; ++i) FL_CHECK(b.guard.allowGlobalHandshake(400000));
        FL_CHECK(connect(c, b, 400000 + kPendingHoldMs));
        PeerFloodGuard guard;
        for (u8 i = 0; i < kMaxResponsesPerPeer; ++i) FL_CHECK(guard.allowResponse("A", 1));
        FL_CHECK_FALSE(guard.allowResponse("A", 2));
        FL_CHECK(guard.allowResponse("B", 2));
        FL_CHECK(guard.allowResponse("A", 1 + kFloodBurstWindowMs));
    }
}

FL_TEST_CASE("wifi_portal mesh - crossed handshakes settle on one key") {
    // Both ends start at once. The seed picks which way the next packet goes, and
    // from 128 up it also reorders packets on one path. Packet number `lost` is
    // dropped. Then ordinary traffic runs and must repair what is left, both if
    // the network changes its habits and if it keeps reordering the same way.
    for (bool same_order : {true, false})
    for (int lost = -1; lost < 6; ++lost) {
        for (u32 seed = 0; seed < 256; ++seed) {
            const bool reorder = seed >= 128;
            if (!same_order && !reorder) continue;
            MeshNode a("A", kIpA), b("B", kIpB);
            struct Item {
                Wire wire;
                bool to_a = false;
            };
            Item queue[16];
            size_t n = 0;
            int count = 0;
            u32 now = 1000;
            const auto send = [&](MeshNode& from) {
                if (from.out[0] && n < 16 && count++ != lost) {
                    queue[n].wire = Wire(from.out);
                    queue[n++].to_a = &from == &b;
                }
                from.out[0] = 0;
            };
            const auto drain = [&](u32 order) {
                while (n) {
                    size_t pick = 0;
                    if (reorder) pick = (order & 1u) ? n - 1 : 0;
                    else while (pick + 1 < n && queue[pick].to_a != ((order & 1u) != 0)) ++pick;
                    if (!reorder && queue[pick].to_a != ((order & 1u) != 0)) pick = 0;
                    order >>= 1;
                    const Item item = queue[pick];
                    for (size_t i = pick + 1; i < n; ++i) queue[i - 1] = queue[i];
                    --n;
                    MeshNode& to = item.to_a ? a : b;
                    MeshNode& from = item.to_a ? b : a;
                    const MeshAction action = to.rx(item.wire.text, from.ip, ++now);
                    if (action != MeshAction::REPLY && action != MeshAction::OPEN_REPLY &&
                        action != MeshAction::CHALLENGE) to.out[0] = 0;
                    send(to);
                }
            };
            FL_REQUIRE(a.start("B", kIpB, now));
            send(a);
            FL_REQUIRE(b.start("A", kIpA, now));
            send(b);
            drain(seed);
            if (lost < 0) FL_CHECK(sameKeys(a, b));
            for (int second = 0; second < 5 && !sameKeys(a, b); ++second) {
                now += 1000;
                if (second % 10 == 0) {
                    a.beacon("B", kIpB, now);
                    send(a);
                    b.beacon("A", kIpA, now);
                    send(b);
                }
                for (MeshNode* node : {&a, &b}) {
                    node->table.sealMessage(node->name, node == &a ? "B" : "A", "x", now, node->out);
                    send(*node);
                }
                drain(same_order ? seed : (seed + 1) * 2654435761u >> second);
            }
            FL_CHECK(sameKeys(a, b));
            FL_CHECK(delivers(a, b, now + 10));
            FL_CHECK(delivers(b, a, now + 10));
        }
    }
}

FL_TEST_CASE("wifi_portal mesh - REKEY must name a box we sent") {
    MeshNode a("A", kIpA), b("B", kIpB);
    FL_REQUIRE(connect(a, b, 1000));
    FL_REQUIRE(delivers(a, b, 1100));

    FL_SUBCASE("a stranger's box earns a REKEY the peer ignores") {
        FL_REQUIRE_EQ(b.rx(kGarbage, kStranger, 1200), MeshAction::REPLY);
        const Wire forged(b.out);
        for (const char* source : {kStranger, kIpB}) {
            FL_CHECK_EQ(a.rx(forged.text, source, 20000), MeshAction::DROP);
        }
    }
    FL_SUBCASE("a changed box with a genuine tag earns nothing either") {
        FL_REQUIRE(a.table.sealMessage("A", "B", "second", 1200, a.out));
        Wire changed(a.out);
        char* box = const_cast<char*>(fl::strstr(changed.text, "\"box\":\"")) + 7;  // ok const cast: local buffer
        box[0] = box[0] == '0' ? '1' : '0';
        FL_REQUIRE_EQ(b.rx(changed.text, kIpA, 1200), MeshAction::REPLY);
        FL_CHECK_EQ(a.rx(Wire(b.out).text, kIpB, 1201), MeshAction::DROP);
    }
    FL_SUBCASE("a genuine REKEY works once, from the session's address only") {
        b.table.clear();
        FL_REQUIRE(a.table.sealMessage("A", "B", "second", 1200, a.out));
        FL_REQUIRE_EQ(b.rx(Wire(a.out).text, kIpA, 1200), MeshAction::REPLY);
        const Wire rekey(b.out);
        PeerPacket packet;
        FL_REQUIRE(parsePeerPacket(asBytes(rekey.text), packet));
        FL_REQUIRE_EQ(packet.mType, PeerPacketType::REKEY);
        packet.mProof[0] = packet.mProof[0] == '0' ? '1' : '0';
        FL_CHECK_EQ(a.table.receive(kFleet, "A", packet, kIpB, 1201, a.guard, meshRandom, a.out, a.plain),
                    MeshAction::DROP);
        FL_CHECK_EQ(a.rx(rekey.text, kStranger, 1201), MeshAction::DROP);
        FL_CHECK_EQ(a.rx(rekey.text, kIpB, 1201), MeshAction::CHALLENGE);
        FL_CHECK(a.table.findEstablished("B"));
        int forced = 0;
        for (u32 now = 20000; now < 620000u; now += 11000) {
            forced += a.rx(rekey.text, kIpB, now) != MeshAction::DROP;
        }
        FL_CHECK_EQ(forced, 0);
    }
    FL_SUBCASE("garbage does not use up the replies a real peer needs") {
        b.table.clear();
        int replies = 0;
        for (u32 now = 700000; now < 1300000u; now += 1000) {
            if (now % 10000 < 4000) b.rx(kGarbage, now % 2000 ? "10.0.0.67" : kStranger, now);
            if (now % 10000 == 5000) {
                FL_REQUIRE(a.table.sealMessage("A", "B", "x", now, a.out));
                replies += b.rx(Wire(a.out).text, kIpA, now) == MeshAction::REPLY;
            }
        }
        FL_CHECK_EQ(replies, 60);
    }
    FL_SUBCASE("replies are limited per peer and address") {
        b.table.clear();
        FL_CHECK_EQ(b.rx(kGarbage, kStranger, 2000), MeshAction::REPLY);
        FL_CHECK_EQ(b.rx(kGarbage, kStranger, 2500), MeshAction::DROP);
        FL_CHECK_EQ(b.rx(kGarbage, kIpA, 2500), MeshAction::REPLY);
    }
}

FL_TEST_CASE("wifi_portal mesh - every proof covers both names") {
    MeshNode b("B", kIpB);
    // Equal random values, so that only the names tell two handshakes apart.
    const MeshRandom fixed = [](fl::span<char, 33> out) FL_NO_EXCEPT {
        fl::memcpy(out.data(), meshClient, 33);
        return true;
    };
    PeerPacket packet;
    FL_SUBCASE("CHALLENGE") {
        MeshNode a("A", kIpA);
        FL_REQUIRE(a.start("C", "10.0.0.3", 1));
        FL_REQUIRE(parsePeerPacket(asBytes(a.out), packet));
        packet.mTo[0] = 'B';
        FL_CHECK_EQ(b.table.receive(kFleet, "B", packet, kIpA, 1, b.guard, meshRandom, b.out, b.plain), MeshAction::DROP);
        packet.mTo[0] = 'C';
        packet.mFrom[0] = 'D';
        MeshNode c("C", "10.0.0.3");
        FL_CHECK_EQ(c.table.receive(kFleet, "C", packet, kIpA, 1, c.guard, meshRandom, c.out, c.plain), MeshAction::DROP);
    }
    FL_SUBCASE("RESPONSE and DENY") {
        for (bool deny : {false, true}) {
            MeshNode answering("B", kIpB), a("A", kIpA), d("D", kIpA);
            a.random = d.random = fixed;
            if (deny) {
                for (char i = '0'; i < '8'; ++i) {
                    const char peer[] = {'N', i, 0};
                    FL_REQUIRE(answering.table.upsertEstablished(peer, "1", kFleet, meshNonce, 1));
                }
            }
            FL_REQUIRE(a.start("C", kIpB, 1));
            FL_REQUIRE(a.start("B", kIpB, 1));
            FL_REQUIRE_EQ(answering.rx(Wire(a.out).text, kIpA, 1), MeshAction::REPLY);
            FL_REQUIRE(d.start("B", kIpB, 1));
            FL_REQUIRE(parsePeerPacket(asBytes(answering.out), packet));
            FL_REQUIRE_EQ(packet.mType, deny ? PeerPacketType::DENY : PeerPacketType::RESPONSE);
            packet.mTo[0] = 'D';
            FL_CHECK_EQ(d.table.receive(kFleet, "D", packet, kIpB, 2, d.guard, fixed, d.out, d.plain), MeshAction::DROP);
            FL_CHECK_FALSE(d.guard.isPeerBackedOff("B", 2));
            packet.mTo[0] = 'A';
            packet.mFrom[0] = 'C';
            FL_CHECK_EQ(a.table.receive(kFleet, "A", packet, kIpB, 2, a.guard, fixed, a.out, a.plain), MeshAction::DROP);
            FL_CHECK_FALSE(a.guard.isPeerBackedOff("C", 2));
        }
    }
    FL_SUBCASE("ACK") {
        // The same root on both sides isolates the names in the proof itself.
        MeshNode d("D", kIpB);
        FL_REQUIRE(b.table.upsertPending("A", kIpA, kFleet, meshNonce, 1));
        FL_REQUIRE(b.table.upsertPending("C", kIpA, kFleet, meshNonce, 1));
        FL_REQUIRE(d.table.upsertPending("A", kIpA, kFleet, meshNonce, 1));
        u8 tag[32], ack[32];
        const u8 info[] = {9, 0, 'f', 'l', '-', 'm', 'e', 's', 'h', '-', '2', 3, 0, 'a', 'c', 'k'};
        FL_REQUIRE(crypto::hkdfSha256(kFleet, {}, info, ack));
        u8 text[6 + 34] = {1, 0, 'A', 1, 0, 'B', 32, 0};
        fl::memcpy(text + 8, meshNonce, 32);
        crypto::hmacSha256(ack, text, tag);
        packet = PeerPacket();
        packet.mType = PeerPacketType::ACK;
        fl::memcpy(packet.mNonce, meshNonce, 33);
        bytesToLowerHex({tag, 16}, packet.mProof);
        packet.mFrom[0] = 'C';
        packet.mTo[0] = 'B';
        FL_CHECK_EQ(b.table.receive(kFleet, "B", packet, kIpA, 2, b.guard, meshRandom, b.out, b.plain), MeshAction::DROP);
        packet.mFrom[0] = 'A';
        packet.mTo[0] = 'D';
        FL_CHECK_EQ(d.table.receive(kFleet, "D", packet, kIpA, 2, d.guard, meshRandom, d.out, d.plain), MeshAction::DROP);
        packet.mTo[0] = 'B';
        FL_CHECK_EQ(b.table.receive(kFleet, "B", packet, kIpA, 2, b.guard, meshRandom, b.out, b.plain), MeshAction::OPEN);
    }
    FL_SUBCASE("MESSAGE") {
        MeshNode a("A", kIpA), d("D", kIpB);
        FL_REQUIRE(connect(a, b, 1));
        // Give other names the very same keys.
        const PeerSession keys = *b.table.findEstablished("A");
        for (MeshNode* node : {&b, &d}) {
            const char* peer = node == &b ? "C" : "A";
            FL_REQUIRE(node->table.upsertEstablished(peer, kIpA, kFleet, meshNonce, 1));
            auto* s = const_cast<PeerSession*>(node->table.findEstablished(peer));  // ok const cast: the table owns mutable storage
            fl::memcpy(s->mReceive, keys.mReceive, 32);
        }
        FL_REQUIRE(a.table.sealMessage("A", "B", "x", 2, a.out));
        FL_REQUIRE(parsePeerPacket(asBytes(a.out), packet));
        packet.mFrom[0] = 'C';
        FL_CHECK(b.table.receive(kFleet, "B", packet, kIpA, 2, b.guard, meshRandom, b.out, b.plain) != MeshAction::MESSAGE);
        packet.mFrom[0] = 'A';
        packet.mTo[0] = 'D';
        FL_CHECK(d.table.receive(kFleet, "D", packet, kIpA, 2, d.guard, meshRandom, d.out, d.plain) != MeshAction::MESSAGE);
        packet.mTo[0] = 'B';
        FL_CHECK_EQ(b.table.receive(kFleet, "B", packet, kIpA, 2, b.guard, meshRandom, b.out, b.plain), MeshAction::MESSAGE);
    }
    FL_SUBCASE("REKEY") {
        MeshNode a("A", kIpA), d("D", kIpA);
        FL_REQUIRE(connect(a, b, 1));
        FL_REQUIRE(a.table.upsertEstablished("C", kIpB, kFleet, meshNonce, 1));
        FL_REQUIRE(d.table.upsertEstablished("B", kIpB, kFleet, meshNonce, 1));
        b.table.clear();
        FL_REQUIRE(a.table.sealMessage("A", "B", "x", 2, a.out));
        FL_REQUIRE_EQ(b.rx(Wire(a.out).text, kIpA, 2), MeshAction::REPLY);
        FL_REQUIRE(parsePeerPacket(asBytes(b.out), packet));
        const PeerSession sent = *a.table.findEstablished("B");
        for (MeshNode* node : {&a, &d}) {
            auto* s = const_cast<PeerSession*>(node->table.findEstablished(node == &a ? "C" : "B"));  // ok const cast: the table owns mutable storage
            s->mTxSeq = sent.mTxSeq;
            fl::memcpy(s->mSentMarks, sent.mSentMarks, sizeof(sent.mSentMarks));
        }
        packet.mFrom[0] = 'C';
        FL_CHECK_EQ(a.table.receive(kFleet, "A", packet, kIpB, 2, a.guard, meshRandom, a.out, a.plain), MeshAction::DROP);
        packet.mFrom[0] = 'B';
        packet.mTo[0] = 'D';
        FL_CHECK_EQ(d.table.receive(kFleet, "D", packet, kIpB, 2, d.guard, meshRandom, d.out, d.plain), MeshAction::DROP);
        packet.mTo[0] = 'A';
        FL_CHECK_EQ(a.table.receive(kFleet, "A", packet, kIpB, 2, a.guard, meshRandom, a.out, a.plain), MeshAction::CHALLENGE);
    }
}

FL_TEST_CASE("wifi_portal mesh - one key per direction and no readable payload") {
    MeshNode a("A", kIpA), b("B", kIpB);
    FL_REQUIRE(connect(a, b, 1));
    FL_CHECK(sameKeys(a, b));
    const auto* s = a.table.findEstablished("B");
    FL_REQUIRE(s);
    FL_CHECK_FALSE(constantTimeEquals(s->mSend, s->mReceive));
    FL_REQUIRE(a.table.sealMessage("A", "B", "correct horse", 2, a.out));
    FL_CHECK_FALSE(leaks(a.out, "correct horse"));
    FL_CHECK(leaks("{\"box\":\"00636f727265637420686f72736500\"}", "correct horse"));
}

FL_TEST_CASE("wifi_portal mesh - setup page challenges") {
    WifiChallengeSet page;
    CredentialTable table;
    Credentials got;
    const Credentials home = credentials("Home", "password1");
    Helper x, y;
    FL_REQUIRE(x.ask(page, 1));

    FL_SUBCASE("the proof covers the name") {
        const char* other = "Bedroom";
        char* at = const_cast<char*>(fl::strstr(x.reply, "Kitchen"));  // ok const cast: local buffer
        FL_REQUIRE(at);
        fl::memcpy(at, other, 7);
        WifiChallenge mine;
        FL_CHECK_FALSE(mine.verify(kFleet, other, x.client, asBytes(x.reply)));
    }
    FL_SUBCASE("the box hides the password and covers both names") {
        FL_REQUIRE(x.box(home, 2));
        FL_CHECK_FALSE(leaks(x.post, home.mPass));
        FL_CHECK_FALSE(leaks(x.post, home.mSsid));
        // Open it with the primitives alone, from the written description.
        const auto fields = [](fl::span<u8> out, fl::span<const char* const> in) {
            size_t n = 0;
            for (const char* f : in) {
                const size_t len = fl::strlen(f);
                out[n++] = static_cast<u8>(len);
                out[n++] = 0;
                fl::memcpy(&out[n], f, len);
                n += len;
            }
            return n;
        };
        u8 salt[80], info[64], aad[128], key[32], box[688], plain[672];
        const char* const s[] = {x.client, x.nonce};
        const char* const i[] = {"fl-mesh-2", "wifi", "Demo", "Kitchen"};
        const char* const d[] = {"wifi", "Demo", "Kitchen", x.client, x.nonce};
        const size_t sn = fields(salt, s), in = fields(info, i), dn = fields(aad, d);
        FL_REQUIRE(crypto::hkdfSha256(kFleet, {salt, sn}, {info, in}, key));
        char hex[1377] = {};
        const char* at = fl::strstr(x.post, "\"box\":\"");
        FL_REQUIRE(at);
        fl::memcpy(hex, at + 7, 1376);
        FL_REQUIRE(hexToBytes(hex, box));
        const u8 nonce[12] = {};
        FL_REQUIRE(crypto::aeadOpen(key, nonce, {aad, dn}, {box, 672},
                                    fl::span<const u8, 16>(box + 672, 16), plain));
        FL_CHECK_EQ(fl::memcmp(plain, "{\"ssid\":\"Home\",\"pass\":\"password1\"", 32), 0);
    }
    FL_SUBCASE("requests that name no challenge change nothing") {
        FL_REQUIRE(x.box(home, 2));
        FL_CHECK_FALSE(page.open(kFleet, asBytes("{}"), 2, table, got));
        FL_REQUIRE(y.ask(page, 1));
        FL_REQUIRE(y.box(home, 2));
        WifiChallengeSet other;
        FL_CHECK_FALSE(other.open(kFleet, asBytes(y.post), 2, table, got));
        FL_CHECK_FALSE(page.issue(kFleet, "Kitchen", "bad", meshNonce, 2, y.reply));
        FL_CHECK(page.open(kFleet, asBytes(x.post), 2, table, got));
    }
    FL_SUBCASE("a named challenge is used up even if the box fails") {
        FL_REQUIRE(x.box(home, 2));
        char* at = const_cast<char*>(fl::strstr(x.post, "\"box\":\"")) + 7;  // ok const cast: local buffer
        at[0] = at[0] == '0' ? '1' : '0';
        FL_CHECK_FALSE(page.open(kFleet, asBytes(x.post), 2, table, got));
        FL_REQUIRE(x.box(home, 2));
        FL_CHECK_FALSE(page.open(kFleet, asBytes(x.post), 2, table, got));
    }
    FL_SUBCASE("three are kept, the oldest goes first") {
        Helper more[3];
        for (u32 i = 0; i < 3; ++i) FL_REQUIRE(more[i].ask(page, 10 + i));
        FL_REQUIRE(x.box(home, 2));
        FL_CHECK_FALSE(page.open(kFleet, asBytes(x.post), 20, table, got));
        for (auto& h : more) {
            FL_REQUIRE(h.box(home, 2));
            FL_CHECK(page.open(kFleet, asBytes(h.post), 20, table, got));
        }
    }
    FL_SUBCASE("two helpers") {
        FL_REQUIRE(y.ask(page, 2));
        FL_REQUIRE(x.box(home, 2, "Demo"));
        FL_REQUIRE(y.box(home, 2, "Hall"));
        FL_REQUIRE(page.open(kFleet, asBytes(x.post), 3, table, got));
        FL_CHECK_EQ(judgeHandoff(nullptr, got), HandoffAction::APPLY);
        const Credentials pending = got;
        FL_REQUIRE(page.open(kFleet, asBytes(y.post), 4, table, got));
        FL_CHECK_EQ(judgeHandoff(&pending, got), HandoffAction::DUPLICATE);
        FL_CHECK_EQ(judgeHandoff(&pending, credentials("Home", "password2")), HandoffAction::BUSY);
        Credentials roam = pending;
        roam.mIsRoamSwitch = true;
        FL_CHECK_EQ(judgeHandoff(&roam, got), HandoffAction::APPLY);

        FL_CHECK_EQ(handoffOutcome("HTTP/1.1 200 OK\r\n"), HealOutcome::DELIVERED);
        FL_CHECK_EQ(handoffOutcome("HTTP/1.1 401 Unauthorized\r\n"), HealOutcome::FAILED);
        FL_CHECK_EQ(handoffOutcome(""), HealOutcome::FAILED);
        PeerHealScheduler sched;
        for (u32 i = 0; i < 3; ++i) {
            sched.recordAttempt("FastLED-Kitchen-Setup", handoffOutcome("HTTP/1.1 409 Conflict\r\n"),
                                1000, 180000u);
        }
        FL_CHECK_FALSE(sched.isPaused(1000));
        FL_CHECK(sched.isOnCooldown("FastLED-Kitchen-Setup", 1000 + kPeerHealBusyCooldownMs - 1));
        FL_CHECK_FALSE(sched.isOnCooldown("FastLED-Kitchen-Setup", 1000 + kPeerHealBusyCooldownMs));
    }
}

FL_TEST_CASE("wifi_portal mesh - a hop limit is not a user choice") {
    Options opts;
    opts.enable_peer_sharing = true;
    CredentialTable table;
    const auto handoff = [&](const char* pass, u8 hops) {
        WifiChallengeSet page;
        Helper h;
        Credentials got;
        return h.ask(page, 1) && h.box(credentials("Home", pass), hops) &&
               page.open(kFleet, asBytes(h.post), 2, table, got) && table.commit(got);
    };
    const auto reload = [&]() {
        u8 blob[kCredentialBlobCap];
        const size_t n = table.encodeBlob(blob);
        return n && table.decodeBlob({blob, n});
    };
    FL_REQUIRE(handoff("oldpass12", 0));
    FL_REQUIRE(reload());
    FL_CHECK_FALSE(table.find("Home")->mNoShare);
    FL_CHECK_FALSE(mayShareNetwork(opts, true, table, "Home"));
    FL_REQUIRE(handoff("newpass34", 0));
    FL_CHECK_EQ(fl::strcmp(table.find("Home")->mPass, "newpass34"), 0);
    FL_CHECK_FALSE(mayShareNetwork(opts, true, table, "Home"));
    FL_REQUIRE(handoff("newpass56", 2));
    FL_CHECK(mayShareNetwork(opts, true, table, "Home"));

    // Roaming to it changes neither flag. The user's own entry lifts the limit.
    FL_REQUIRE(handoff("newpass56", 0));
    Credentials own = credentials("Home", "newpass56");
    own.mIsRoamSwitch = true;
    FL_REQUIRE(table.commit(own));
    FL_CHECK_FALSE(mayShareNetwork(opts, true, table, "Home"));
    own.mIsRoamSwitch = false;
    FL_REQUIRE(table.commit(own));
    FL_CHECK(mayShareNetwork(opts, true, table, "Home"));

    // A real choice blocks updates and survives a reload.
    own.mShareChoiceMade = true;
    own.mShareWithPeers = false;
    FL_REQUIRE(table.commit(own));
    FL_REQUIRE(reload());
    FL_CHECK_FALSE(handoff("evilpass78", 2));
    FL_CHECK_EQ(fl::strcmp(table.find("Home")->mPass, "newpass56"), 0);
    own.mShareWithPeers = true;
    FL_REQUIRE(table.commit(own));
    FL_CHECK(mayShareNetwork(opts, true, table, "Home"));
}

FL_TEST_CASE("wifi_portal mesh - later sharing keeps to the hops left") {
    Options opts;
    opts.enable_peer_sharing = true;
    CredentialTable table;
    Credentials net = credentials("Home", "password1");
    const auto commit = [&](const char* from, u8 hops) {
        fl::memset(net.mFromPeer, 0, sizeof(net.mFromPeer));
        fl::memcpy(net.mFromPeer, from, fl::strlen(from));
        net.mHopsLeft = hops;
        FL_REQUIRE(table.commit(net));
        u8 blob[kCredentialBlobCap];
        const size_t n = table.encodeBlob(blob);
        FL_REQUIRE(table.decodeBlob({blob, n}));
        return shareHops(opts, table, "Home");
    };
    FL_CHECK_EQ(shareHops(opts, table, "Home"), 0);  // Not saved
    for (u8 hops = 0; hops <= kMaxShareHops; ++hops) {
        FL_CHECK_EQ(commit("Demo", hops), hops < 3 ? hops : 3);
        FL_CHECK_EQ(mayShareNetwork(opts, true, table, "Home"), hops > 0);
    }
    FL_CHECK_EQ(commit("Demo", 1), 1);
    opts.max_share_hops = 255;
    FL_CHECK_EQ(shareHops(opts, table, "Home"), 1);
    // The owner's own entry gets the whole budget, whatever it says.
    FL_CHECK_EQ(commit("", 0), kMaxShareHops);
    opts.max_share_hops = 0;
    FL_CHECK_EQ(shareHops(opts, table, "Home"), 0);
    FL_CHECK_FALSE(mayShareNetwork(opts, true, table, "Home"));
}

FL_TEST_CASE("wifi_portal mesh - a table saved before hop counts still loads") {
    Options opts;
    CredentialTable table;
    FL_REQUIRE(table.upsert("Home", "password1", 90, true));
    u8 blob[kCredentialBlobCap];
    const size_t n = table.encodeBlob(blob);
    FL_REQUIRE_EQ(n, 112u);
    const auto load = [&](u8 version, u8 flags) {
        blob[4] = version;
        blob[8 + 99] = flags;
        u32 crc = 0xffffffffu;  // Standard CRC-32, to write a blob by hand
        for (size_t i = 0; i < n - 4; ++i) {
            crc ^= blob[i];
            for (int b = 0; b < 8; ++b) crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0u);
        }
        crc = ~crc;
        for (int i = 0; i < 4; ++i) blob[n - 4 + i] = static_cast<u8>(crc >> (8 * i));
        CredentialTable loaded;
        FL_REQUIRE(loaded.decodeBlob({blob, n}));
        FL_CHECK_EQ(fl::strcmp(loaded.find("Home")->mPass, "password1"), 0);
        FL_CHECK_EQ(loaded.find("Home")->mPriority, 90);
        return shareHops(opts, loaded, "Home");
    };
    FL_CHECK_EQ(load(1, 1), 3);
    FL_CHECK_EQ(load(2, 1 | 2), 3);
    FL_CHECK_EQ(load(2, 1 | 8), 0);  // Was marked "do not pass on"
    FL_CHECK_EQ(load(2, 1 | (2 << 4)), 1);

    // Firmware without counts still sees "do not pass on".
    Credentials last = credentials("Home", "password1");
    last.mFromPeer[0] = 'D';
    FL_REQUIRE(table.commit(last));
    FL_REQUIRE_EQ(table.encodeBlob(blob), n);
    FL_CHECK_EQ(blob[4], 2);
    FL_CHECK((blob[8 + 99] & 8) != 0);
}

FL_TEST_CASE("wifi_portal mesh - hop counts stay within the packet") {
    FL_CHECK_EQ(clampShareHops(0), 0);
    FL_CHECK_EQ(clampShareHops(3), 3);
    WifiChallengeSet page;
    Helper h;
    FL_REQUIRE(h.ask(page, 1));
    FL_CHECK_FALSE(h.box(credentials("Home", "password1"), kMaxShareHops + 1));
    FL_CHECK(h.box(credentials("Home", "password1"), clampShareHops(255)));
}

FL_TEST_CASE("wifi_portal mesh - bulletin replay and sequence") {
    const fl::span<const u8, 32> key(kFleet);
    BulletinInbox inbox;
    const auto hear = [&](u16 seq, u32 now, u16 source = 77) {
        char ssid[33];
        BulletinMessage m;
        formatBulletinSsid(BulletinOp::RECONNECT_NUDGE, seq, source, 0, key, true, ssid, sizeof(ssid));
        inbox.beginScan();
        return parseBulletinSsid(ssid, -50, m) && inbox.accept(m, 5, key, true, now);
    };
    FL_SUBCASE("signed entries do not expire") {
        for (u16 i = 1; i < 6; ++i) FL_CHECK(hear(i, i * 1000));
        for (u16 i = 1; i < 6; ++i) {
            FL_CHECK_FALSE(hear(i, kBulletinDedupExpiryMs * 2));
            FL_CHECK_FALSE(hear(i, 0x90000000u));
        }
        FL_CHECK(hear(6, 0x90000000u));
    }
    FL_SUBCASE("nudges are obeyed rarely") {
        FL_CHECK(inbox.canExecuteNudge(1000));
        inbox.recordNudgeExecuted(1000);
        FL_CHECK_FALSE(inbox.canExecuteNudge(1000 + 599999u));
        FL_CHECK(inbox.canExecuteNudge(1000 + 600000u));
    }
    FL_SUBCASE("the sequence wraps and skips zero") {
        FL_CHECK(hear(0xfffeu, 1));
        FL_CHECK(hear(0xffffu, 2));
        FL_CHECK(hear(1, 3));
        FL_CHECK_FALSE(hear(0xffffu, 4));
        FL_CHECK_FALSE(hear(static_cast<u16>(1 + 0x8000u), 5));
        FL_CHECK(hear(0x8000u, 6));  // 32767 ahead is the limit
        FL_CHECK(hear(0xffffu, 7));  // and so an old number is good again
        BulletinSequence seq;
        seq.restore(0xfff0u);
        u16 last = 0;
        bool zero = false;
        for (int i = 0; i < 40; ++i) {
            if (seq.needsReserve()) zero |= seq.reserve() == 0;
            last = seq.next();
            zero |= last == 0;
        }
        FL_CHECK_FALSE(zero);
        FL_CHECK_EQ(last, 25u);
        seq.restore(static_cast<u16>(0u - kBulletinSeqBlock));
        FL_CHECK(seq.reserve() != 0);
        for (u16 i = 1; i < kBulletinSeqBlock; ++i) seq.next();
        FL_CHECK_EQ(seq.next(), 1u);
        FL_CHECK(seq.needsReserve());
    }
    FL_SUBCASE("a sender keeps counting across restarts with few writes") {
        u16 flash = 0, last = 0;
        int writes = 0;
        u32 now = 0;
        for (int boot = 0; boot < 4; ++boot) {
            BulletinSequence seq;
            seq.restore(flash);
            FL_CHECK_EQ(seq.next(), 0u);  // Nothing may go out before the block is stored
            for (int i = 0; i < 40; ++i) {
                if (seq.needsReserve()) {
                    flash = seq.reserve();
                    ++writes;
                }
                const u16 s = seq.next();
                FL_CHECK(s > last);
                last = s;
                FL_CHECK(hear(s, ++now));
            }
        }
        FL_CHECK_EQ(writes, 8);
    }
}

FL_TEST_CASE("wifi_portal mesh - fake setup access points") {
    PeerHealScheduler sched;
    PeerTable peers;
    PeerInfo target;
    Options opts;
    opts.enable_peer_sharing = true;
    opts.min_dwell_ms = 0;
    opts.peer_heal_scan_interval_ms = 1;
    sched.reset("Demo", 0);
    sched.onOnline(0);

    FL_SUBCASE("fresh names do not reset the pause") {
        u32 now = 100000;
        u32 visits = 0;
        for (int i = 0; i < 24 * 60; ++i, now += 60000) {
            char name[16], ssid[33];
            fl::snprintf(name, sizeof(name), "Fake%d", i);
            formatSetupApSsid(name, ssid, sizeof(ssid));
            peers.clear();
            peers.upsertSetupPeer(name, ssid, -20, now, true);
            if (!sched.shouldStartScan(now, true, false, opts)) continue;
            FL_REQUIRE(sched.selectPeer(peers, now, false, target));
            ++visits;
            sched.recordAttempt(target.mApSsid, HealOutcome::FAILED, now, 180000u);
        }
        FL_CHECK(visits <= 30u);  // One day, one new name a minute
        FL_CHECK(visits >= 20u);  // Still looks about once an hour
        FL_CHECK(sched.isPaused(now));
        FL_CHECK_FALSE(sched.selectPeer(peers, now, true, target));
        sched.recordAttempt("FastLED-Real-Setup", HealOutcome::DELIVERED, now, 180000u);
        FL_CHECK_FALSE(sched.isPaused(now));
    }
    FL_SUBCASE("one failure does not pause, two do, new credentials resume") {
        sched.recordAttempt("a", HealOutcome::FAILED, 1000, 180000u);
        FL_CHECK_FALSE(sched.isPaused(1000));
        sched.recordAttempt("b", HealOutcome::FAILED, 2000, 180000u);
        FL_CHECK(sched.isPaused(2000 + kPeerHealPauseBaseMs - 1));
        FL_CHECK_FALSE(sched.isPaused(2000 + kPeerHealPauseBaseMs));
        sched.recordAttempt("c", HealOutcome::FAILED, 2000, 180000u);
        FL_CHECK(sched.isPaused(2000 + 2 * kPeerHealPauseBaseMs - 1));
        sched.endPause();
        FL_CHECK_FALSE(sched.isPaused(2000));
    }
    FL_SUBCASE("a signed SOS goes before a stronger signal, for five minutes") {
        peers.upsertSetupPeer("Loud", "FastLED-Loud-Setup", -20, 1000, true);
        peers.upsertSetupPeer("Kitchen", "FastLED-Kitchen-Setup", -80, 1000, true);
        FL_REQUIRE(sched.selectPeer(peers, 1000, false, target));
        FL_CHECK_EQ(fl::strcmp(target.mName, "Loud"), 0);
        sched.noteSignedSos(bulletinNodeHash("Kitchen"), 1000);
        for (bool pass : {false, true}) {
            FL_REQUIRE(sched.selectPeer(peers, 1000, pass, target));
            FL_CHECK_EQ(fl::strcmp(target.mName, "Kitchen"), 0);
        }
        FL_REQUIRE(sched.selectPeer(peers, 1001 + kSignedSosWindowMs, false, target));
        FL_CHECK_EQ(fl::strcmp(target.mName, "Loud"), 0);
    }
}

FL_TEST_CASE("wifi_portal mesh - a beacon does not clear a setup AP sighting") {
    PeerTable peers;
    PeerInfo target;
    PeerHealScheduler sched;
    peers.upsertSetupPeer("Kitchen", "FastLED-Kitchen-Setup", -50, 1000, true);
    for (u32 i = 0; i < 40; ++i) {
        char name[16], ip[16];
        fl::snprintf(name, sizeof(name), "X%u", static_cast<unsigned>(i));
        fl::snprintf(ip, sizeof(ip), "10.0.1.%u", static_cast<unsigned>(i));
        peers.upsertOnlinePeer(name, ip, -1, 2000 + i);
        peers.upsertOnlinePeer("Kitchen", ip, -1, 2000 + i);
    }
    FL_REQUIRE(sched.selectPeer(peers, 3000, false, target));
    FL_CHECK_EQ(fl::strcmp(target.mApSsid, "FastLED-Kitchen-Setup"), 0);
    FL_CHECK_EQ(target.mRssi, -50);
    FL_CHECK_EQ(fl::strcmp(target.mIp, "10.0.1.39"), 0);  // Messages can still find it

    PeerTable verified = peers;
    verified.upsertOnlinePeer("Kitchen", kIpB, -40, 3000, true);
    FL_CHECK_FALSE(sched.selectPeer(verified, 3000, false, target));
    // An old sighting does give way.
    peers.upsertOnlinePeer("Kitchen", kIpB, -40, 1001 + kPeerExpiryMs);
    FL_CHECK_FALSE(sched.selectPeer(peers, 1001 + kPeerExpiryMs, false, target));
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

// ---------------------------------------------------------------------------
// The setup network's password comes from the fleet key
// ---------------------------------------------------------------------------

namespace {
bool fixedRandom(fl::span<char, 33> out) FL_NO_EXCEPT {
    fl::memcpy(out.data(), "00112233445566778899aabbccddeeff", 33);
    return true;
}
bool noRandom(fl::span<char, 33>) FL_NO_EXCEPT { return false; }
}  // namespace

FL_TEST_CASE("wifi_portal setup password - derivation") {
    // Expected values come from Python hmac/hashlib, not from this code.
    u8 key[32];
    for (u8 i = 0; i < 32; ++i) key[i] = i;
    char password[kSetupPasswordLen + 1], other[kSetupPasswordLen + 1], hex[65];
    FL_REQUIRE(deriveSetupPassword(key, password));
    FL_CHECK_EQ(fl::strcmp(password, "8xpv-tfka-eha1-0pxm"), 0);
    FL_REQUIRE(deriveSetupPassword(kFleet, other));
    FL_CHECK_EQ(fl::strcmp(other, "85n1-7zhf-wd5q-0bff"), 0);

    // No group of the password shows up in the key.
    FL_REQUIRE(bytesToLowerHex(key, hex));
    for (size_t i = 0; i < kSetupPasswordLen; i += 5) {
        char group[5] = {password[i], password[i + 1], password[i + 2], password[i + 3], 0};
        FL_CHECK_FALSE(fl::strstr(hex, group));
    }

    const u8 wrong[31] = {1};
    for (MeshKey bad : {MeshKey(), MeshKey(wrong)}) {
        fl::memset(password, 'x', sizeof(password));
        FL_CHECK_FALSE(deriveSetupPassword(bad, password));
        FL_CHECK_EQ(password[0], '\0');
    }
    char small[kSetupPasswordLen] = {'x'};
    FL_CHECK_FALSE(deriveSetupPassword(key, small));
    FL_CHECK_EQ(small[0], '\0');
}

FL_TEST_CASE("wifi_portal setup password - access point settings") {
    SetupApControl control;
    ApSettings ap;
    char password[kSetupPasswordLen + 1];
    FL_REQUIRE(deriveSetupPassword(kFleet, password));
    const u8 broken[31] = {1};

    FL_SUBCASE("setup with a key") {
        FL_REQUIRE(control.choose(ApPurpose::SETUP, kFleet, nullptr, ap));
        FL_CHECK(ap.mSecured);
        FL_CHECK_EQ(fl::strcmp(ap.mPassword, password), 0);
    }
    FL_SUBCASE("setup without a key is open") {
        ap.mSecured = true;
        ap.mPassword[0] = 'x';
        FL_REQUIRE(control.choose(ApPurpose::SETUP, MeshKey(), nullptr, ap));
        FL_CHECK_FALSE(ap.mSecured);
        FL_CHECK_EQ(ap.mPassword[0], '\0');
    }
    FL_SUBCASE("setup whose key gives no password does not start") {
        ap.mPassword[0] = 'x';
        FL_CHECK_FALSE(control.choose(ApPurpose::SETUP, broken, fixedRandom, ap));
        FL_CHECK_EQ(ap.mPassword[0], '\0');
    }
    FL_SUBCASE("a bulletin always gets a random password") {
        for (MeshKey key : {MeshKey(), MeshKey(kFleet), MeshKey(broken)}) {
            FL_REQUIRE(control.choose(ApPurpose::BULLETIN, key, fixedRandom, ap));
            FL_CHECK(ap.mSecured);
            FL_CHECK_EQ(fl::strcmp(ap.mPassword, "00112233445566778899aabbccddeeff"), 0);
            FL_CHECK_FALSE(control.choose(ApPurpose::BULLETIN, key, nullptr, ap));
            FL_CHECK_FALSE(control.choose(ApPurpose::BULLETIN, key, noRandom, ap));
            FL_CHECK_EQ(ap.mPassword[0], '\0');
        }
    }
}

FL_TEST_CASE("wifi_portal setup password - a key change restarts the network") {
    SetupApControl control;
    ApSettings ap;
    const u8 second[32] = {8};
    const auto change = [&](MeshKey before, MeshKey after) {
        FL_REQUIRE(control.choose(ApPurpose::SETUP, before, nullptr, ap));
        FL_CHECK_FALSE(control.mustRestart());
        control.onKey(before, after);
        return control.mustRestart();
    };
    FL_CHECK(change(MeshKey(), kFleet));    // gained
    FL_CHECK(change(kFleet, second));       // changed
    FL_CHECK(change(second, MeshKey()));    // lost
    FL_CHECK_FALSE(change(kFleet, kFleet)); // reloaded, the same
    FL_CHECK_FALSE(change(MeshKey(), MeshKey()));

    // A bulletin in between does not hide the change, new settings settle it.
    FL_CHECK(change(MeshKey(), kFleet));
    FL_REQUIRE(control.choose(ApPurpose::BULLETIN, kFleet, fixedRandom, ap));
    FL_CHECK(control.mustRestart());
    FL_REQUIRE(control.choose(ApPurpose::SETUP, kFleet, nullptr, ap));
    FL_CHECK_FALSE(control.mustRestart());

    // A network that could not start is not taken as up to date.
    const u8 broken[31] = {1};
    FL_CHECK(change(kFleet, broken));
    FL_CHECK_FALSE(control.choose(ApPurpose::SETUP, broken, nullptr, ap));
    FL_CHECK(control.mustRestart());
}

FL_TEST_CASE("wifi_portal setup password - unreadable key storage never opens the network") {
    using S = StoredKey;
    FleetKeyLoad load;
    SetupApControl control;
    ApSettings ap;
    FL_CHECK(load.due(0, 0));

    FL_SUBCASE("a controller that never had a key") {
        FL_REQUIRE(load.onRead(S::NONE, false, 0, 1000));
        control.onKey({}, {});
        FL_CHECK(control.choose(ApPurpose::SETUP, {}, nullptr, ap));
        FL_CHECK_FALSE(ap.mSecured);
        FL_CHECK_FALSE(load.due(0, 999999));
        FL_CHECK(load.due(1, 1001));  // Link saved one
    }
    FL_SUBCASE("without a key in use, nothing starts until a read works") {
        FL_CHECK_FALSE(load.onRead(S::UNREADABLE, false, 0, 1000));
        FL_CHECK(load.unreadable());
        control.onKeyUnreadable({});
        FL_CHECK_FALSE(control.choose(ApPurpose::SETUP, {}, nullptr, ap));
        FL_CHECK(control.choose(ApPurpose::BULLETIN, {}, fixedRandom, ap));
        FL_CHECK_FALSE(load.due(0, 1000 + kKeyRetryMs - 1));
        FL_CHECK(load.due(0, 1000 + kKeyRetryMs));
        FL_SUBCASE("a key") {
            FL_REQUIRE(load.onRead(S::FOUND, false, 0, 4000));
            control.onKey({}, kFleet);
            FL_REQUIRE(control.choose(ApPurpose::SETUP, kFleet, nullptr, ap));
            FL_CHECK(ap.mSecured);
        }
        FL_SUBCASE("no key after all") {
            FL_REQUIRE(load.onRead(S::NONE, false, 0, 4000));
            control.onKey({}, {});
            FL_CHECK(control.choose(ApPurpose::SETUP, {}, nullptr, ap));
        }
        FL_CHECK_FALSE(load.unreadable());
        FL_CHECK_FALSE(load.due(0, 999999));
    }
    FL_SUBCASE("a running open network stops") {
        FL_REQUIRE(control.choose(ApPurpose::SETUP, {}, nullptr, ap));
        control.onKeyUnreadable({});
        FL_CHECK(control.mustRestart());
        FL_CHECK_FALSE(control.choose(ApPurpose::SETUP, {}, nullptr, ap));
    }
    FL_SUBCASE("the last good key stays in use") {
        FL_REQUIRE(load.onRead(S::FOUND, false, 0, 1000));
        control.onKey({}, kFleet);
        FL_REQUIRE(control.choose(ApPurpose::SETUP, kFleet, nullptr, ap));
        FL_CHECK_FALSE(load.onRead(S::UNREADABLE, false, 1, 2000));
        control.onKeyUnreadable(kFleet);
        FL_CHECK_FALSE(control.mustRestart());
        FL_REQUIRE(control.choose(ApPurpose::SETUP, kFleet, nullptr, ap));
        FL_CHECK(ap.mSecured);
        FL_CHECK(load.due(1, 2000 + kKeyRetryMs));
    }
    FL_SUBCASE("a key saved by the sketch is not read again") {
        FL_REQUIRE(load.onRead(S::FOUND, true, 0, 1000));
        FL_CHECK_FALSE(load.due(1, 999999));
        load.reset();
        FL_CHECK_FALSE(load.onRead(S::UNREADABLE, true, 0, 1000));
        load.onExplicit();
        FL_CHECK_FALSE(load.unreadable());
        FL_CHECK_FALSE(load.due(1, 999999));
    }
}

FL_TEST_CASE("wifi_portal setup page - sockets follow the access point's interface") {
    using A = PortalSocketAction;
    FL_CHECK_EQ(judgePortalSockets(0, 0, 0), A::WAIT);
    FL_CHECK_EQ(judgePortalSockets(0, 3, 10), A::OPEN);
    FL_CHECK_EQ(judgePortalSockets(3, 3, 999999), A::KEEP);
    FL_CHECK_EQ(judgePortalSockets(3, 0, 0), A::CLOSE);   // Access point went down
    FL_CHECK_EQ(judgePortalSockets(3, 4, 0), A::OPEN);    // Destroyed and made again
    FL_CHECK_EQ(judgePortalSockets(0, 0, kPortalSocketWaitMs), A::GIVE_UP);
    FL_CHECK_EQ(judgePortalSockets(0, 3, kPortalSocketWaitMs), A::OPEN);  // poll() was late
    FL_CHECK_EQ(judgePortalSockets(0, -1, 0), A::WAIT);
}

FL_TEST_CASE("wifi_portal setup password - helpers skip open networks and join with it") {
    PeerTable peers;
    PeerHealScheduler sched;
    PeerInfo target;
    PeerJoin join;
    char password[kSetupPasswordLen + 1];
    FL_REQUIRE(deriveSetupPassword(kFleet, password));

    peers.upsertSetupPeer("Open", "FastLED-Open-Setup", -10, 1000, false);
    FL_CHECK_EQ(peers.countNeedingWifi(), 1);  // Still listed for the user
    for (bool pass : {false, true}) FL_CHECK_FALSE(sched.selectPeer(peers, 1000, pass, target));
    FL_CHECK_FALSE(preparePeerJoin(kFleet, peers.data()[0], join));
    FL_CHECK_FALSE(sched.isPaused(1000));
    FL_CHECK_FALSE(sched.isOnCooldown("FastLED-Open-Setup", 1000));

    peers.upsertSetupPeer("Kitchen", "FastLED-Kitchen-Setup", -80, 1000, true);
    for (bool pass : {false, true}) {
        FL_REQUIRE(sched.selectPeer(peers, 1000, pass, target));
        FL_CHECK_EQ(fl::strcmp(target.mName, "Kitchen"), 0);
    }
    FL_REQUIRE(preparePeerJoin(kFleet, target, join));
    FL_CHECK_EQ(fl::strcmp(join.mSsid, "FastLED-Kitchen-Setup"), 0);
    FL_CHECK_EQ(fl::strcmp(join.mPassword, password), 0);
    FL_CHECK_FALSE(preparePeerJoin(MeshKey(), target, join));
    FL_CHECK_EQ(join.mPassword[0], '\0');

    // An open copy of the same name neither hides the real one nor keeps it alive.
    peers.upsertSetupPeer("Kitchen", "FastLED-Kitchen-Setup", -5, 2000, false);
    FL_REQUIRE(sched.selectPeer(peers, 2000, false, target));
    FL_CHECK_EQ(target.mRssi, -80);
    FL_CHECK_EQ(target.mLastSeenMs, 1000u);
    // Later it may take the entry, and a secured one always does.
    peers.upsertSetupPeer("Kitchen", "FastLED-Kitchen-Setup", -5, 1001 + kPeerExpiryMs, false);
    FL_CHECK_FALSE(sched.selectPeer(peers, 1001 + kPeerExpiryMs, false, target));
    peers.upsertSetupPeer("Kitchen", "FastLED-Kitchen-Setup", -60, 1002 + kPeerExpiryMs, true);
    FL_CHECK(sched.selectPeer(peers, 1002 + kPeerExpiryMs, false, target));
}

FL_TEST_CASE("wifi_portal setup password - never in a message") {
    char password[kSetupPasswordLen + 1];
    FL_REQUIRE(deriveSetupPassword(kFleet, password));
    Snapshot snap;
    snap.mHasFleetKey = snap.mCanShare = snap.mPortalActive = true;
    PeerTable peers;
    peers.upsertSetupPeer("Kitchen", "FastLED-Kitchen-Setup", -60, 1, true);
    CredentialTable table;
    FL_REQUIRE(table.upsert("Home", "password1", 100, true));
    char json[kScanBufCap];
    formatStatusJson(snap, json, sizeof(json));
    FL_CHECK_FALSE(leaks(json, password));
    formatScanJson(false, {}, peers, json, sizeof(json));
    FL_CHECK_FALSE(leaks(json, password));
    formatPeersJson(peers, json, sizeof(json));
    FL_CHECK_FALSE(leaks(json, password));
    formatSavedNetworksJson(table, 1, json, sizeof(json));
    FL_CHECK_FALSE(leaks(json, password));
    formatBeaconJson("Kitchen", kIpA, -50, json, sizeof(json));
    FL_CHECK_FALSE(leaks(json, password));
    MeshNode a("A", kIpA), b("B", kIpB);
    FL_REQUIRE(a.start("B", kIpB, 1));
    FL_CHECK_FALSE(leaks(a.out, password));
    WifiChallengeSet page;
    Helper h;
    FL_REQUIRE(h.ask(page, 1));
    FL_REQUIRE(h.box(credentials("Home", "password1"), 2));
    FL_CHECK_FALSE(leaks(h.reply, password));
    FL_CHECK_FALSE(leaks(h.post, password));

    fl::net::WifiPortal portal;
    FL_CHECK_FALSE(portal.copySetupPassword(password));
    FL_CHECK_EQ(password[0], '\0');
}

// ---------------------------------------------------------------------------
// Saving, forgetting and listing networks
// ---------------------------------------------------------------------------

namespace {
/// Strict JSON parser (RFC 8259). fl::json also accepts text that browsers refuse,
/// such as a comma before a closing bracket.
struct JsonParser {
    const char* p;

    bool eat(char c) FL_NO_EXCEPT { return *p == c && ++p; }
    bool word(const char* w) FL_NO_EXCEPT {
        const size_t n = fl::strlen(w);
        if (fl::strncmp(p, w, n) != 0) return false;
        p += n;
        return true;
    }
    bool digits() FL_NO_EXCEPT {
        const char* start = p;
        while (*p >= '0' && *p <= '9') ++p;
        return p != start;
    }
    bool number() FL_NO_EXCEPT {
        eat('-');
        if (!eat('0') && !digits()) return false;
        return !eat('.') || digits();
    }
    bool string() FL_NO_EXCEPT {
        if (!eat('"')) return false;
        while (!eat('"')) {
            if (static_cast<u8>(*p) < 0x20) return false;
            if (!eat('\\')) {
                ++p;
            } else if (eat('u')) {
                for (int i = 0; i < 4; ++i, ++p) {
                    if (!*p || !fl::strchr("0123456789abcdefABCDEF", *p)) return false;
                }
            } else if (!*p || !fl::strchr("\"\\/bfnrt", *p++)) {
                return false;
            }
        }
        return true;
    }
    /// The items up to `close`, with `key` names if they are members.
    bool items(char close, bool key) FL_NO_EXCEPT {
        if (eat(close)) return true;
        do {
            if (key && !(string() && eat(':'))) return false;
            if (!value()) return false;
        } while (eat(','));
        return eat(close);
    }
    bool value() FL_NO_EXCEPT {
        if (eat('{')) return items('}', true);
        if (eat('[')) return items(']', false);
        if (*p == '"') return string();
        return word("true") || word("false") || word("null") || number();
    }
};

/// One object and nothing after it. The formatters write no spaces.
bool wholeJson(const char* s) FL_NO_EXCEPT {
    JsonParser json{s};
    return *s == '{' && json.value() && *json.p == '\0';
}

/// 31 copies of `filler`, then a letter that tells them apart.
void hardSsid(char (&out)[33], char filler, size_t i) FL_NO_EXCEPT {
    fl::memset(out, filler, 31);
    out[31] = static_cast<char>('a' + i);
    out[32] = '\0';
}
}  // namespace

FL_TEST_CASE("wifi_portal - JSON stays whole with hostile names") {
    FL_REQUIRE(wholeJson("{\"a\":[1,{\"b\":\"\\\"\"}]}"));
    FL_REQUIRE_FALSE(wholeJson("{\"a\":[1,]}"));
    FL_REQUIRE_FALSE(wholeJson("{\"a\":\"b"));
    FL_REQUIRE_FALSE(wholeJson("{\"nets\":[{\"ssid\":\"Home\"}{\"ssid\":\"Guest\"}]}"));
    FL_REQUIRE_FALSE(wholeJson("{\"nets\":[1}}"));
    FL_REQUIRE_FALSE(wholeJson("{\"a\":1}}"));
    FL_REQUIRE_FALSE(wholeJson("{\"a\":\"\x01\"}"));
    char json[kScanBufCap];
    for (char filler : {'x', '"', '\x01'}) {
        ScanEntry nets[kMaxScanEntries];
        CredentialTable table;
        PeerTable peers;
        for (size_t i = 0; i < kMaxScanEntries; ++i) hardSsid(nets[i].mSsid, filler, i);
        for (size_t i = 0; i < kMaxSavedNetworks; ++i) {
            char ssid[33];
            hardSsid(ssid, filler, i);
            FL_REQUIRE(table.upsert(ssid, "password1", 255, true));
        }
        peers.upsertSetupPeer("Kitchen", "FastLED-Kitchen-Setup", -80, 1, true);

        formatScanJson(false, nets, peers, json, sizeof(json));
        FL_CHECK(wholeJson(json));
        FL_CHECK(fl::strstr(json, "\"ssid\""));
        formatSavedNetworksJson(table, 1, json, kNetworksBufCap);
        FL_CHECK(wholeJson(json));
        FL_CHECK(fl::strstr(json, "\"ssid\""));
        // Ordinary names and quotes must not push a saved network off the list.
        if (filler != '\x01') FL_CHECK(fl::strstr(json, "xxxxf\"") || fl::strstr(json, "\\\"f\""));

        // Any size gives whole JSON or nothing.
        for (size_t cap = 1; cap <= sizeof(json); ++cap) {
            if (formatScanJson(true, nets, peers, json, cap)) FL_CHECK(wholeJson(json));
            if (formatSavedNetworksJson(table, 1, json, cap)) FL_CHECK(wholeJson(json));
            if (formatPeersJson(peers, json, cap)) FL_CHECK(wholeJson(json));
        }
    }
}

FL_TEST_CASE("wifi_portal - the longest status fits its buffer") {
    Snapshot snap;
    fl::memset(snap.mDeviceName, 'N', sizeof(snap.mDeviceName) - 1);
    fl::memset(snap.mApSsid, 'A', sizeof(snap.mApSsid) - 1);
    fl::memset(snap.mSsid, 1, sizeof(snap.mSsid) - 1);
    fl::memset(snap.mIp, '9', sizeof(snap.mIp) - 1);
    fl::memset(snap.mLastError, 'e', sizeof(snap.mLastError) - 1);
    snap.mRssi = -128;
    snap.mSavedNetworkCount = snap.mPeerCount = snap.mPeerSessionCount = 255;
    snap.mQuarantinedIpCount = snap.mPeersSharedCount = 255;
    snap.mEstimatedSwarmSize = 65535;
    snap.mDroppedFloodPackets = 0xffffffffu;
    char json[kStatusBufCap];
    const size_t n = formatStatusJson(snap, json, sizeof(json));
    FL_CHECK_EQ(n, fl::strlen(json));
    FL_CHECK(wholeJson(json));
    FL_CHECK(fl::strstr(json, "\"err\":\"eee"));
    for (size_t cap = 1; cap <= sizeof(json); ++cap) {
        if (formatStatusJson(snap, json, cap)) FL_CHECK(wholeJson(json));
    }
}

FL_TEST_CASE("wifi_portal - the setup page is plain ASCII") {
    for (const char* p = portalHtml(); *p; ++p) FL_REQUIRE(static_cast<u8>(*p) < 0x80);
}

FL_TEST_CASE("wifi_portal - a network the table refuses is not reported as saved") {
    CredentialTable table;
    CredentialTxn txn;
    Credentials done;
    const char* names[] = {"N0", "N1", "N2", "N3", "N4", "N5"};
    for (const char* name : names) {
        FL_REQUIRE(table.upsert(name, "password1", 100, false));
        FL_REQUIRE(table.pin(name, true));
    }
    txn.start(credentials("New", "password1"), 1, 15000);
    FL_REQUIRE_EQ(txn.onDriverConfig(true), TxnAction::NONE);
    FL_CHECK_EQ(txn.onWifiConnected("Other", table, done), TxnAction::NONE);
    FL_CHECK_EQ(txn.onWifiConnected("New", table, done), TxnAction::ROLLBACK_NO_ROOM);
    FL_CHECK(txn.isActive());  // So the caller can roll it back
    FL_CHECK_EQ(done.mSsid[0], '\0');
    FL_CHECK_FALSE(table.find("New"));

    FL_REQUIRE(table.pin("N0", false));
    FL_CHECK_EQ(txn.onWifiConnected("New", table, done), TxnAction::COMMIT);
    FL_CHECK_FALSE(txn.isActive());
    FL_CHECK_EQ(fl::strcmp(done.mSsid, "New"), 0);
    FL_CHECK(table.find("New"));
}

FL_TEST_CASE("wifi_portal - a forgotten network is gone from every copy") {
    const auto plan = [](const char* NetworkCopies::*where) {
        NetworkCopies copies;
        copies.mHome = copies.mRollback = copies.mFlash = copies.mStation = "Other";
        copies.mQueued = copies.mTesting = copies.mSharing = "Other";
        if (where) copies.*where = "Gone";
        return planForget("Gone", copies);
    };
    FL_CHECK_FALSE(plan(nullptr).any());
    FL_CHECK(plan(&NetworkCopies::mHome).mHome);
    FL_CHECK_FALSE(plan(&NetworkCopies::mHome).mFlash);
    FL_CHECK(plan(&NetworkCopies::mRollback).mRollback);
    FL_CHECK(plan(&NetworkCopies::mQueued).mQueued);
    FL_CHECK(plan(&NetworkCopies::mTesting).mTest);
    FL_CHECK(plan(&NetworkCopies::mSharing).mSharing);
    // Flash is rewritten even while the radio is testing or visiting another network.
    FL_CHECK(plan(&NetworkCopies::mFlash).mFlash);
    FL_CHECK(plan(&NetworkCopies::mStation).mFlash);
    for (auto where : {&NetworkCopies::mHome, &NetworkCopies::mRollback, &NetworkCopies::mFlash,
                       &NetworkCopies::mStation, &NetworkCopies::mQueued,
                       &NetworkCopies::mTesting, &NetworkCopies::mSharing}) {
        FL_CHECK(plan(where).any());
    }
    FL_CHECK_FALSE(planForget("", NetworkCopies()).any());

    CredentialTable table;
    FL_CHECK_FALSE(table.best());
    FL_REQUIRE(table.upsert("Low", "password1", 10, false));
    FL_REQUIRE(table.upsert("High", "password1", 200, false));
    FL_REQUIRE(table.best());
    FL_CHECK_EQ(fl::strcmp(table.best()->mSsid, "High"), 0);
    FL_REQUIRE(table.upsert("Good", "password1", 5, true));
    FL_CHECK_EQ(fl::strcmp(table.best()->mSsid, "Good"), 0);
}

FL_TEST_CASE("wifi_portal setup page - other websites cannot use it") {
    using V = HttpVerdict;
    const auto ask = [](const char* line, const char* headers) {
        char raw[700];
        fl::snprintf(raw, sizeof(raw), "%s HTTP/1.1\r\n%s\r\n{}", line, headers);
        HttpRequest req;
        FL_REQUIRE(parseHttpRequest({raw, fl::strlen(raw)}, req));
        return judgeHttpRequest(req);
    };
#define OURS "Host: 192.168.4.1\r\n"
#define JSON "Content-Type: application/json\r\n"
    for (const char* post : {"POST /api/wifi", "POST /api/forget", "POST /api/share"}) {
        // Our page, with and without what browsers add
        FL_CHECK_EQ(ask(post, OURS JSON), V::HANDLE);
        FL_CHECK_EQ(ask(post, OURS JSON "Origin: http://192.168.4.1\r\n"), V::HANDLE);
        FL_CHECK_EQ(ask(post, "host:192.168.4.1:80 \r\norigin:\thttp://192.168.4.1:80\r\n"
                              "content-type: Application/JSON; charset=utf-8\r\n"), V::HANDLE);

        for (const char* host : {"", "Host:\r\n", "Host: evil.com\r\n", "Host: 192.168.4.1.evil.com\r\n",
                                 "Host: 192.168.4.1:81\r\n", "Host: 192.168.4.10\r\n",
                                 "Host: 192.168.4\r\n", "Host: evil@192.168.4.1\r\n",
                                 OURS OURS, OURS "Host: evil.com\r\n", "Host: evil.com\r\n" OURS}) {
            char headers[200];
            fl::snprintf(headers, sizeof(headers), "%s%s", host, JSON);
            FL_CHECK_EQ(ask(post, headers), V::REFUSE);
        }
        for (const char* origin : {"", "null", "http://evil.com", "https://192.168.4.1",
                                   "http://192.168.4.1.evil.com", "http://192.168.4.1/",
                                   "http://192.168.4.1:8080", "192.168.4.1", "abcd://192.168.4.1",
                                   "http://192.168.4.1\r\nOrigin: http://192.168.4.1",
                                   "http://192.168.4.1\r\nOrigin: null"}) {
            char headers[200];
            fl::snprintf(headers, sizeof(headers), OURS JSON "Origin: %s\r\n", origin);
            FL_CHECK_EQ(ask(post, headers), V::REFUSE);
        }
        for (const char* type : {"", "Content-Type: text/plain\r\n", "Content-Type:\r\n",
                                 "Content-Type: application/x-www-form-urlencoded\r\n",
                                 "Content-Type: multipart/form-data\r\n",
                                 "Content-Type: application/jsonx\r\n",
                                 "Content-Type: text/plain; application/json\r\n", JSON JSON,
                                 JSON "Content-Type: text/plain\r\n"}) {
            char headers[200];
            fl::snprintf(headers, sizeof(headers), OURS "%s", type);
            FL_CHECK_EQ(ask(post, headers), V::REFUSE);
        }
        // Far too long, even though it starts right
        char pad[300], headers[500];
        fl::memset(pad, 'a', sizeof(pad) - 1);
        pad[sizeof(pad) - 1] = '\0';
        fl::snprintf(headers, sizeof(headers), OURS "Content-Type: application/json;%s\r\n", pad);
        FL_CHECK_EQ(ask(post, headers), V::REFUSE);
        fl::snprintf(headers, sizeof(headers), JSON "Host: 192.168.4.1%s\r\n", pad);
        FL_CHECK_EQ(ask(post, headers), V::REFUSE);
    }

    // A browser asks with OPTIONS before it sends JSON across sites.
    FL_CHECK_EQ(ask("OPTIONS /api/wifi", OURS "Origin: http://evil.com\r\n"), V::REFUSE);
    FL_CHECK_EQ(ask("PUT /api/wifi", OURS JSON), V::REFUSE);

    // The page and its data exist under our address only.
    for (const char* get : {"GET /", "GET /index.html", "GET /api/status", "GET /api/scan",
                            "GET /api/networks", "GET /api/peers"}) {
        FL_CHECK_EQ(ask(get, OURS), V::HANDLE);
        FL_CHECK_EQ(ask(get, "Host: captive.apple.com\r\n"), V::REDIRECT);
        FL_CHECK_EQ(ask(get, OURS "Host: evil.com\r\n"), V::REDIRECT);
        FL_CHECK_EQ(ask(get, ""), V::REDIRECT);
    }
    FL_CHECK_EQ(ask("GET /generate_204", "Host: connectivitycheck.gstatic.com\r\n"), V::REDIRECT);

    // Siblings prove themselves with the fleet key.
    FL_CHECK_EQ(ask("GET /api/peer-challenge?c=x", OURS), V::HANDLE);
    FL_CHECK_EQ(ask("POST /api/peer-wifi", OURS), V::HANDLE);
    FL_CHECK_EQ(ask("POST /api/peer-wifi2", OURS), V::REFUSE);
#undef OURS
#undef JSON
}

FL_TEST_CASE("wifi_portal - Link and the portal take turns on the radio") {
    RadioShare radio;
    const auto pause = []() FL_NO_EXCEPT { std::this_thread::yield(); };  // okay std namespace
    const auto inOtherTask = [](const fl::function<bool()>& work) {
        bool result = false;
        std::thread task([&]() { result = work(); });  // okay std namespace
        task.join();
        return result;
    };

    // The portal is inside stop(), about to turn the driver off.
    radio.mutex().lock();
    FL_CHECK_FALSE(radio.hasLink());
    FL_CHECK_FALSE(inOtherTask([&]() { return radio.addLink(3, pause); }));  // Gives up, no deadlock
    FL_CHECK_FALSE(radio.hasLink());
    fl::atomic<bool> asked{false};
    bool added = false;
    bool link_during_stop = false;
    std::thread link([&]() {  // okay std namespace
        asked.store(true);
        added = radio.addLink(0xffffffffu, pause);
    });
    while (!asked.load()) pause();
    for (int i = 0; i < 1000; ++i) link_during_stop = link_during_stop || radio.hasLink();
    radio.mutex().unlock();
    link.join();
    FL_CHECK_FALSE(link_during_stop);
    FL_CHECK(added);
    FL_CHECK(radio.hasLink());  // The next stop() leaves the driver on
    radio.removeLink();
    FL_CHECK_FALSE(radio.hasLink());

    // The portal cannot claim the station between Link's check and its writes.
    FL_REQUIRE(radio.lockForLink(1, pause));
    FL_CHECK_FALSE(radio.portalOwnsSta());
    FL_CHECK_FALSE(inOtherTask([&]() {
        if (!radio.mutex().try_lock()) return false;
        radio.setPortalOwnsSta(true);
        radio.mutex().unlock();
        return true;
    }));
    radio.mutex().unlock();

    radio.setPortalActive(true);
    radio.setPortalOwnsSta(true);
    radio.setPortalActive(false);
    FL_CHECK_FALSE(radio.portalOwnsSta());
}
