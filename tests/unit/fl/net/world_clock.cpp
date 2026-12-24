// Host-side unit tests for fl::net::WorldClock, its allocation-free
// geolocation protocol/NVS validator, and the production SntpCooldownLock (#5721).

#include "fl/net/sntp_cooldown.h"
#include "fl/net/world_clock.h"
#include "fl/net/world_clock/protocol.h"
#include "fl/math/math.h"
#include "fl/stl/cstring.h"
#include "fl/stl/string.h"
#include "test.h"

using namespace fl;
using namespace fl::net::world_clock;

FL_TEST_CASE("world_clock protocol: parseGeoResponse handles ipwho.is, geojs.io, ip-api, custom posix_tz, and edge cases") {
    // 1. ipwho.is real response (nested timezone.offset, numeric lat/lon)
    {
        const char* body =
            "{\"success\":true,\"latitude\":37.3393854,\"longitude\":-121.894959,"
            "\"timezone\":{\"id\":\"America/Los_Angeles\",\"abbr\":\"PST\","
            "\"is_dst\":false,\"offset\":-28800,\"utc\":\"-08:00\"}}";
        GeoPayload out;
        FL_REQUIRE(parseGeoResponse(body, fl::strlen(body), out));
        FL_CHECK_CLOSE(out.mLocation.mLatitude, 37.3393854f, 0.0001f);
        FL_CHECK_CLOSE(out.mLocation.mLongitude, -121.894959f, 0.0001f);
        FL_CHECK(out.mLocation.isValid());
        FL_CHECK(out.mHasUtcOffset);
        FL_CHECK_EQ(out.mUtcOffsetSec, -28800);
    }

    // 2. ipwho.is explicit error -> rejected
    {
        const char* body = "{\"success\":false,\"message\":\"reserved range\"}";
        GeoPayload out;
        FL_CHECK_FALSE(parseGeoResponse(body, fl::strlen(body), out));
    }

    // 3. geojs.io real response (string-quoted lat/lon)
    {
        const char* body =
            "{\"accuracy\":200,\"city\":\"San Jose\","
            "\"latitude\":\"37.3388\",\"longitude\":\"-121.8916\","
            "\"timezone\":\"America/Los_Angeles\"}";
        GeoPayload out;
        FL_REQUIRE(parseGeoResponse(body, fl::strlen(body), out));
        FL_CHECK_CLOSE(out.mLocation.mLatitude, 37.3388f, 0.0001f);
        FL_CHECK_CLOSE(out.mLocation.mLongitude, -121.8916f, 0.0001f);
    }

    // 4. ip-api.com real response (short keys lat/lon + status:"success")
    {
        const char* body =
            "{\"status\":\"success\",\"lat\":37.3382,\"lon\":-121.8863,"
            "\"timezone\":\"America/Los_Angeles\",\"offset\":-28800}";
        GeoPayload out;
        FL_REQUIRE(parseGeoResponse(body, fl::strlen(body), out));
        FL_CHECK_CLOSE(out.mLocation.mLatitude, 37.3382f, 0.0001f);
        FL_CHECK_CLOSE(out.mLocation.mLongitude, -121.8863f, 0.0001f);
        FL_CHECK(out.mHasUtcOffset);
        FL_CHECK_EQ(out.mUtcOffsetSec, -28800);
    }

    // 5. ip-api.com failure -> rejected
    {
        const char* body = "{\"status\":\"fail\",\"message\":\"private range\"}";
        GeoPayload out;
        FL_CHECK_FALSE(parseGeoResponse(body, fl::strlen(body), out));
    }

    // 6. Custom self-hosted JSON with explicit posix_tz + utc_offset
    {
        const char* body =
            "{\"lat\":51.5074,\"lon\":-0.1278,\"utc_offset\":0,"
            "\"posix_tz\":\"GMT0BST,M3.5.0/1,M10.5.0\"}";
        GeoPayload out;
        FL_REQUIRE(parseGeoResponse(body, fl::strlen(body), out));
        FL_CHECK_CLOSE(out.mLocation.mLatitude, 51.5074f, 0.0001f);
        FL_CHECK_CLOSE(out.mLocation.mLongitude, -0.1278f, 0.0001f);
        FL_CHECK(out.mHasUtcOffset);
        FL_CHECK_EQ(out.mUtcOffsetSec, 0);
        FL_CHECK_EQ(fl::string(out.mPosixTz),
                    fl::string("GMT0BST,M3.5.0/1,M10.5.0"));
    }

    // 7. Nested-object key collisions do NOT shadow top-level fields
    {
        const char* body =
            "{\"connection\":{\"status\":\"fail\",\"offset\":0,\"latitude\":0},"
            "\"latitude\":37.3382,\"longitude\":-121.8863,"
            "\"timezone\":{\"offset\":-28800}}";
        GeoPayload out;
        FL_REQUIRE(parseGeoResponse(body, fl::strlen(body), out));
        FL_CHECK_CLOSE(out.mLocation.mLatitude, 37.3382f, 0.0001f);
        FL_CHECK_EQ(out.mUtcOffsetSec, -28800);
    }

    // 8. Scientific notation coordinates near equator/prime meridian + escaped quotes in strings
    {
        const char* body =
            "{\"note\":\"say \\\"hi\\\"\",\"lat\":5e-4,\"lon\":-1.25E-3}";
        GeoPayload out;
        FL_REQUIRE(parseGeoResponse(body, fl::strlen(body), out));
        FL_CHECK_CLOSE(out.mLocation.mLatitude, 0.0005f, 0.00001f);
        FL_CHECK_CLOSE(out.mLocation.mLongitude, -0.00125f, 0.00001f);
    }

    // 9. Truncated JSON, invalid coordinates, control-escape TZ, bad bool -> rejected
    {
        GeoPayload out;
        FL_CHECK_FALSE(parseGeoResponse(nullptr, 0, out));
        FL_CHECK_FALSE(parseGeoResponse("", 0, out));
        const char* truncated = "{\"latitude\":37.3382,\"longitude\":-121.8863";
        FL_CHECK_FALSE(parseGeoResponse(truncated, fl::strlen(truncated), out));
        const char* bad_lat = "{\"latitude\":95.0,\"longitude\":-121.0}";
        FL_CHECK_FALSE(parseGeoResponse(bad_lat, fl::strlen(bad_lat), out));
        const char* bad_lon = "{\"latitude\":37.0,\"longitude\":-190.0}";
        FL_CHECK_FALSE(parseGeoResponse(bad_lon, fl::strlen(bad_lon), out));
        const char* missing_lon = "{\"latitude\":37.0}";
        FL_CHECK_FALSE(parseGeoResponse(missing_lon, fl::strlen(missing_lon), out));
        const char* bogus = "<html>502 Bad Gateway</html>";
        FL_CHECK_FALSE(parseGeoResponse(bogus, fl::strlen(bogus), out));

        // Control escape in posix_tz is ignored rather than emitting malformed TZ
        const char* bad_tz =
            "{\"lat\":37.3,\"lon\":-121.8,\"posix_tz\":\"UTC\\nBAD\"}";
        FL_REQUIRE(parseGeoResponse(bad_tz, fl::strlen(bad_tz), out));
        FL_CHECK_EQ(out.mPosixTz[0], '\0');

        // Malformed JSON syntax (missing comma, trailing comma, mismatched
        // containers, invalid tokens) must be rejected before accepting coords.
        const char* missing_comma = "{\"lat\":37 \"lon\":-121}";
        FL_CHECK_FALSE(parseGeoResponse(missing_comma, fl::strlen(missing_comma), out));
        const char* trailing_comma = "{\"lat\":37,\"lon\":-121,}";
        FL_CHECK_FALSE(parseGeoResponse(trailing_comma, fl::strlen(trailing_comma), out));
        const char* mismatched = "{\"lat\":37,\"lon\":-121,\"arr\":[1,2}}";
        FL_CHECK_FALSE(parseGeoResponse(mismatched, fl::strlen(mismatched), out));
        const char* bad_token = "{\"lat\":37,\"lon\":-121,\"x\":bogus}";
        FL_CHECK_FALSE(parseGeoResponse(bad_token, fl::strlen(bad_token), out));

        // Quoted numeric values must consume the entire string (modulo whitespace).
        const char* quoted_junk_lat = "{\"lat\":\"37 junk\",\"lon\":0}";
        FL_CHECK_FALSE(parseGeoResponse(quoted_junk_lat, fl::strlen(quoted_junk_lat), out));
        const char* quoted_junk_off =
            "{\"lat\":37.33,\"lon\":-121.89,\"offset\":\"3600 junk\"}";
        FL_REQUIRE(parseGeoResponse(quoted_junk_off, fl::strlen(quoted_junk_off), out));
        FL_CHECK_FALSE(out.mHasUtcOffset);
        const char* quoted_ws_ok =
            "{\"latitude\":\" 37.5 \",\"longitude\":\" -121.25 \"}";
        FL_REQUIRE(parseGeoResponse(quoted_ws_ok, fl::strlen(quoted_ws_ok), out));
        FL_CHECK_CLOSE(out.mLocation.mLatitude, 37.5f, 0.001f);
        FL_CHECK_CLOSE(out.mLocation.mLongitude, -121.25f, 0.001f);
    }
}

