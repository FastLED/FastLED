#pragma once

/// @file fl/net/world_clock/protocol.h
/// @brief Allocation-free IP geolocation JSON parser and NVS cache schema/precedence
///        helpers (host unit-tested).

#include "fl/net/world_clock/world_clock.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"
#include "fl/time/solar.h"

namespace fl {
namespace net {
namespace world_clock {

constexpr u8 kNvsRecordVersion = 1u;
constexpr i32 kMinUtcOffsetSec = -43200;
constexpr i32 kMaxUtcOffsetSec = 50400;

/// Parsed fields from an IP geolocation JSON response.
struct GeoPayload {
    fl::GeoLocation mLocation;
    i32 mUtcOffsetSec = 0;
    bool mHasUtcOffset = false;
    char mPosixTz[64] = {};
};

/// Persistent NVS cache record stored under namespace "fl_time".
/// Coordinates are stored as signed integer microdegrees (1e-6 deg ~= 0.11 m)
/// so host provisioning tools (`nvs_partition_gen` / `fbuild`) never depend on
/// platform float binary layout.
struct NvsRecord {
    u8 mVersion = 0u;
    i32 mLatE6 = 0;
    i32 mLonE6 = 0;
    i32 mUtcOffsetSec = 0;
    char mPosixTz[64] = {};
    Source mSource = Source::NONE;
    i64 mTimestampUtc = 0;
    u32 mSsidHash = 0u;
};

/// Parse a geolocation JSON object without heap allocation.
/// Supports ipwho.is, get.geojs.io (string-quoted coordinates), ip-api.com,
/// and custom self-hosted endpoints with top-level lat/latitude, lon/longitude,
/// offset/utc_offset (or ipwho.is's timezone.offset), and optional posix_tz/tz.
bool parseGeoResponse(const char* body, size_t len, GeoPayload& out) FL_NO_EXCEPT;

/// Encode decimal degrees into signed microdegrees.
/// Finite values are clamped to [-180, +180]; NaN/Inf return 0.
i32 encodeMicroDegrees(float deg) FL_NO_EXCEPT;

/// Decode signed microdegrees back into decimal degrees.
float decodeMicroDegrees(i32 micro_deg) FL_NO_EXCEPT;

/// Compute deterministic 32-bit FNV-1a hash of a Wi-Fi SSID (0 for null/empty).
u32 hashSsidFnv1a(const char* ssid) FL_NO_EXCEPT;

/// Format a fixed-offset POSIX TZ string (e.g. -28800 -> "UTC+8", +19800 -> "UTC-5:30").
/// Note: POSIX TZ sign convention is inverted relative to ISO UTC offsets.
bool formatFixedOffsetPosixTz(i32 utc_offset_sec, char* out, size_t cap) FL_NO_EXCEPT;

/// Validate an NVS record's schema version, coordinate range, offset, and source.
bool isValidNvsRecord(const NvsRecord& rec) FL_NO_EXCEPT;

/// Decide whether automatic IP geolocation should run given the cached NVS record.
/// Precedence: MANUAL and PROVISIONED records are never overwritten by automatic IP_GEO.
/// Note: when refresh_ttl_sec > 0 and now_utc < kMinValidUtcEpoch (e.g. sync_time=false),
/// returns true unless refresh_ttl_sec == 0.
bool shouldRefreshGeoCache(const NvsRecord& cached, i64 now_utc,
                           u32 current_ssid_hash,
                           u32 refresh_ttl_sec) FL_NO_EXCEPT;

}  // namespace world_clock
}  // namespace net
}  // namespace fl
