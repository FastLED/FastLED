// IWYU pragma: private
// Include in exactly one translation unit.
#include "fl/net/wifi_portal/crypto.h"

namespace fl {
namespace net {
namespace wifi_portal {
namespace crypto {

void scrub(fl::span<u8> bytes) FL_NO_EXCEPT {
    volatile u8* p = bytes.data();
    for (size_t i = 0; i < bytes.size(); ++i)
        p[i] = 0;
}

namespace {
// RAII makes all array/struct workspaces observable volatile stores on exit.
// Scalar register temporaries cannot be portably erased by C++; sensitive
// schedules, working state, accumulators and derived keys live in these guards.
template <typename T> void wipe(T& value) FL_NO_EXCEPT {
    scrub(fl::span<u8>(static_cast<u8*>(static_cast<void*>(&value)), sizeof(value)));
}
template <typename T> struct Wiped {
    T mValue;
    Wiped() FL_NO_EXCEPT : mValue() {}
    ~Wiped() FL_NO_EXCEPT {
        wipe(mValue);
    }
    Wiped(const Wiped&) FL_NO_EXCEPT = delete;
    Wiped& operator=(const Wiped&) FL_NO_EXCEPT = delete;
};
u32 loadLe(const u8* p) FL_NO_EXCEPT {
    return u32(p[0]) | (u32(p[1]) << 8) | (u32(p[2]) << 16) | (u32(p[3]) << 24);
}
void storeLe(u8* p, u32 x) FL_NO_EXCEPT {
    for (unsigned i = 0; i < 4; ++i)
        p[i] = u8((x >> (8 * i)) & 255u);
}
u32 rotr(u32 x, unsigned n) FL_NO_EXCEPT {
    return (x >> n) | (x << (32 - n));
}
u32 rotl(u32 x, unsigned n) FL_NO_EXCEPT {
    return (x << n) | (x >> (32 - n));
}
const u32 kSha[64] = {0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u,
                      0x923f82a4u, 0xab1c5ed5u, 0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
                      0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u, 0xe49b69c1u, 0xefbe4786u,
                      0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
                      0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u,
                      0x06ca6351u, 0x14292967u, 0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
                      0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u, 0xa2bfe8a1u, 0xa81a664bu,
                      0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
                      0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au,
                      0x5b9cca4fu, 0x682e6ff3u, 0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
                      0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u};
} // namespace

Sha256::Sha256() FL_NO_EXCEPT {
    init();
}
Sha256::~Sha256() FL_NO_EXCEPT {
    wipe(*this);
}
void Sha256::init() FL_NO_EXCEPT {
    wipe(*this);
    const u32 initial[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                            0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};
    for (unsigned i = 0; i < 8; ++i)
        mState[i] = initial[i];
}
// FIPS 180-4 section 6.2.2: message schedule and 64 compression rounds.
void Sha256::compress() FL_NO_EXCEPT {
    Wiped<u32[64]> schedule;
    Wiped<u32[10]> work;
    u32* w = schedule.mValue;
    u32* v = work.mValue;
    for (unsigned i = 0; i < 16; ++i) {
        const u8* p = mBlock + i * 4;
        w[i] = (u32(p[0]) << 24) | (u32(p[1]) << 16) | (u32(p[2]) << 8) | u32(p[3]);
    }
    for (unsigned i = 16; i < 64; ++i) {
        w[i] = w[i - 16] + (rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3)) +
               w[i - 7] + (rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10));
    }
    for (unsigned i = 0; i < 8; ++i)
        v[i] = mState[i];
    for (unsigned i = 0; i < 64; ++i) {
        v[8] = v[7] + (rotr(v[4], 6) ^ rotr(v[4], 11) ^ rotr(v[4], 25)) +
               ((v[4] & v[5]) ^ (~v[4] & v[6])) + kSha[i] + w[i];
        v[9] = (rotr(v[0], 2) ^ rotr(v[0], 13) ^ rotr(v[0], 22)) +
               ((v[0] & v[1]) ^ (v[0] & v[2]) ^ (v[1] & v[2]));
        for (unsigned j = 7; j > 0; --j)
            v[j] = v[j - 1];
        v[4] += v[8];
        v[0] = v[8] + v[9];
    }
    for (unsigned i = 0; i < 8; ++i)
        mState[i] += v[i];
    wipe(mBlock);
}
void Sha256::update(fl::span<const u8> data) FL_NO_EXCEPT {
    mBytes += data.size(); // SHA length is modulo 2^64 bits.
    for (size_t i = 0; i < data.size(); ++i) {
        mBlock[mUsed++] = data[i];
        if (mUsed == 64) {
            compress();
            mUsed = 0;
        }
    }
}
void Sha256::finish(fl::span<u8, 32> digest) FL_NO_EXCEPT {
    const u64 bits = mBytes << 3;
    mBlock[mUsed++] = 0x80;
    if (mUsed > 56) {
        while (mUsed < 64)
            mBlock[mUsed++] = 0;
        compress();
        mUsed = 0;
    }
    while (mUsed < 56)
        mBlock[mUsed++] = 0;
    for (unsigned i = 0; i < 8; ++i)
        mBlock[63 - i] = u8((bits >> (8 * i)) & 255u);
    compress();
    for (unsigned i = 0; i < 32; ++i)
        digest[i] = u8((mState[i / 4] >> (24 - 8 * (i % 4))) & 255u);
    wipe(*this);
}
void sha256(fl::span<const u8> data, fl::span<u8, 32> digest) FL_NO_EXCEPT {
    Sha256 s;
    s.update(data);
    s.finish(digest);
}
HmacSha256::HmacSha256(fl::span<const u8> key) FL_NO_EXCEPT {
    init(key);
}
HmacSha256::~HmacSha256() FL_NO_EXCEPT {} // Members scrub themselves.
// RFC 2104 section 2: normalize the key, then hash the inner/outer pads.
void HmacSha256::init(fl::span<const u8> key) FL_NO_EXCEPT {
    Wiped<u8[64]> pad;
    if (key.size() > 64)
        sha256(key, fl::span<u8, 32>(pad.mValue, 32));
    else
        for (size_t i = 0; i < key.size(); ++i)
            pad.mValue[i] = key[i];
    mInner.init();
    mOuter.init();
    for (unsigned i = 0; i < 64; ++i)
        pad.mValue[i] ^= 0x36;
    mInner.update(pad.mValue);
    for (unsigned i = 0; i < 64; ++i)
        pad.mValue[i] ^= 0x36 ^ 0x5c;
    mOuter.update(pad.mValue);
}
void HmacSha256::update(fl::span<const u8> data) FL_NO_EXCEPT {
    mInner.update(data);
}
void HmacSha256::finish(fl::span<u8, 32> digest) FL_NO_EXCEPT {
    Wiped<u8[32]> inner;
    mInner.finish(inner.mValue);
    mOuter.update(inner.mValue);
    mOuter.finish(digest);
}
void hmacSha256(fl::span<const u8> key, fl::span<const u8> data,
                fl::span<u8, 32> digest) FL_NO_EXCEPT {
    HmacSha256 h(key);
    h.update(data);
    h.finish(digest);
}
// RFC 5869 sections 2.2 and 2.3: extract, then expand with T(i-1)|info|i.
bool hkdfSha256(fl::span<const u8> ikm, fl::span<const u8> salt, fl::span<const u8> info,
                fl::span<u8> output) FL_NO_EXCEPT {
    if (output.size() > 64) {
        scrub(output);
        return false;
    }
    Wiped<u8[32]> prk;
    Wiped<u8[32]> t;
    hmacSha256(salt, ikm, prk.mValue); // Empty HMAC key equals 32 zero bytes.
    size_t done = 0;
    for (u8 counter = 1; done < output.size(); ++counter) {
        HmacSha256 h(prk.mValue);
        if (counter != 1)
            h.update(t.mValue);
        h.update(info);
        h.update(fl::span<const u8>(&counter, 1));
        h.finish(t.mValue);
        for (size_t j = 0; j < 32 && done < output.size(); ++j)
            output[done++] = t.mValue[j];
    }
    return true;
}

namespace {
// RFC 8439 sections 2.1 and 2.3: add/xor/rotate, ten double rounds.
void quarter(u32& a, u32& b, u32& c, u32& d) FL_NO_EXCEPT {
    a += b;
    d = rotl(d ^ a, 16);
    c += d;
    b = rotl(b ^ c, 12);
    a += b;
    d = rotl(d ^ a, 8);
    c += d;
    b = rotl(b ^ c, 7);
}
void chachaBlock(fl::span<const u8, 32> key, fl::span<const u8, 12> nonce, u32 counter,
                 fl::span<u8, 64> output) FL_NO_EXCEPT {
    Wiped<u32[16]> initial;
    Wiped<u32[16]> working;
    u32* s = initial.mValue;
    u32* x = working.mValue;
    s[0] = 0x61707865u;
    s[1] = 0x3320646eu;
    s[2] = 0x79622d32u;
    s[3] = 0x6b206574u;
    for (unsigned i = 0; i < 8; ++i)
        s[4 + i] = loadLe(key.data() + 4 * i);
    s[12] = counter;
    for (unsigned i = 0; i < 3; ++i)
        s[13 + i] = loadLe(nonce.data() + 4 * i);
    for (unsigned i = 0; i < 16; ++i)
        x[i] = s[i];
    for (unsigned i = 0; i < 10; ++i) {
        quarter(x[0], x[4], x[8], x[12]);
        quarter(x[1], x[5], x[9], x[13]);
        quarter(x[2], x[6], x[10], x[14]);
        quarter(x[3], x[7], x[11], x[15]);
        quarter(x[0], x[5], x[10], x[15]);
        quarter(x[1], x[6], x[11], x[12]);
        quarter(x[2], x[7], x[8], x[13]);
        quarter(x[3], x[4], x[9], x[14]);
    }
    for (unsigned i = 0; i < 16; ++i)
        storeLe(output.data() + 4 * i, x[i] + s[i]);
}
bool counterFits(size_t length, u32 counter) FL_NO_EXCEPT {
    return u64(length / 64) + u64(length % 64 != 0) <= (u64(1) << 32) - counter;
}

// RFC 8439 section 2.5: clamp r, accumulate (h + block) * r modulo p.
// Radix 2^26 Poly1305. Products fit in u64: each h limb is bounded
// by 2^26 (+ a small carry), clamped r is <2^26, and at most five
// products (four scaled by 5) contribute to a limb. No secret indexing.
class Poly1305 {
  public:
    explicit Poly1305(fl::span<const u8, 32> key) FL_NO_EXCEPT
        : mR(), mH(), mS(), mBlock(), mUsed(0) {
        mR[0] = loadLe(key.data()) & 0x3ffffffu;
        mR[1] = (loadLe(key.data() + 3) >> 2) & 0x3ffff03u;
        mR[2] = (loadLe(key.data() + 6) >> 4) & 0x3ffc0ffu;
        mR[3] = (loadLe(key.data() + 9) >> 6) & 0x3f03fffu;
        mR[4] = (loadLe(key.data() + 12) >> 8) & 0x00fffffu;
        for (unsigned i = 0; i < 4; ++i)
            mS[i] = loadLe(key.data() + 16 + 4 * i);
    }
    ~Poly1305() FL_NO_EXCEPT {
        wipe(*this);
    }
    void update(fl::span<const u8> data) FL_NO_EXCEPT {
        for (size_t i = 0; i < data.size(); ++i) {
            mBlock[mUsed++] = data[i];
            if (mUsed == 16) {
                block(1u << 24);
                mUsed = 0;
            }
        }
    }
    void finish(fl::span<u8, 16> tag) FL_NO_EXCEPT {
        if (mUsed) {
            mBlock[mUsed++] = 1;
            while (mUsed < 16)
                mBlock[mUsed++] = 0;
            block(0);
        }
        Wiped<u32[5]> reduced;
        Wiped<u64[4]> words;
        Wiped<u32[2]> carryMask;
        u32& c = carryMask.mValue[0];
        u32& mask = carryMask.mValue[1];
        // Fully carry h, then conditionally subtract p = 2^130 - 5.
        for (unsigned i = 1; i < 4; ++i) {
            c = mH[i] >> 26;
            mH[i] &= 0x3ffffffu;
            mH[i + 1] += c;
        }
        c = mH[4] >> 26;
        mH[4] &= 0x3ffffffu;
        mH[0] += c * 5;
        c = mH[0] >> 26;
        mH[0] &= 0x3ffffffu;
        mH[1] += c;
        u32* g = reduced.mValue;
        g[0] = mH[0] + 5;
        c = g[0] >> 26;
        g[0] &= 0x3ffffffu;
        for (unsigned i = 1; i < 4; ++i) {
            g[i] = mH[i] + c;
            c = g[i] >> 26;
            g[i] &= 0x3ffffffu;
        }
        g[4] = mH[4] + c - (1u << 26);
        mask = (g[4] >> 31) - 1;
        for (unsigned i = 0; i < 5; ++i)
            mH[i] = (mH[i] & ~mask) | (g[i] & mask);
        u64* f = words.mValue;
        f[0] = u64((mH[0] | (mH[1] << 26))) + mS[0];
        f[1] = u64((mH[1] >> 6) | (mH[2] << 20)) + mS[1] + (f[0] >> 32);
        f[2] = u64((mH[2] >> 12) | (mH[3] << 14)) + mS[2] + (f[1] >> 32);
        f[3] = u64((mH[3] >> 18) | (mH[4] << 8)) + mS[3] + (f[2] >> 32);
        for (unsigned i = 0; i < 4; ++i)
            storeLe(tag.data() + 4 * i, u32(f[i] & 0xffffffffu));
        wipe(*this);
    }