FL_TEST_CASE("world_clock protocol: microdegree encoding, FNV-1a SSID hash, POSIX TZ, and NVS cache precedence") {
    // Microdegree round-trip precision (within float 24-bit ULP <= 10 microdegrees)
    const i32 lat_e6 = encodeMicroDegrees(37.338215f);
    const i32 lon_e6 = encodeMicroDegrees(-121.886312f);
    FL_CHECK(fl::abs(lat_e6 - 37338215) <= 10);
    FL_CHECK(fl::abs(lon_e6 - (-121886312)) <= 10);
    FL_CHECK_CLOSE(decodeMicroDegrees(lat_e6), 37.338215f, 0.00001f);
    FL_CHECK_CLOSE(decodeMicroDegrees(lon_e6), -121.886312f, 0.00001f);

    // Out-of-range finite values clamp to +-180 deg; NaN/Inf return 0
    FL_CHECK_EQ(encodeMicroDegrees(250.0f), 180000000);
    FL_CHECK_EQ(encodeMicroDegrees(-250.0f), -180000000);
    const float nan_val = 0.0f / 0.0f;
    const float inf_val = 1.0f / 0.0f;
    FL_CHECK_EQ(encodeMicroDegrees(nan_val), 0);
    FL_CHECK_EQ(encodeMicroDegrees(inf_val), 0);
    FL_CHECK_EQ(encodeMicroDegrees(-inf_val), 0);

    // SSID hash determinism & distinction
    const u32 h_home = hashSsidFnv1a("Zackees.NET");
    const u32 h_work = hashSsidFnv1a("OtherWifi");
    FL_CHECK(h_home != 0u);
    FL_CHECK(h_home != h_work);
    FL_CHECK_EQ(hashSsidFnv1a(nullptr), 0u);
    FL_CHECK_EQ(hashSsidFnv1a(""), 0u);

    // Build POSIX TZ from fixed UTC offset (sign is inverted in POSIX TZ!)
    char tz_buf[32];
    FL_REQUIRE(formatFixedOffsetPosixTz(-28800, tz_buf, sizeof(tz_buf)));
    FL_CHECK_EQ(fl::string(tz_buf), fl::string("UTC+8"));
    FL_REQUIRE(formatFixedOffsetPosixTz(19800, tz_buf, sizeof(tz_buf)));
    FL_CHECK_EQ(fl::string(tz_buf), fl::string("UTC-5:30"));
    FL_REQUIRE(formatFixedOffsetPosixTz(0, tz_buf, sizeof(tz_buf)));
    FL_CHECK_EQ(fl::string(tz_buf), fl::string("UTC0"));
    FL_REQUIRE(formatFixedOffsetPosixTz(30, tz_buf, sizeof(tz_buf)));
    FL_CHECK_EQ(fl::string(tz_buf), fl::string("UTC-0:00:30"));
    FL_REQUIRE(formatFixedOffsetPosixTz(-3665, tz_buf, sizeof(tz_buf)));
    FL_CHECK_EQ(fl::string(tz_buf), fl::string("UTC+1:01:05"));

    // Small buffer cleanly NUL-terminates and fails
    char tiny[3] = {'X', 'Y', 'Z'};
    FL_CHECK_FALSE(formatFixedOffsetPosixTz(-28800, tiny, sizeof(tiny)));
    FL_CHECK_EQ(tiny[0], '\0');
    FL_CHECK_FALSE(formatFixedOffsetPosixTz(99999, tz_buf, sizeof(tz_buf)));

    // Cache validation & precedence: MANUAL > PROVISIONED > IP_GEO
    NvsRecord rec;
    rec.mVersion = kNvsRecordVersion;
    rec.mLatE6 = lat_e6;
    rec.mLonE6 = lon_e6;
    rec.mUtcOffsetSec = -28800;
    rec.mSource = Source::IP_GEO;
    rec.mTimestampUtc = 1798000000LL;
    rec.mSsidHash = h_home;
    FL_CHECK(isValidNvsRecord(rec));

    // Fresh IP_GEO on same SSID -> no refresh needed
    FL_CHECK_FALSE(shouldRefreshGeoCache(rec, 1798003600LL, h_home, 86400u));
    // TTL == 0 disables time-based refresh on same SSID
    FL_CHECK_FALSE(shouldRefreshGeoCache(rec, 1898000000LL, h_home, 0u));
    // Stale IP_GEO past TTL -> refresh needed
    FL_CHECK(shouldRefreshGeoCache(rec, 1798100000LL, h_home, 86400u));
    // Clock skew (now_utc < cached timestamp) or unsynced clock -> refresh needed
    FL_CHECK(shouldRefreshGeoCache(rec, 1797000000LL, h_home, 86400u));
    FL_CHECK(shouldRefreshGeoCache(rec, 1000LL, h_home, 86400u));
    // Moved to a different Wi-Fi SSID -> refresh needed even within TTL!
    FL_CHECK(shouldRefreshGeoCache(rec, 1798003600LL, h_work, 86400u));

    // PROVISIONED and MANUAL records are NEVER overwritten by automatic IP_GEO
    rec.mSource = Source::PROVISIONED;
    FL_CHECK_FALSE(shouldRefreshGeoCache(rec, 1799000000LL, h_work, 86400u));
    rec.mSource = Source::MANUAL;
    FL_CHECK_FALSE(shouldRefreshGeoCache(rec, 1799000000LL, h_work, 86400u));

    // Invalid version -> rejected and triggers refresh
    rec.mVersion = 99;
    FL_CHECK_FALSE(isValidNvsRecord(rec));
    FL_CHECK(shouldRefreshGeoCache(rec, 1798003600LL, h_home, 86400u));
}

