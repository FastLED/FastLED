#pragma once

/// @file fl/net/link/protocol.h
/// @brief Allocation-free, printf-free FastLED Link wire protocol & state helpers.
///
/// Pure C++ logic shared between the ESP32 backend and host unit tests so the
/// protocol framing, JSON parsing, LAN URL security checks, and relay-fallback
/// state machine are thoroughly tested without hardware or cJSON/sprintf bloat.

#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace link {

/// Fixed protocol sizes defined by FastLED Link (fastled.dev).
static constexpr size_t kKeyHexLen = 32;
static constexpr size_t kJobIdHexLen = 32;
static constexpr size_t kBootNonceHexLen = 32;
static constexpr size_t kSha256HexLen = 64;
static constexpr size_t kMaxFleetTokenLen = 128;
static constexpr size_t kMaxLanUrlLen = 96;
static constexpr u16 kLanPort = 8131;
static constexpr u16 kLanWakePort = 8132;
static constexpr size_t kMinOtaChunkBytes = 4096;
static constexpr size_t kMaxOtaChunkBytes = 65536;
static constexpr size_t kMaxRelayOtaChunkBytes = 32768;
static constexpr size_t kOtaHeapHeadroomBytes = 49152;
static constexpr u32 kMaxFirmwareSize = 8u * 1024u * 1024u;
/// Max consecutive idle "{}" polls to keep fast-polling while fbuild uploads to relay.
static constexpr u8 kMaxRelayIdlePolls = 20;

/// Soft-reboot RTC wall-clock carry-over constants (FastLED#5900).
static constexpr u32 kRtcClockCarryoverMagic = 0x464C434Bu;  // "FLCK"
static constexpr i64 kRtcClockMinEpoch = 1700000000LL;       // 2023-11-14 UTC
static constexpr i64 kRtcClockMaxEpoch = 4102444800LL;       // 2100-01-01 UTC
static constexpr i64 kRtcClockRebootOffsetSec = 2LL;
/// Max clock skew allowed for signed FLINK_PREPARE timestamps.
static constexpr i64 kLanPrepareMaxSkewSec = 120LL;
/// Max hostname length accepted in FLINK_WAKE / FLINK_PREPARE UDP nudges.
static constexpr size_t kMaxLanTargetLen = 48;

/// @brief Compact RTC_NOINIT_ATTR record carrying wall-clock epoch across ESP_RST_SW.
struct RtcClockCarryover {
    u32 magic = 0;
    i64 epoch_sec = 0;
    u32 crc32 = 0;
};

/// @brief Parsed UDP FLINK_PREPARE pre-erase nudge (FastLED#5901).
struct LanPrepareRequest {
    char target[kMaxLanTargetLen + 1] = {};
    u32 size_hint = 0;
    i64 timestamp = 0;
    char hmac_hex[kSha256HexLen + 1] = {};
    bool has_size_hint = false;
    bool has_auth = false;
};

/// @brief Report payload sent by the controller in POST /api/link/poll.
struct PollReport {
    const char* boot = "";
    const char* job_id = "";
    const char* running_sha = "";
    bool relay_fallback = false;
};

/// @brief Parsed job (and optional fleet key/token) returned by POST /api/link/poll or /claim.
struct PollJob {
    bool has_job = false;
    bool has_lan = false;
    bool has_fleet_key = false;
    bool has_fleet_token = false;
    u32 size = 0;
    char id[kJobIdHexLen + 1] = {};
    char sha[kSha256HexLen + 1] = {};
    char lan[kMaxLanUrlLen + 1] = {};
    char fleet_key[kSha256HexLen + 1] = {};
    char fleet_token[kMaxFleetTokenLen + 1] = {};
};

/// @brief Encode bytes to lowercase hexadecimal + NUL terminator.
/// @return Number of hex chars written (2 * bytes.size()), or 0 if out_cap is too small.
size_t bytesToHex(fl::span<const u8> bytes, char* out, size_t out_cap) FL_NO_EXCEPT;

/// @brief True if s is non-null, has exact_len characters, and all are [0-9a-f].
bool isLowerHex(const char* s, size_t exact_len) FL_NO_EXCEPT;

/// @brief True if s is non-null, length 1..48, and all chars are [A-Za-z0-9_-].
bool isValidToken(const char* s, size_t max_len = 48) FL_NO_EXCEPT;

/// @brief Strict security check for a FastLED Link LAN download URL.
///
/// Enforces:
/// - "http://" prefix (plaintext LAN only, no credentials/userinfo)
/// - Literal RFC 1918 private IPv4 address (10/8, 172.16/12, 192.168/16)
/// - Exact TCP port 8131
/// - Path "/" + exactly 32 [A-Za-z0-9_-] characters, no query or fragment
bool isValidLanUrl(const char* url) FL_NO_EXCEPT;

/// @brief True if base_url is safe for the FastLED Link broker.
///
/// Requires "https://" unless allow_insecure_http is true (which also permits
/// "http://"), requires a trailing '/', and forbids whitespace, control chars,
/// userinfo ('@'), query ('?'), and fragment ('#').
bool isValidBaseUrl(const char* base_url, bool allow_insecure_http) FL_NO_EXCEPT;

/// @brief Select the largest power-of-two OTA write buffer (4 KB..64 KB on LAN,
///        4 KB..32 KB on TLS relay) that preserves at least kOtaHeapHeadroomBytes
///        of contiguous free heap. Larger chunks (especially 64 KB) enable
///        hardware 64 KB SPI flash block erases and cut LED frame-gate overhead.
size_t selectOtaChunkBytes(size_t largest_free_block, bool use_lan) FL_NO_EXCEPT;

