// Host-side tests for fl::net::Link and its allocation-free protocol engine.

#include "test.h"
#include "fl/net/link.h"
#include "fl/net/link/protocol.h"
#include "fl/stl/cstring.h"
#include "fl/stl/string.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl::net::link;

namespace {

const char* kJobA = "0123456789abcdef0123456789abcdef";
const char* kJobB = "fedcba9876543210fedcba9876543210";
const char* kBootA = "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa";
const char* kShaA =
    "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
const char* kShaB =
    "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff";
const char* kLanOk =
    "http://192.168.1.42:8131/abcdef0123456789abcdef0123456789";

}  // namespace

FL_TEST_CASE("link protocol: bytesToHex encodes lowercase hex and checks capacity safely") {
    const fl::u8 raw[] = {0x00, 0x09, 0x0a, 0x7f, 0xff};
    char out[11];
    FL_REQUIRE_EQ(bytesToHex(fl::span<const fl::u8>(raw, sizeof(raw)), out, sizeof(out)), 10u);
    FL_CHECK_EQ(fl::string(out), fl::string("00090a7fff"));

    // Empty input
    char empty_out[1];
    FL_REQUIRE_EQ(bytesToHex(fl::span<const fl::u8>(raw, 0), empty_out, sizeof(empty_out)), 0u);
    FL_CHECK_EQ(empty_out[0], '\0');

    // Exact-size buffer without NUL room, zero cap, or null out must fail cleanly
    char small[10];
    FL_CHECK_EQ(bytesToHex(fl::span<const fl::u8>(raw, sizeof(raw)), small, sizeof(small)), 0u);
    FL_CHECK_EQ(bytesToHex(fl::span<const fl::u8>(raw, sizeof(raw)), small, 0), 0u);
    FL_CHECK_EQ(bytesToHex(fl::span<const fl::u8>(raw, sizeof(raw)), nullptr, 32), 0u);
}

FL_TEST_CASE("link protocol: isLowerHex validates exact length and lowercase hex") {
    FL_CHECK_TRUE(isLowerHex(kJobA, kJobIdHexLen));
    FL_CHECK_TRUE(isLowerHex(kShaA, kSha256HexLen));
    FL_CHECK_FALSE(isLowerHex(nullptr, 32));
    FL_CHECK_FALSE(isLowerHex("0123456789ABCDEF0123456789abcdef", 32));  // uppercase
    FL_CHECK_FALSE(isLowerHex("0123456789abcdef0123456789abcde", 32));   // short
    FL_CHECK_FALSE(isLowerHex("0123456789abcdef0123456789abcdef0", 32)); // long
    FL_CHECK_FALSE(isLowerHex("0123456789abcdef0123456789abcdeg", 32));  // non-hex
}

