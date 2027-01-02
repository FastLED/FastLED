#pragma once

// Portable, allocation-free cryptography for mesh protocol v2.
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace net {
namespace wifi_portal {
namespace crypto {

// Volatile byte stores: also used by callers to discard credentials and keys.
void scrub(fl::span<u8> bytes) FL_NO_EXCEPT;

// Contexts cannot be copied; finish consumes the state. Call init to reuse.
// Destruction and init scrub even an unfinished message. SHA-256 inputs
// must total fewer than 2^61 bytes, as required by FIPS 180-4.
class Sha256 {
  public:
    Sha256() FL_NO_EXCEPT;
    ~Sha256() FL_NO_EXCEPT;
    void init() FL_NO_EXCEPT;
    void update(fl::span<const u8> data) FL_NO_EXCEPT;
    void finish(fl::span<u8, 32> digest) FL_NO_EXCEPT;

  private:
    Sha256(const Sha256&) FL_NO_EXCEPT = delete;
    Sha256& operator=(const Sha256&) FL_NO_EXCEPT = delete;
    void compress() FL_NO_EXCEPT;
    u32 mState[8];
    u8 mBlock[64];
    u64 mBytes;
    size_t mUsed;
};

class HmacSha256 {
  public:
    explicit HmacSha256(fl::span<const u8> key) FL_NO_EXCEPT;
    ~HmacSha256() FL_NO_EXCEPT;
    void init(fl::span<const u8> key) FL_NO_EXCEPT;
    void update(fl::span<const u8> data) FL_NO_EXCEPT;
    void finish(fl::span<u8, 32> digest) FL_NO_EXCEPT;

  private:
    HmacSha256(const HmacSha256&) FL_NO_EXCEPT = delete;
    HmacSha256& operator=(const HmacSha256&) FL_NO_EXCEPT = delete;
    Sha256 mInner;
    Sha256 mOuter;
};

void sha256(fl::span<const u8> data, fl::span<u8, 32> digest) FL_NO_EXCEPT;
void hmacSha256(fl::span<const u8> key, fl::span<const u8> data,
                fl::span<u8, 32> digest) FL_NO_EXCEPT;
// RFC 5869 extract+expand. Empty salt is permitted. Rejects output >64
// bytes and scrubs it. Output must not overlap any input.
bool hkdfSha256(fl::span<const u8> ikm, fl::span<const u8> salt, fl::span<const u8> info,
                fl::span<u8> output) FL_NO_EXCEPT;

// Detached tag. Output size must equal input size. Exact in-place operation
// is supported; otherwise all output buffers must be disjoint from inputs
// and from one another. Keys/nonces/tags require valid fixed-extent spans.
// Never reuse a (key, nonce) pair. Message lengths/counter bounds are public.
// Open authenticates before writing plaintext and scrubs output on ANY failure.
bool aeadSeal(fl::span<const u8, 32> key, fl::span<const u8, 12> nonce, fl::span<const u8> aad,
              fl::span<const u8> plaintext, fl::span<u8> ciphertext,
              fl::span<u8, 16> tag) FL_NO_EXCEPT;
bool aeadOpen(fl::span<const u8, 32> key, fl::span<const u8, 12> nonce, fl::span<const u8> aad,
              fl::span<const u8> ciphertext, fl::span<const u8, 16> tag,
              fl::span<u8> plaintext) FL_NO_EXCEPT;

// Raw primitives exposed for RFC conformance tests. Poly1305 keys are
// one-time keys. ChaCha20 counters must not wrap (failure scrubs output).
namespace detail {
void poly1305(fl::span<const u8, 32> key, fl::span<const u8> message,
              fl::span<u8, 16> tag) FL_NO_EXCEPT;
bool chacha20(fl::span<const u8, 32> key, fl::span<const u8, 12> nonce, u32 counter,
              fl::span<const u8> input, fl::span<u8> output) FL_NO_EXCEPT;
} // namespace detail

} // namespace crypto
} // namespace wifi_portal
} // namespace net
} // namespace fl