  private:
    Poly1305(const Poly1305&) FL_NO_EXCEPT = delete;
    Poly1305& operator=(const Poly1305&) FL_NO_EXCEPT = delete;
    void block(u32 high) FL_NO_EXCEPT {
        mH[0] += loadLe(mBlock) & 0x3ffffffu;
        mH[1] += (loadLe(mBlock + 3) >> 2) & 0x3ffffffu;
        mH[2] += (loadLe(mBlock + 6) >> 4) & 0x3ffffffu;
        mH[3] += (loadLe(mBlock + 9) >> 6) & 0x3ffffffu;
        mH[4] += (loadLe(mBlock + 12) >> 8) | high;
        Wiped<u64[5]> products;
        Wiped<u64> carry;
        u64* d = products.mValue;
        // Wrapped coefficients acquire the factor 5 because 2^130 = 5 mod p.
        for (unsigned i = 0; i < 5; ++i) {
            for (unsigned j = 0; j < 5; ++j) {
                const unsigned r = (i + 5 - j) % 5;
                d[i] += u64(mH[j]) * mR[r] * (j > i ? 5u : 1u);
            }
        }
        for (unsigned i = 0; i < 4; ++i) {
            carry.mValue = d[i] >> 26;
            mH[i] = u32(d[i] & 0x3ffffffu);
            d[i + 1] += carry.mValue;
        }
        carry.mValue = d[4] >> 26;
        mH[4] = u32(d[4] & 0x3ffffffu);
        mH[0] += u32(carry.mValue) * 5;
        mH[1] += mH[0] >> 26;
        mH[0] &= 0x3ffffffu;
        wipe(mBlock);
    }
    u32 mR[5], mH[5], mS[4];
    u8 mBlock[16];
    size_t mUsed;
};
// RFC 8439 sections 2.6 and 2.8.1: block zero provides the one-time
// Poly1305 key; authenticate AAD|pad|ciphertext|pad|LE64 lengths.
void authenticate(fl::span<const u8, 32> key, fl::span<const u8, 12> nonce, fl::span<const u8> aad,
                  fl::span<const u8> ciphertext, fl::span<u8, 16> tag) FL_NO_EXCEPT {
    Wiped<u8[64]> first;
    Wiped<u8[16]> lengths;
    const u8 zero[16] = {};
    chachaBlock(key, nonce, 0, first.mValue);
    Poly1305 p(fl::span<const u8, 32>(first.mValue, 32));
    p.update(aad);
    if (aad.size() % 16)
        p.update(fl::span<const u8>(zero, 16 - aad.size() % 16));
    p.update(ciphertext);
    if (ciphertext.size() % 16)
        p.update(fl::span<const u8>(zero, 16 - ciphertext.size() % 16));
    for (unsigned i = 0; i < 8; ++i) {
        lengths.mValue[i] = u8((u64(aad.size()) >> (8 * i)) & 255u);
        lengths.mValue[8 + i] = u8((u64(ciphertext.size()) >> (8 * i)) & 255u);
    }
    p.update(lengths.mValue);
    p.finish(tag);
}
} // namespace

namespace detail {
void poly1305(fl::span<const u8, 32> key, fl::span<const u8> message,
              fl::span<u8, 16> tag) FL_NO_EXCEPT {
    Poly1305 p(key);
    p.update(message);
    p.finish(tag);
}
bool chacha20(fl::span<const u8, 32> key, fl::span<const u8, 12> nonce, u32 counter,
              fl::span<const u8> input, fl::span<u8> output) FL_NO_EXCEPT {
    if (input.size() != output.size() || !counterFits(input.size(), counter)) {
        scrub(output);
        return false;
    }
    Wiped<u8[64]> block;
    size_t offset = 0;
    while (offset < input.size()) {
        chachaBlock(key, nonce, counter++, block.mValue);
        for (unsigned i = 0; i < 64 && offset < input.size(); ++i, ++offset)
            output[offset] = input[offset] ^ block.mValue[i];
    }
    return true;
}
} // namespace detail
bool aeadSeal(fl::span<const u8, 32> key, fl::span<const u8, 12> nonce, fl::span<const u8> aad,
              fl::span<const u8> plaintext, fl::span<u8> ciphertext,
              fl::span<u8, 16> tag) FL_NO_EXCEPT {
    if (!detail::chacha20(key, nonce, 1, plaintext, ciphertext)) {
        scrub(tag);
        return false;
    }
    authenticate(key, nonce, aad, ciphertext, tag);
    return true;
}
bool aeadOpen(fl::span<const u8, 32> key, fl::span<const u8, 12> nonce, fl::span<const u8> aad,
              fl::span<const u8> ciphertext, fl::span<const u8, 16> tag,
              fl::span<u8> plaintext) FL_NO_EXCEPT {
    if (ciphertext.size() != plaintext.size() || !counterFits(ciphertext.size(), 1)) {
        scrub(plaintext);
        return false;
    }
    Wiped<u8[16]> expected;
    authenticate(key, nonce, aad, ciphertext, expected.mValue);
    // Volatile accumulator ensures every tag byte is read, with no early exit.
    volatile u32 difference = 0;
    for (unsigned i = 0; i < 16; ++i)
        difference |= u32(expected.mValue[i] ^ tag[i]);
    const bool valid = difference == 0;
    difference = 0;
    if (!valid) {
        scrub(plaintext);
        return false;
    }
    return detail::chacha20(key, nonce, 1, ciphertext, plaintext);
}

} // namespace crypto
} // namespace wifi_portal
} // namespace net
} // namespace fl