FL_TEST_CASE("world_clock: production SntpCooldownLock prevents concurrent SNTP thrashing and wraps u32 safely") {
    fl::net::SntpCooldownLock gate;
    // First start succeeds at t = 1000 ms
    FL_CHECK(gate.tryAcquire(1000u, 30000u));
    // Concurrent caller while busy -> blocked
    FL_CHECK_FALSE(gate.tryAcquire(1001u, 30000u));
    gate.release(1050u, true);
    // Second caller within 30s cooldown -> skipped
    FL_CHECK_FALSE(gate.tryAcquire(15000u, 30000u));
    // After cooldown expires -> retry permitted
    FL_CHECK(gate.tryAcquire(32000u, 30000u));
    gate.release(0xFFFFFFF0u, true);

    // 32-bit wraparound safety: 0x00000010u - 0xFFFFFFF0u == 32 ms (< 30000 ms)
    FL_CHECK_FALSE(gate.tryAcquire(0x00000010u, 30000u));
    // After 30000 ms across wrap boundary -> permitted
    FL_CHECK(gate.tryAcquire(0x00007530u, 30000u));
    gate.release(0x00007530u, true);

    // Post-acquisition clock sampling prevents a stale earlier timestamp from
    // underflowing (now_ms - last_ms) and bypassing cooldown.
    u32 live_clock = 0x00007535u;  // 5 ms after last start
    FL_CHECK_FALSE(gate.tryAcquireWithClock(
        [&]() FL_NO_EXCEPT { return live_clock; }, 30000u));
    live_clock = 0x0000EA60u;  // 30000 ms after last start
    FL_CHECK(gate.tryAcquireWithClock(
        [&]() FL_NO_EXCEPT { return live_clock; }, 30000u));
    gate.release(live_clock, false);
}