FL_TEST_CASE("link protocol: isValidLanUrl enforces RFC1918 private IPv4 and port 8131") {
    // Valid RFC 1918 ranges including single zero octets
    FL_CHECK_TRUE(isValidLanUrl("http://192.168.1.158:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_TRUE(isValidLanUrl("http://10.0.0.0:8131/ABCDEFGHIJKLMNOPQRSTUVWXYZ012345"));
    FL_CHECK_TRUE(isValidLanUrl("http://172.16.0.5:8131/abc_def-0123456789abcdef01234567"));
    FL_CHECK_TRUE(isValidLanUrl("http://172.31.255.254:8131/0123456789abcdef0123456789abcdef"));

    // Non-private, CGNAT, multicast, broadcast, loopback, link-local rejected
    FL_CHECK_FALSE(isValidLanUrl("http://8.8.8.8:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://127.0.0.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://169.254.1.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://100.64.0.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://224.0.0.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://0.0.0.0:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://255.255.255.255:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://172.15.0.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://172.32.0.1:8131/0123456789abcdef0123456789abcdef"));

    // Wrong scheme, port, credentials, query, fragment, path length/chars, leading zero
    FL_CHECK_FALSE(isValidLanUrl("https://192.168.1.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.1.1:80/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://user:pass@192.168.1.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.1.1:8131/0123456789abcdef0123456789abcdef?x=1"));
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.1.1:8131/0123456789abcdef0123456789abcdef#frag"));
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.1.1:8131/0123456789abcdef0123456789abcdef0"));  // 33 chars
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.1.1:8131/0123456789abcdef0123456789abcdef/"));  // trailing slash
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.1.1:8131/..23456789abcdef0123456789abcdef"));   // dots
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.1.1:8131/short"));
    FL_CHECK_FALSE(isValidLanUrl("http://10.00.0.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.01.1:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://192.168.1.256:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl("http://kitchen.local:8131/0123456789abcdef0123456789abcdef"));
    FL_CHECK_FALSE(isValidLanUrl(nullptr));
}

FL_TEST_CASE("link protocol: isValidBaseUrl enforces https, trailing slash, and rejects unsafe chars") {
    FL_CHECK_TRUE(isValidBaseUrl("https://fastled.dev/api/link/", false));
    FL_CHECK_FALSE(isValidBaseUrl("http://127.0.0.1:8129/api/link/", false));
    FL_CHECK_TRUE(isValidBaseUrl("http://127.0.0.1:8129/api/link/", true));
    FL_CHECK_FALSE(isValidBaseUrl("https://fastled.dev/api/link", false));   // missing trailing slash
    FL_CHECK_FALSE(isValidBaseUrl("https://", false));
    FL_CHECK_FALSE(isValidBaseUrl("https:///", false));
    FL_CHECK_FALSE(isValidBaseUrl("ftp://fastled.dev/api/link/", true));
    FL_CHECK_FALSE(isValidBaseUrl("https://fastled.dev/api link/", false));
    FL_CHECK_FALSE(isValidBaseUrl("https://fastled.dev/api\n/link/", false));
    FL_CHECK_FALSE(isValidBaseUrl("https://fastled.dev/?q=/", false));
    FL_CHECK_FALSE(isValidBaseUrl("https://fastled.dev/#frag/", false));
    FL_CHECK_FALSE(isValidBaseUrl("https://user@fastled.dev/api/link/", false));
    FL_CHECK_FALSE(isValidBaseUrl(nullptr, true));

    // > 192 chars after scheme rejected
    fl::string long_url = "https://fastled.dev/";
    for (int i = 0; i < 190; ++i) {
        long_url += "a";
    }
    long_url += "/";
    FL_CHECK_FALSE(isValidBaseUrl(long_url.c_str(), false));
}

FL_TEST_CASE("link protocol: buildPollRequest and buildClaimRequest produce exact wire JSON") {
    char buf[256];
    PollReport rep;
    rep.boot = kBootA;
    rep.job_id = kJobA;
    rep.running_sha = kShaA;
    rep.relay_fallback = true;

    const size_t n = buildPollRequest(buf, sizeof(buf), rep);
    FL_REQUIRE(n > 0);
    const fl::string expected =
        fl::string("{\"boot\":\"") + kBootA + "\",\"id\":\"" + kJobA +
        "\",\"sha\":\"" + kShaA + "\",\"relay\":true}";
    FL_CHECK_EQ(fl::string(buf), expected);

    // relay_fallback = false and empty job/sha
    PollReport idle_rep;
    idle_rep.boot = kBootA;
    idle_rep.job_id = "";
    idle_rep.running_sha = "";
    idle_rep.relay_fallback = false;
    FL_REQUIRE(buildPollRequest(buf, sizeof(buf), idle_rep) > 0);
    FL_CHECK_EQ(fl::string(buf),
                fl::string("{\"boot\":\"") + kBootA + "\",\"id\":\"\",\"sha\":\"\",\"relay\":false}");

    // Exact capacity boundary: need n + 1 bytes
    FL_CHECK_EQ(buildPollRequest(buf, n, rep), 0u);

    // Reject invalid/null/empty boot, null fields, and JSON injection characters
    PollReport bad = rep;
    bad.job_id = "bad\"quote";
    FL_CHECK_EQ(buildPollRequest(buf, sizeof(buf), bad), 0u);
    bad = rep;
    bad.boot = "";
    FL_CHECK_EQ(buildPollRequest(buf, sizeof(buf), bad), 0u);
    bad = rep;
    bad.boot = nullptr;
    FL_CHECK_EQ(buildPollRequest(buf, sizeof(buf), bad), 0u);
    bad = rep;
    bad.job_id = nullptr;
    FL_CHECK_EQ(buildPollRequest(buf, sizeof(buf), bad), 0u);
    bad = rep;
    bad.running_sha = nullptr;
    FL_CHECK_EQ(buildPollRequest(buf, sizeof(buf), bad), 0u);

    // Claim request
    char claim_buf[96];
    FL_REQUIRE(buildClaimRequest(claim_buf, sizeof(claim_buf), kJobA) > 0);
    FL_CHECK_EQ(fl::string(claim_buf), fl::string("{\"code\":\"") + kJobA + "\"}");
    FL_CHECK_EQ(buildClaimRequest(claim_buf, sizeof(claim_buf), "not-32-hex"), 0u);
    FL_CHECK_EQ(buildClaimRequest(claim_buf, 10, kJobA), 0u);
}

FL_TEST_CASE("link protocol: parsePollResponse handles idle, LAN, relay, forward-compat, and rejects invalid payloads") {
    PollJob job;

    // Idle responses: empty object & unknown-fields-only object (including long keys & \uXXXX)
    FL_CHECK_TRUE(parsePollResponse("{}", 2, job));
    FL_CHECK_FALSE(job.has_job);
    FL_CHECK_FALSE(job.has_lan);

    const char* unknown_only =
        "{\"very_long_forward_compatible_broker_key_name\":\"hello \\u0041 \\\"world\\\" \\/\",\"arr\":[1,-2.5e+3,false]}";
    FL_CHECK_TRUE(parsePollResponse(unknown_only, fl::strlen(unknown_only), job));
    FL_CHECK_FALSE(job.has_job);

    // Active LAN job with extra unknown fields & boundary size 1 and 8MiB
    const fl::string lan_json =
        fl::string(" { \"very_long_extra_metadata_key_over_24_chars\": {\"nested\": [1, true, null, \"\\u00e9\"]}, \"id\": \"") +
        kJobA + "\", \"sha\": \"" + kShaA + "\", \"size\": 8388608, \"lan\": \"" +
        kLanOk + "\" } ";
    FL_CHECK_TRUE(parsePollResponse(lan_json.c_str(), lan_json.size(), job));
    FL_CHECK_TRUE(job.has_job);
    FL_CHECK_TRUE(job.has_lan);
    FL_CHECK_EQ(job.size, 8388608u);
    FL_CHECK_EQ(fl::string(job.id), fl::string(kJobA));
    FL_CHECK_EQ(fl::string(job.sha), fl::string(kShaA));
    FL_CHECK_EQ(fl::string(job.lan), fl::string(kLanOk));

    // Active relay-only job ("lan": null) with minimum size = 1
    const fl::string relay_json =
        fl::string("{\"id\":\"") + kJobB + "\",\"sha\":\"" + kShaB +
        "\",\"size\":1,\"lan\":null}";
    FL_CHECK_TRUE(parsePollResponse(relay_json.c_str(), relay_json.size(), job));
    FL_CHECK_TRUE(job.has_job);
    FL_CHECK_FALSE(job.has_lan);
    FL_CHECK_EQ(job.size, 1u);

    // Normalized ASCII \uXXXX escape in a single known key is accepted
    const fl::string escaped_single_id =
        fl::string("{\"\\u0069d\":\"") + kJobB + "\",\"sha\":\"" + kShaB +
        "\",\"size\":64,\"lan\":null}";
    FL_CHECK_TRUE(parsePollResponse(escaped_single_id.c_str(), escaped_single_id.size(), job));
    FL_CHECK_TRUE(job.has_job);
    FL_CHECK_EQ(fl::string(job.id), fl::string(kJobB));

    // Reject duplicate known keys (raw and via \uXXXX escaped spellings)
    const fl::string dup_id =
        fl::string("{\"id\":\"") + kJobA + "\",\"id\":\"" + kJobB +
        "\",\"sha\":\"" + kShaA + "\",\"size\":1024}";
    FL_CHECK_FALSE(parsePollResponse(dup_id.c_str(), dup_id.size(), job));

    const fl::string dup_id_escaped =
        fl::string("{\"id\":\"") + kJobA + "\",\"\\u0069d\":\"" + kJobB +
        "\",\"sha\":\"" + kShaA + "\",\"size\":1024}";
    FL_CHECK_FALSE(parsePollResponse(dup_id_escaped.c_str(), dup_id_escaped.size(), job));

    const fl::string dup_id_both_escaped =
        fl::string("{\"\\u0069d\":\"") + kJobA + "\",\"\\u0069\\u0064\":\"" + kJobB +
        "\",\"sha\":\"" + kShaA + "\",\"size\":1024}";
    FL_CHECK_FALSE(parsePollResponse(dup_id_both_escaped.c_str(), dup_id_both_escaped.size(), job));

    const fl::string dup_lan_escaped =
        fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA +
        "\",\"size\":1024,\"lan\":null,\"\\u006can\":null}";
    FL_CHECK_FALSE(parsePollResponse(dup_lan_escaped.c_str(), dup_lan_escaped.size(), job));

    const fl::string dup_lan =
        fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA +
        "\",\"size\":1024,\"lan\":\"http://8.8.8.8:8131/0123456789abcdef0123456789abcdef\",\"lan\":null}";
    FL_CHECK_FALSE(parsePollResponse(dup_lan.c_str(), dup_lan.size(), job));

    // Reject invalid LAN URL (public IP)
    const fl::string bad_lan =
        fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA +
        "\",\"size\":65536,\"lan\":\"http://8.8.8.8:8131/0123456789abcdef0123456789abcdef\"}";
    FL_CHECK_FALSE(parsePollResponse(bad_lan.c_str(), bad_lan.size(), job));

    // Reject missing required fields, bad hex, size edge cases (0, 8MiB+1, negative, float, exp, leading-zero, u32 overflow)
    const fl::string missing_sha = fl::string("{\"id\":\"") + kJobA + "\",\"size\":1024}";
    FL_CHECK_FALSE(parsePollResponse(missing_sha.c_str(), missing_sha.size(), job));

    const fl::string zero_sz = fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA + "\",\"size\":0}";
    FL_CHECK_FALSE(parsePollResponse(zero_sz.c_str(), zero_sz.size(), job));

    const fl::string over_max = fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA + "\",\"size\":8388609}";
    FL_CHECK_FALSE(parsePollResponse(over_max.c_str(), over_max.size(), job));

    const fl::string neg_sz = fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA + "\",\"size\":-1}";
    FL_CHECK_FALSE(parsePollResponse(neg_sz.c_str(), neg_sz.size(), job));

    const fl::string float_sz = fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA + "\",\"size\":12.5}";
    FL_CHECK_FALSE(parsePollResponse(float_sz.c_str(), float_sz.size(), job));

    const fl::string exp_sz = fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA + "\",\"size\":1e5}";
    FL_CHECK_FALSE(parsePollResponse(exp_sz.c_str(), exp_sz.size(), job));

    const fl::string lead_zero_sz = fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA + "\",\"size\":0100}";
    FL_CHECK_FALSE(parsePollResponse(lead_zero_sz.c_str(), lead_zero_sz.size(), job));

    const fl::string u32_ovf = fl::string("{\"id\":\"") + kJobA + "\",\"sha\":\"" + kShaA + "\",\"size\":99999999999}";
    FL_CHECK_FALSE(parsePollResponse(u32_ovf.c_str(), u32_ovf.size(), job));

    // Reject excessive nesting depth (> 8), trailing garbage, null/empty, truncated JSON
    const char* deep = "{\"a\":[[[[[[[[[1]]]]]]]]]}";
    FL_CHECK_FALSE(parsePollResponse(deep, fl::strlen(deep), job));
    FL_CHECK_FALSE(parsePollResponse("{} trailing", 11, job));
    FL_CHECK_FALSE(parsePollResponse("{\"id\":", 6, job));
    FL_CHECK_FALSE(parsePollResponse("", 0, job));
    FL_CHECK_FALSE(parsePollResponse(nullptr, 2, job));
}

FL_TEST_CASE("link protocol: LinkState handles LAN fast path, relay fast-poll window, new job reset, and post-reboot dedup") {
    LinkState st;
    st.setBootNonce(kBootA);

    PollJob lan_job;
    lan_job.has_job = true;
    lan_job.has_lan = true;
    lan_job.size = 123456;
    fl::strcpy(lan_job.id, kJobA);
    fl::strcpy(lan_job.sha, kShaA);
    fl::strcpy(lan_job.lan, kLanOk);

    // 1. First sight with allow_lan=true chooses LAN
    FL_CHECK_EQ(st.evaluateJob(lan_job, true), JobAction::APPLY_LAN);

    // 2. LAN download fails -> markLanFailed requests relay fallback
    st.markLanFailed(kJobA);
    PollReport rep = st.makePollReport();
    FL_CHECK_TRUE(rep.relay_fallback);
    FL_CHECK_EQ(fl::string(rep.job_id), fl::string(kJobA));
    FL_CHECK_EQ(fl::string(rep.running_sha), fl::string(""));

    // 3. Broker returns "{}" while waiting for fbuild to upload to /upload:
    //    fast-poll relayFallback MUST stay active through the upload window!
    for (fl::u8 i = 0; i < kMaxRelayIdlePolls - 1; ++i) {
        st.markIdle();
        FL_CHECK_TRUE(st.relayFallback());
    }

    // 4. While broker still returns LAN (if ever), ignore for same job
    FL_CHECK_EQ(st.evaluateJob(lan_job, true), JobAction::IGNORE);

    // 5. Once broker switches job to relay (has_lan=false), download via relay
    PollJob relay_job = lan_job;
    relay_job.has_lan = false;
    relay_job.lan[0] = '\0';
    FL_CHECK_EQ(st.evaluateJob(relay_job, true), JobAction::APPLY_RELAY);

    // 6. If broker stays idle past kMaxRelayIdlePolls (abandoned upload), reset to normal polling
    st.markIdle();
    FL_CHECK_FALSE(st.relayFallback());

    // 7. New job arriving while relayFallback is active for old job clears stale relayFallback
    st.markLanFailed(kJobA);
    FL_CHECK_TRUE(st.relayFallback());
    PollJob job_b_lan = lan_job;
    fl::strcpy(job_b_lan.id, kJobB);
    fl::strcpy(job_b_lan.sha, kShaB);
    FL_CHECK_EQ(st.evaluateJob(job_b_lan, true), JobAction::APPLY_LAN);
    FL_CHECK_FALSE(st.relayFallback());

    // 8. After reboot with applied job matching running SHA, ignore duplicate
    LinkState after_reboot;
    after_reboot.setBootNonce("bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb");
    after_reboot.setAppliedJob(kJobA, kShaA);
    FL_CHECK_EQ(after_reboot.evaluateJob(relay_job, true), JobAction::IGNORE);

    // 9. New job supersedes previous applied job
    PollJob next_job = relay_job;
    fl::strcpy(next_job.id, kJobB);
    fl::strcpy(next_job.sha, kShaB);
    FL_CHECK_EQ(after_reboot.evaluateJob(next_job, true), JobAction::APPLY_RELAY);

    // 10. Policy allow_lan=false triggers relay fallback without attempting LAN
    LinkState strict_tls;
    strict_tls.setBootNonce(kBootA);
    FL_CHECK_EQ(strict_tls.evaluateJob(lan_job, false), JobAction::IGNORE);
    FL_CHECK_TRUE(strict_tls.relayFallback());
}

FL_TEST_CASE("link stub: fl::net::Link safe no-op behavior and callbacks on host") {
    fl::net::Link link;
    FL_CHECK_FALSE(link.isConnected());
    FL_CHECK_FALSE(link.isClaimed());
    FL_CHECK_EQ(link.status(), Status::IDLE);

    bool cb_called = false;
    link.onProgress([&](size_t, size_t) { cb_called = true; });
    link.onError([&](const char*) { cb_called = true; });
    link.onStatus([&](Status) { cb_called = true; });
    link.onBeforeReboot([&]() { cb_called = true; });

    FL_CHECK_FALSE(link.begin());
    FL_CHECK_FALSE(link.beginWiFi("ssid", "pass"));
    link.poll();
    link.stop();

    FL_CHECK_FALSE(cb_called);
    FL_CHECK_FALSE(link.isConnected());
    FL_CHECK_FALSE(link.isClaimed());
    FL_CHECK_EQ(link.status(), Status::IDLE);
}

FL_TEST_CASE("link protocol: optional fleet_key and fleet_token in claim and poll responses") {
    constexpr const char* kFleetSha =
        "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";

    // Idle poll response carrying fleet_key stays idle while extracting fleet_key
    PollJob job;
    const char* idle_fk =
        "{\"fleet_key\":\"0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef\"}";
    FL_REQUIRE(parsePollResponse(idle_fk, fl::strlen(idle_fk), job));
    FL_CHECK_FALSE(job.has_job);
    FL_CHECK_TRUE(job.has_fleet_key);
    FL_CHECK_FALSE(job.has_fleet_token);
    FL_CHECK_EQ(fl::strcmp(job.fleet_key, kFleetSha), 0);

    // Claim response carrying raw fleet_token (hashed to SHA-256 on device)
    const char* claim_ft = "{\"fleet_token\":\"owner-pairing-secret-token\"}";
    FL_REQUIRE(parseClaimResponse(claim_ft, fl::strlen(claim_ft), job));
    FL_CHECK_FALSE(job.has_job);
    FL_CHECK_TRUE(job.has_fleet_token);
    FL_CHECK_EQ(fl::strcmp(job.fleet_token, "owner-pairing-secret-token"), 0);

    // Legacy empty claim response "{}" remains valid
    FL_REQUIRE(parseClaimResponse("{}", 2u, job));
    FL_CHECK_FALSE(job.has_job);
    FL_CHECK_FALSE(job.has_fleet_key);
    FL_CHECK_FALSE(job.has_fleet_token);

    // Malformed fleet_key (not 64 lowercase hex) is rejected
    const char* bad_fk = "{\"fleet_key\":\"not-valid-hex\"}";
    FL_CHECK_FALSE(parsePollResponse(bad_fk, fl::strlen(bad_fk), job));
}

FL_TEST_CASE("link protocol: adaptive OTA chunk sizing respects heap headroom") {
    // LAN path scales up to 64 KB (hardware 64 KB block erase) when >= 112 KB contiguous free.
    FL_CHECK_EQ(selectOtaChunkBytes(200000u, true), 65536u);
    FL_CHECK_EQ(selectOtaChunkBytes(65536u + kOtaHeapHeadroomBytes, true), 65536u);
    FL_CHECK_EQ(selectOtaChunkBytes(65535u + kOtaHeapHeadroomBytes, true), 32768u);
    FL_CHECK_EQ(selectOtaChunkBytes(32768u + kOtaHeapHeadroomBytes, true), 32768u);
    FL_CHECK_EQ(selectOtaChunkBytes(16384u + kOtaHeapHeadroomBytes, true), 16384u);
    FL_CHECK_EQ(selectOtaChunkBytes(8192u + kOtaHeapHeadroomBytes, true), 8192u);
    FL_CHECK_EQ(selectOtaChunkBytes(kOtaHeapHeadroomBytes, true), 4096u);
    FL_CHECK_EQ(selectOtaChunkBytes(0u, true), 4096u);

    // TLS relay path caps at 32 KB to preserve mbedTLS buffer headroom.
    FL_CHECK_EQ(selectOtaChunkBytes(200000u, false), 32768u);
    FL_CHECK_EQ(selectOtaChunkBytes(16384u + kOtaHeapHeadroomBytes, false), 16384u);
    FL_CHECK_EQ(selectOtaChunkBytes(1024u, false), 4096u);
}

FL_TEST_CASE("link protocol: UDP LAN wake packet validation") {
    // Broadcast wake matches any controller (with optional trailing newline/spaces).
    FL_CHECK_TRUE(isValidLanWakePacket("FLINK_WAKE", 10u, "bathroom-hallway"));
    FL_CHECK_TRUE(isValidLanWakePacket("FLINK_WAKE\n", 11u, "bathroom-hallway"));
    FL_CHECK_TRUE(isValidLanWakePacket("FLINK_WAKE\r\n", 12u, nullptr));

    // Targeted wake matches matching hostname (case-insensitive) and rejects mismatch.
    FL_CHECK_TRUE(isValidLanWakePacket("FLINK_WAKE bathroom-hallway\n", 28u, "bathroom-hallway"));
    FL_CHECK_TRUE(isValidLanWakePacket("FLINK_WAKE Bathroom-Hallway", 27u, "bathroom-hallway"));
    FL_CHECK_FALSE(isValidLanWakePacket("FLINK_WAKE kitchen-flowring\n", 28u, "bathroom-hallway"));

    // Unnamed controller accepts any valid targeted wake.
    FL_CHECK_TRUE(isValidLanWakePacket("FLINK_WAKE kitchen-flowring", 27u, ""));
    FL_CHECK_TRUE(isValidLanWakePacket("FLINK_WAKE kitchen-flowring", 27u, nullptr));

    // Reject malformed, empty, oversized, or control-character packets.
    FL_CHECK_FALSE(isValidLanWakePacket(nullptr, 10u, "bathroom-hallway"));
    FL_CHECK_FALSE(isValidLanWakePacket("", 0u, "bathroom-hallway"));
    FL_CHECK_FALSE(isValidLanWakePacket("FLINK_WAKE!", 11u, "bathroom-hallway"));
    FL_CHECK_FALSE(isValidLanWakePacket("FLINK_WAKE bad/host", 19u, "bathroom-hallway"));
    FL_CHECK_FALSE(isValidLanWakePacket("OTHER_MSG", 9u, "bathroom-hallway"));
    char huge[100];
    fl::memset(huge, 'A', sizeof(huge));
    fl::memcpy(huge, "FLINK_WAKE ", 11u);
    FL_CHECK_FALSE(isValidLanWakePacket(huge, sizeof(huge), nullptr));
}

FL_TEST_CASE("link protocol: RtcClockCarryover roundtrip, offset, and corruption rejection") {
    RtcClockCarryover rec;
    const fl::i64 epoch = 1798500000LL;
    FL_REQUIRE(encodeRtcClockCarryover(epoch, rec));
    FL_CHECK_EQ(rec.magic, kRtcClockCarryoverMagic);
    FL_CHECK_EQ(rec.epoch_sec, epoch);

    fl::i64 restored = 0;
    FL_REQUIRE(decodeRtcClockCarryover(rec, restored));
    FL_CHECK_EQ(restored, epoch + kRtcClockRebootOffsetSec);

    // Corrupted magic, epoch bitflip, or CRC32 mismatch must be rejected
    RtcClockCarryover bad_magic = rec;
    bad_magic.magic ^= 1u;
    FL_CHECK_FALSE(decodeRtcClockCarryover(bad_magic, restored));

    RtcClockCarryover bad_epoch = rec;
    bad_epoch.epoch_sec += 1;
    FL_CHECK_FALSE(decodeRtcClockCarryover(bad_epoch, restored));

    RtcClockCarryover bad_crc = rec;
    bad_crc.crc32 ^= 0x80000000u;
    FL_CHECK_FALSE(decodeRtcClockCarryover(bad_crc, restored));

    // Out-of-range epochs must fail encoding
    FL_CHECK_FALSE(encodeRtcClockCarryover(0, rec));
    FL_CHECK_FALSE(encodeRtcClockCarryover(kRtcClockMinEpoch - 1, rec));
    FL_CHECK_FALSE(encodeRtcClockCarryover(kRtcClockMaxEpoch + 1, rec));
    FL_CHECK_EQ(rec.magic, 0u);
}

FL_TEST_CASE("link protocol: parseLanPreparePacket validates target, size, auth, and signing input") {
    LanPrepareRequest req;

    // 1. Bare targeted prepare
    const char* p1 = "FLINK_PREPARE bathroom-hallway\n";
    FL_REQUIRE(parseLanPreparePacket(p1, fl::strlen(p1), "bathroom-hallway", req));
    FL_CHECK_EQ(fl::string(req.target), fl::string("bathroom-hallway"));
    FL_CHECK_FALSE(req.has_size_hint);
    FL_CHECK_FALSE(req.has_auth);

    // 2. Targeted prepare with size hint (case-insensitive hostname match)
    const char* p2 = "FLINK_PREPARE Bathroom-Hallway 1396528\r\n";
    FL_REQUIRE(parseLanPreparePacket(p2, fl::strlen(p2), "bathroom-hallway", req));
    FL_CHECK_TRUE(req.has_size_hint);
    FL_CHECK_EQ(req.size_hint, 1396528u);
    FL_CHECK_FALSE(req.has_auth);

    // 3. Signed prepare without size hint: FLINK_PREPARE <target> <ts> <hmac>
    const fl::string p3 = fl::string("FLINK_PREPARE bathroom-hallway 1798500123 ") + kShaA;
    FL_REQUIRE(parseLanPreparePacket(p3.c_str(), p3.size(), "bathroom-hallway", req));
    FL_CHECK_FALSE(req.has_size_hint);
    FL_CHECK_TRUE(req.has_auth);
    FL_CHECK_EQ(req.timestamp, 1798500123LL);
    FL_CHECK_EQ(fl::string(req.hmac_hex), fl::string(kShaA));

    char sign_buf[128];
    FL_REQUIRE(buildLanPrepareSigningInput(sign_buf, sizeof(sign_buf), req) > 0u);
    FL_CHECK_EQ(fl::string(sign_buf), fl::string("FLINK_PREPARE bathroom-hallway 1798500123"));

    // 4. Signed prepare with size hint: FLINK_PREPARE <target> <size> <ts> <hmac>
    const fl::string p4 = fl::string("FLINK_PREPARE bathroom-hallway 1400000 1798500456 ") + kShaB;
    FL_REQUIRE(parseLanPreparePacket(p4.c_str(), p4.size(), "bathroom-hallway", req));
    FL_CHECK_TRUE(req.has_size_hint);
    FL_CHECK_EQ(req.size_hint, 1400000u);
    FL_CHECK_TRUE(req.has_auth);
    FL_CHECK_EQ(req.timestamp, 1798500456LL);
    FL_CHECK_EQ(fl::string(req.hmac_hex), fl::string(kShaB));
    FL_REQUIRE(buildLanPrepareSigningInput(sign_buf, sizeof(sign_buf), req) > 0u);
    FL_CHECK_EQ(fl::string(sign_buf), fl::string("FLINK_PREPARE bathroom-hallway 1400000 1798500456"));

    // 5. Reject wildcard, mismatched hostname, empty expected hostname, oversized/zero size,
    //    consecutive spaces, >4 tokens, uppercase HMAC, out-of-range timestamps, bad prefix
    FL_CHECK_FALSE(parseLanPreparePacket("FLINK_PREPARE", 13u, "bathroom-hallway", req));
    FL_CHECK_FALSE(parseLanPreparePacket(p1, fl::strlen(p1), "kitchen-flowring", req));
    FL_CHECK_FALSE(parseLanPreparePacket(p1, fl::strlen(p1), "", req));
    FL_CHECK_FALSE(parseLanPreparePacket(p1, fl::strlen(p1), nullptr, req));
    FL_CHECK_FALSE(parseLanPreparePacket("FLINK_PREPARE bathroom-hallway 0", 32u, "bathroom-hallway", req));
    const fl::string p4_zero = fl::string("FLINK_PREPARE bathroom-hallway 0 1798500456 ") + kShaB;
    FL_CHECK_FALSE(parseLanPreparePacket(p4_zero.c_str(), p4_zero.size(), "bathroom-hallway", req));
    FL_CHECK_FALSE(parseLanPreparePacket("FLINK_PREPARE  bathroom-hallway", 31u, "bathroom-hallway", req));
    const fl::string p5 = fl::string("FLINK_PREPARE bathroom-hallway 1400000 1798500456 ") + kShaB + " extra";
    FL_CHECK_FALSE(parseLanPreparePacket(p5.c_str(), p5.size(), "bathroom-hallway", req));
    const fl::string p_upper = "FLINK_PREPARE bathroom-hallway 1798500123 AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA";
    FL_CHECK_FALSE(parseLanPreparePacket(p_upper.c_str(), p_upper.size(), "bathroom-hallway", req));
    const fl::string p_old_ts = fl::string("FLINK_PREPARE bathroom-hallway 1000 ") + kShaA;
    FL_CHECK_FALSE(parseLanPreparePacket(p_old_ts.c_str(), p_old_ts.size(), "bathroom-hallway", req));
    FL_CHECK_FALSE(parseLanPreparePacket("FLINK_PREPARE bathroom-hallway 99999999", 39u, "bathroom-hallway", req));
    FL_CHECK_FALSE(parseLanPreparePacket("FLINK_PREPARE bathroom-hallway 1798500123 not-hex", 49u, "bathroom-hallway", req));
    FL_CHECK_FALSE(parseLanPreparePacket("FLINK_WAKE bathroom-hallway", 27u, "bathroom-hallway", req));

    // buildLanPrepareSigningInput rejects unauthenticated request and undersized buffers
    FL_REQUIRE(parseLanPreparePacket(p1, fl::strlen(p1), "bathroom-hallway", req));
    FL_CHECK_EQ(buildLanPrepareSigningInput(sign_buf, sizeof(sign_buf), req), 0u);
    FL_REQUIRE(parseLanPreparePacket(p4.c_str(), p4.size(), "bathroom-hallway", req));
    char tiny_buf[16];
    FL_CHECK_EQ(buildLanPrepareSigningInput(tiny_buf, sizeof(tiny_buf), req), 0u);

    // 6. Constant-time comparison
    FL_CHECK_TRUE(constantTimeEqual(kShaA, kShaA, kSha256HexLen));
    FL_CHECK_FALSE(constantTimeEqual(kShaA, kShaB, kSha256HexLen));
    FL_CHECK_FALSE(constantTimeEqual(nullptr, kShaA, kSha256HexLen));
}

}  // FL_TEST_FILE