/// @brief Validate an incoming UDP LAN wake nudge ("FLINK_WAKE" or
///        "FLINK_WAKE <target>"). If expected_hostname is non-empty and the
///        packet specifies a target, the target must match case-insensitively.
bool isValidLanWakePacket(const char* data, size_t len,
                          const char* expected_hostname = nullptr) FL_NO_EXCEPT;

/// @brief Encode a wall-clock UNIX epoch into an integrity-checked RTC carry-over
///        record for soft-reboot restoration (FastLED#5900).
bool encodeRtcClockCarryover(i64 epoch_sec, RtcClockCarryover& out) FL_NO_EXCEPT;

/// @brief Validate an RTC carry-over record and compute the restored epoch
///        (including kRtcClockRebootOffsetSec). Returns false on bad magic,
///        corrupt CRC32, or out-of-range epoch.
bool decodeRtcClockCarryover(const RtcClockCarryover& in,
                             i64& out_epoch_sec) FL_NO_EXCEPT;

/// @brief Parse a UDP FLINK_PREPARE packet targeting a specific hostname:
///        - "FLINK_PREPARE <target>"
///        - "FLINK_PREPARE <target> <size_bytes>"
///        - "FLINK_PREPARE <target> <ts> <hmac_hex>"
///        - "FLINK_PREPARE <target> <size_bytes> <ts> <hmac_hex>"
///        Rejects empty/null expected_hostname (never wildcard-pre-erase) and
///        requires case-insensitive hostname match.
bool parseLanPreparePacket(const char* data, size_t len,
                           const char* expected_hostname,
                           LanPrepareRequest& out) FL_NO_EXCEPT;

/// @brief Format the canonical HMAC-SHA256 signing input for a LanPrepareRequest.
/// @return Bytes written (excluding NUL), or 0 on invalid input or overflow.
size_t buildLanPrepareSigningInput(char* out, size_t out_cap,
                                   const LanPrepareRequest& req) FL_NO_EXCEPT;

/// @brief Constant-time equality comparison for fixed-length hex digests/MACs.
bool constantTimeEqual(const char* a, const char* b, size_t len) FL_NO_EXCEPT;

/// @brief Format POST /api/link/poll JSON body without printf/heap.
/// @return Bytes written (excluding NUL), or 0 on invalid input or buffer overflow.
size_t buildPollRequest(char* out, size_t out_cap, const PollReport& report) FL_NO_EXCEPT;

/// @brief Format POST /api/link/claim JSON body without printf/heap.
/// @return Bytes written (excluding NUL), or 0 if invite_code is not 32-char hex or overflow.
size_t buildClaimRequest(char* out, size_t out_cap, const char* invite_code) FL_NO_EXCEPT;

/// @brief Parse POST /api/link/poll JSON response without cJSON/heap.
///
/// - Idle response "{}" (or metadata-only such as {"fleet_key":"..."}) sets
///   out.has_job = false and returns true.
/// - Active job response validates id (32 hex), sha (64 hex), size (1..8MiB),
///   and optional lan (null or valid private-IPv4:8131 URL).
/// - Optional fleet_key (64-char lowercase hex SHA-256) or fleet_token
///   (non-empty string, hashed on device) is extracted when present.
/// - Rejects duplicate known keys, malformed JSON, or invalid fields.
bool parsePollResponse(const char* json, size_t len, PollJob& out) FL_NO_EXCEPT;

/// @brief Parse POST /api/link/claim JSON response (accepts "{}" or optional
///        "fleet_key" / "fleet_token" for WifiPortal challenge-response auth).
bool parseClaimResponse(const char* json, size_t len, PollJob& out) FL_NO_EXCEPT;

/// @brief Decision returned by LinkState::evaluateJob().
enum class JobAction : u8 {
    IGNORE = 0,       ///< Already applied, or waiting for broker to switch to relay
    APPLY_LAN = 1,    ///< Fetch firmware from job.lan (no bearer token!)
    APPLY_RELAY = 2   ///< Fetch firmware from broker /download (HTTPS + bearer + X-Link-Job)
};

/// @brief Pure state machine tracking boot nonce, last job, running hash, and relay fallback.
class LinkState {
public:
    LinkState() FL_NO_EXCEPT;

    void setBootNonce(const char* boot_hex) FL_NO_EXCEPT;
    void setAppliedJob(const char* job_id, const char* running_sha) FL_NO_EXCEPT;

    const char* bootNonce() const FL_NO_EXCEPT;
    const char* lastJobId() const FL_NO_EXCEPT;
    const char* runningSha() const FL_NO_EXCEPT;
    bool relayFallback() const FL_NO_EXCEPT;

    /// @brief Build the PollReport representing current controller state.
    PollReport makePollReport() const FL_NO_EXCEPT;

    /// @brief Decide what action to take for a parsed poll response.
    JobAction evaluateJob(const PollJob& job, bool allow_lan) FL_NO_EXCEPT;

    /// @brief Record that LAN download failed for job_id so subsequent polls
    ///        request cloud relay upload and keep fast-polling until upload lands.
    void markLanFailed(const char* job_id) FL_NO_EXCEPT;

    /// @brief Record an idle "{}" poll response. Keeps relay fallback active for
    ///        up to kMaxRelayIdlePolls while fbuild uploads to the cloud relay,
    ///        then resets back to normal polling.
    void markIdle() FL_NO_EXCEPT;

private:
    char mBoot[kBootNonceHexLen + 1];
    char mLastJob[kJobIdHexLen + 1];
    char mRunningSha[kSha256HexLen + 1];
    bool mRelayFallback;
    u8 mRelayIdleCount;
};

}  // namespace link
}  // namespace net
}  // namespace fl