FL_TEST_CASE("fl::net::WorldClock: host wrapper and manual location work cleanly") {
    fl::net::WorldClock wc;
    FL_CHECK_EQ(wc.status(), Status::IDLE);
    FL_CHECK_FALSE(wc.hasLocation());
    // Host/unsupported NullWorldClock rejects begin()/beginWiFi() cleanly.
    FL_CHECK_FALSE(wc.begin());
    FL_CHECK_FALSE(wc.beginWiFi("ssid", "pass"));

    // Manual location override succeeds even without a network backend
    FL_CHECK(wc.setLocation(GeoLocation(37.3382f, -121.8863f),
                            "PST8PDT,M3.2.0,M11.1.0", -28800, false));
    FL_CHECK(wc.hasLocation());
    const Snapshot snap = wc.snapshot();
    FL_CHECK(snap.mLocationValid);
    FL_CHECK_EQ(snap.mLocationSource, Source::MANUAL);
    FL_CHECK_CLOSE(snap.mLocation.mLatitude, 37.3382f, 0.0001f);
    FL_CHECK_EQ(snap.mUtcOffsetSec, -28800);
    FL_CHECK_EQ(fl::string(snap.mPosixTz), fl::string("PST8PDT,M3.2.0,M11.1.0"));

    // Invalid location or out-of-range offset rejected without clobbering existing state
    FL_CHECK_FALSE(wc.setLocation(GeoLocation(95.0f, 0.0f)));
    FL_CHECK_FALSE(wc.setLocation(GeoLocation(37.0f, -121.0f), nullptr, 99999));
    FL_CHECK(wc.hasLocation());

    wc.poll();
    wc.stop();
}
