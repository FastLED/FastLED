// Published RFC conformance tests for the portable mesh crypto core.
#include "test.h"
#include "fl/net/wifi_portal/crypto.h"

using namespace fl;
using namespace fl::net::wifi_portal::crypto;

namespace { // wifi_portal_crypto
struct Bytes {
    u8 mData[1024];
    size_t mSize;
    explicit Bytes(const char* hex) : mData(), mSize(0) {
        while (*hex) {
            unsigned v = 0;
            for (unsigned j = 0; j < 2; ++j) {
                const char c = *hex++;
                v = v * 16 + unsigned(c <= '9' ? c - '0' : c - 'a' + 10);
            }
            mData[mSize++] = u8(v & 255u);
        }
    }
    fl::span<const u8> view() const {
        return fl::span<const u8>(mData, mSize);
    }
    fl::span<const u8, 32> key() const {
        return fl::span<const u8, 32>(mData, 32);
    }
    fl::span<const u8, 12> nonce() const {
        return fl::span<const u8, 12>(mData, 12);
    }
    fl::span<const u8, 16> tag() const {
        return fl::span<const u8, 16>(mData, 16);
    }
};
void checkBytes(fl::span<const u8> actual, const char* hex) {
    const Bytes expected(hex);
    FL_REQUIRE_EQ(actual.size(), expected.mSize);
    for (size_t i = 0; i < actual.size(); ++i)
        FL_CHECK_EQ(actual[i], expected.mData[i]);
}
void checkZero(fl::span<const u8> actual) {
    for (size_t i = 0; i < actual.size(); ++i)
        FL_CHECK_EQ(actual[i], 0);
}
void hmacVector(const char* keyHex, const char* dataHex, const char* expected) {
    const Bytes key(keyHex), data(dataHex);
    u8 digest[32] = {};
    hmacSha256(key.view(), data.view(), digest);
    checkBytes(digest, expected);
    HmacSha256 h(key.view());
    for (size_t i = 0; i < data.mSize;) {
        size_t n = 1 + i % 13;
        if (n > data.mSize - i)
            n = data.mSize - i;
        h.update(fl::span<const u8>(data.mData + i, n));
        i += n;
    }
    h.finish(digest);
    checkBytes(digest, expected);
    h.init(key.view());
    h.update(data.view());
    h.finish(digest);
    checkBytes(digest, expected);
}
void hkdfVector(const char* ikmHex, const char* saltHex, const char* infoHex, const char* prkHex,
                const char* okmHex, size_t count) {
    const Bytes ikm(ikmHex), salt(saltHex), info(infoHex), okm(okmHex);
    u8 prk[32] = {}, output[82] = {};
    hmacSha256(salt.view(), ikm.view(), prk);
    checkBytes(prk, prkHex);
    FL_REQUIRE_TRUE(hkdfSha256(ikm.view(), salt.view(), info.view(), fl::span<u8>(output, count)));
    for (size_t i = 0; i < count; ++i)
        FL_CHECK_EQ(output[i], okm.mData[i]);
    FL_CHECK_TRUE(hkdfSha256(ikm.view(), salt.view(), info.view(), fl::span<u8>()));
    FL_CHECK_FALSE(hkdfSha256(ikm.view(), salt.view(), info.view(), output));
    checkZero(output);
}
void polyVector(const char* keyHex, const char* dataHex, const char* tagHex) {
    const Bytes key(keyHex), data(dataHex);
    u8 tag[16] = {};
    fl::net::wifi_portal::crypto::detail::poly1305(key.key(), data.view(), tag);
    checkBytes(tag, tagHex);
}
void aeadVector(const char* keyHex, const char* nonceHex, const char* aadHex, const char* plainHex,
                const char* cipherHex, const char* tagHex) {
    const Bytes key(keyHex), nonce(nonceHex), aad(aadHex), plain(plainHex), cipher(cipherHex),
        tag(tagHex);
    u8 output[1024] = {}, actualTag[16] = {};
    fl::span<u8> out(output, plain.mSize);
    FL_REQUIRE_TRUE(aeadSeal(key.key(), nonce.nonce(), aad.view(), plain.view(), out, actualTag));
    checkBytes(out, cipherHex);
    checkBytes(actualTag, tagHex);
    FL_REQUIRE_TRUE(aeadOpen(key.key(), nonce.nonce(), aad.view(), cipher.view(), tag.tag(), out));
    checkBytes(out, plainHex);
    FL_REQUIRE_TRUE(aeadSeal(key.key(), nonce.nonce(), aad.view(), out, out, actualTag));
    checkBytes(out, cipherHex);
    FL_REQUIRE_TRUE(aeadOpen(key.key(), nonce.nonce(), aad.view(), out, tag.tag(), out));
    checkBytes(out, plainHex);
    // Flip every bit of ciphertext, tag, nonce and AAD. Both distinct and
    // in-place outputs must be zero on failure; sentinels guard the extent.
    for (unsigned field = 0; field < 4; ++field) {
        const size_t size = field == 0   ? cipher.mSize
                            : field == 1 ? 16
                            : field == 2 ? 12
                                         : aad.mSize;
        for (size_t bit = 0; bit < size * 8; ++bit) {
            Bytes c(cipherHex), t(tagHex), n(nonceHex), a(aadHex);
            u8* target = field == 0   ? c.mData
                         : field == 1 ? t.mData
                         : field == 2 ? n.mData
                                      : a.mData;
            target[bit / 8] ^= u8(1u << (bit % 8));
            for (size_t i = 0; i < plain.mSize + 1; ++i)
                output[i] = 0xa5;
            FL_CHECK_FALSE(aeadOpen(key.key(), n.nonce(), a.view(), c.view(), t.tag(), out));
            checkZero(out);
            FL_CHECK_EQ(output[plain.mSize], 0xa5);
            fl::span<u8> inPlace(c.mData, c.mSize);
            FL_CHECK_FALSE(aeadOpen(key.key(), n.nonce(), a.view(), inPlace, t.tag(), inPlace));
            checkZero(inPlace);
        }
    }
}
} // anonymous namespace

FL_TEST_CASE("wifi_portal_crypto - SHA-256 published digests") {
    u8 digest[32] = {};
    // RFC 8448 section 3: SHA-256 of the empty transcript.
    {
        const Bytes input("");
        sha256(input.view(), digest);
        checkBytes(digest, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    }
    // RFC 6234 section 8.5, SHA256 test 1.
    {
        const Bytes input("616263");
        sha256(input.view(), digest);
        checkBytes(digest, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    }
    // RFC 6234 section 8.5, SHA256 test 2.
    {
        const Bytes input("6162636462636465636465666465666765666768666768696768696a68696a6b696a6b6c"
                          "6a6b6c6d6b6c6d6e6c6d6e6f6d6e6f706e6f7071");
        sha256(input.view(), digest);
        checkBytes(digest, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    }
    // RFC 6234 section 8.5, SHA256 test 3: one million "a".
    u8 chunk[137];
    for (size_t i = 0; i < sizeof(chunk); ++i)
        chunk[i] = 'a';
    Sha256 s;
    for (size_t done = 0; done < 1000000;) {
        size_t n = 1 + (done % 137);
        if (n > 1000000 - done)
            n = 1000000 - done;
        s.update(fl::span<const u8>(chunk, n));
        done += n;
    }
    s.finish(digest);
    checkBytes(digest, "cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    s.init();
    s.update(fl::span<const u8>());
    s.finish(digest);
    checkBytes(digest, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
}

FL_TEST_CASE("wifi_portal_crypto - RFC 4231 HMAC-SHA256") {
    // RFC 4231 section 4.2, case 1.
    hmacVector("0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b", "4869205468657265",
               "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    // RFC 4231 section 4.3, case 2.
    hmacVector("4a656665", "7768617420646f2079612077616e7420666f72206e6f7468696e673f",
               "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    // RFC 4231 section 4.4, case 3.
    hmacVector("aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
               "ddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd"
               "ddddddddddddddddd",
               "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe");
    // RFC 4231 section 4.7, case 6.
    hmacVector(
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "54657374205573696e67204c6172676572205468616e20426c6f636b2d53697a65204b6579202d204861736820"
        "4b6579204669727374",
        "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    // RFC 4231 section 4.8, case 7.
    hmacVector(
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
        "5468697320697320612074657374207573696e672061206c6172676572207468616e20626c6f636b2d73697a65"
        "206b657920616e642061206c6172676572207468616e20626c6f636b2d73697a6520646174612e20546865206b"
        "6579206e6565647320746f20626520686173686564206265666f7265206265696e672075736564206279207468"
        "6520484d414320616c676f726974686d2e",
        "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2");
}

FL_TEST_CASE("wifi_portal_crypto - RFC 5869 HKDF-SHA256") {
    // RFC 5869 A.1.
    hkdfVector(
        "0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b", "000102030405060708090a0b0c",
        "f0f1f2f3f4f5f6f7f8f9", "077709362c2e32df0ddc3f0dc47bba6390b6c73bb50f9c3122ec844ad7c2b3e5",
        "3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf34007208d5b887185865", 42);
    // RFC 5869 A.2 (82-byte OKM checked through the supported 64-byte prefix).
    hkdfVector("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f2021222324252627282"
               "92a2b2c2d2e2f303132333435363738393a3b3c3d3e3f404142434445464748494a4b4c4d4e4f",
               "606162636465666768696a6b6c6d6e6f707172737475767778797a7b7c7d7e7f8081828384858687888"
               "98a8b8c8d8e8f909192939495969798999a9b9c9d9e9fa0a1a2a3a4a5a6a7a8a9aaabacadaeaf",
               "b0b1b2b3b4b5b6b7b8b9babbbcbdbebfc0c1c2c3c4c5c6c7c8c9cacbcccdcecfd0d1d2d3d4d5d6d7d8d"
               "9dadbdcdddedfe0e1e2e3e4e5e6e7e8e9eaebecedeeeff0f1f2f3f4f5f6f7f8f9fafbfcfdfeff",
               "06a6b88c5853361a06104c9ceb35b45cef760014904671014a193f40c15fc244",
               "b11e398dc80327a1c8e7f78c596a49344f012eda2d4efad8a050cc4c19afa97c59045a99cac7827271c"
               "b41c65e590e09da3275600c2f09b8367793a9aca3db71cc30c58179ec3e87c14c01d5c1f3434f1d87",
               64);
    // RFC 5869 A.3.
    hkdfVector(
        "0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b", "", "",
        "19ef24a32c717b167f33a91d6f648bdf96596776afdb6377ac434c1c293ccb04",
        "8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d9d201395faa4b61a96c8", 42);
}

FL_TEST_CASE("wifi_portal_crypto - RFC 8439 Poly1305") {
    // RFC 8439 section 2.5.2.
    polyVector("85d6be7857556d337f4452fe42d506a80103808afb0db2fd4abff6af4149f51b",
               "43727970746f6772617068696320466f72756d2052657365617263682047726f7570",
               "a8061dc1305136c6c22b8baf0c0127a9");
    // RFC 8439 Appendix A.3, vector #1.
    polyVector("0000000000000000000000000000000000000000000000000000000000000000",
               "00000000000000000000000000000000000000000000000000000000000000000000000000000000000"
               "000000000000000000000000000000000000000000000",
               "00000000000000000000000000000000");
    // RFC 8439 Appendix A.3, vector #2.
    polyVector(
        "0000000000000000000000000000000036e5f6b5c5e06070f0efca96227a863e",
        "416e79207375626d697373696f6e20746f20746865204945544620696e74656e6465642062792074686520436f"
        "6e7472696275746f7220666f72207075626c69636174696f6e20617320616c6c206f722070617274206f662061"
        "6e204945544620496e7465726e65742d4472616674206f722052464320616e6420616e792073746174656d656e"
        "74206d6164652077697468696e2074686520636f6e74657874206f6620616e2049455446206163746976697479"
        "20697320636f6e7369646572656420616e20224945544620436f6e747269627574696f6e222e20537563682073"
        "746174656d656e747320696e636c756465206f72616c2073746174656d656e747320696e204945544620736573"
        "73696f6e732c2061732077656c6c206173207772697474656e20616e6420656c656374726f6e696320636f6d6d"
        "756e69636174696f6e73206d61646520617420616e792074696d65206f7220706c6163652c2077686963682061"
        "72652061646472657373656420746f",
        "36e5f6b5c5e06070f0efca96227a863e");
    // RFC 8439 Appendix A.3, vector #3.
    polyVector(
        "36e5f6b5c5e06070f0efca96227a863e00000000000000000000000000000000",
        "416e79207375626d697373696f6e20746f20746865204945544620696e74656e6465642062792074686520436f"
        "6e7472696275746f7220666f72207075626c69636174696f6e20617320616c6c206f722070617274206f662061"
        "6e204945544620496e7465726e65742d4472616674206f722052464320616e6420616e792073746174656d656e"
        "74206d6164652077697468696e2074686520636f6e74657874206f6620616e2049455446206163746976697479"
        "20697320636f6e7369646572656420616e20224945544620436f6e747269627574696f6e222e20537563682073"
        "746174656d656e747320696e636c756465206f72616c2073746174656d656e747320696e204945544620736573"
        "73696f6e732c2061732077656c6c206173207772697474656e20616e6420656c656374726f6e696320636f6d6d"
        "756e69636174696f6e73206d61646520617420616e792074696d65206f7220706c6163652c2077686963682061"
        "72652061646472657373656420746f",
        "f3477e7cd95417af89a6b8794c310cf0");
    // RFC 8439 Appendix A.3, vector #4.
    polyVector(
        "1c9240a5eb55d38af333888604f6b5f0473917c1402b80099dca5cbc207075c0",
        "2754776173206272696c6c69672c20616e642074686520736c6974687920746f7665730a446964206779726520"
        "616e642067696d626c6520696e2074686520776162653a0a416c6c206d696d737920776572652074686520626f"
        "726f676f7665732c0a416e6420746865206d6f6d65207261746873206f757467726162652e",
        "4541669a7eaaee61e708dc7cbcc5eb62");
    // RFC 8439 Appendix A.3, vector #5.
    polyVector("0200000000000000000000000000000000000000000000000000000000000000",
               "ffffffffffffffffffffffffffffffff", "03000000000000000000000000000000");
    // RFC 8439 Appendix A.3, vector #6.
    polyVector("02000000000000000000000000000000ffffffffffffffffffffffffffffffff",
               "02000000000000000000000000000000", "03000000000000000000000000000000");
    // RFC 8439 Appendix A.3, vector #7.
    polyVector("0100000000000000000000000000000000000000000000000000000000000000",
               "fffffffffffffffffffffffffffffffff0ffffffffffffffffffffffffffffff1100000000000000000"
               "0000000000000",
               "05000000000000000000000000000000");
    // RFC 8439 Appendix A.3, vector #8.
    polyVector("0100000000000000000000000000000000000000000000000000000000000000",
               "fffffffffffffffffffffffffffffffffbfefefefefefefefefefefefefefefe0101010101010101010"
               "1010101010101",
               "00000000000000000000000000000000");
    // RFC 8439 Appendix A.3, vector #9.
    polyVector("0200000000000000000000000000000000000000000000000000000000000000",
               "fdffffffffffffffffffffffffffffff", "faffffffffffffffffffffffffffffff");
    // RFC 8439 Appendix A.3, vector #10.
    polyVector("0100000000000000040000000000000000000000000000000000000000000000",
               "e33594d7505e43b900000000000000003394d7505e4379cd01000000000000000000000000000000000"
               "000000000000001000000000000000000000000000000",
               "14000000000000005500000000000000");
    // RFC 8439 Appendix A.3, vector #11.
    polyVector("0100000000000000040000000000000000000000000000000000000000000000",
               "e33594d7505e43b900000000000000003394d7505e4379cd01000000000000000000000000000000000"
               "0000000000000",
               "13000000000000000000000000000000");
}

FL_TEST_CASE("wifi_portal_crypto - RFC 8439 ChaCha20") {
    // RFC 8439 section 2.4.2.
    const Bytes key("000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"),
        nonce("000000000000004a00000000"),
        plain("4c616469657320616e642047656e746c656d656e206f662074686520636c617373206f66202739393a20"
              "4966204920636f756c64206f6666657220796f75206f6e6c79206f6e652074697020666f722074686520"
              "6675747572652c2073756e73637265656e20776f756c642062652069742e");
    u8 out[114] = {};
    FL_REQUIRE_TRUE(fl::net::wifi_portal::crypto::detail::chacha20(key.key(), nonce.nonce(), 1,
                                                                   plain.view(), out));
    checkBytes(out, "6e2e359a2568f98041ba0728dd0d6981e97e7aec1d4360c20a27afccfd9fae0bf91b65c5524733"
                    "ab8f593dabcd62b3571639d624e65152ab8f530c359f0861d807ca0dbf500d6a6156a38e088a22"
                    "b65e52bc514d16ccf806818ce91ab77937365af90bbf74a35be6b40b8eedf2785e42874d");
}

FL_TEST_CASE("wifi_portal_crypto - RFC 8439 AEAD and tampering") {
    // RFC 8439 section 2.8.2.
    aeadVector("808182838485868788898a8b8c8d8e8f909192939495969798999a9b9c9d9e9f",
               "070000004041424344454647", "50515253c0c1c2c3c4c5c6c7",
               "4c616469657320616e642047656e746c656d656e206f662074686520636c617373206f66202739393a2"
               "04966204920636f756c64206f6666657220796f75206f6e6c79206f6e652074697020666f7220746865"
               "206675747572652c2073756e73637265656e20776f756c642062652069742e",
               "d31a8d34648e60db7b86afbc53ef7ec2a4aded51296e08fea9e2b5a736ee62d63dbea45e8ca9671282f"
               "afb69da92728b1a71de0a9e060b2905d6a5b67ecd3b3692ddbd7f2d778b8c9803aee328091b58fab324"
               "e4fad675945585808b4831d7bc3ff4def08e4b7a9de576d26586cec64b6116",
               "1ae10b594f09e26a7e902ecbd0600691");
    // RFC 8439 Appendix A.5.
    aeadVector(
        "1c9240a5eb55d38af333888604f6b5f0473917c1402b80099dca5cbc207075c0",
        "000000000102030405060708", "f33388860000000000004e91",
        "496e7465726e65742d4472616674732061726520647261667420646f63756d656e74732076616c696420666f72"
        "2061206d6178696d756d206f6620736978206d6f6e74687320616e64206d617920626520757064617465642c20"
        "7265706c616365642c206f72206f62736f6c65746564206279206f7468657220646f63756d656e747320617420"
        "616e792074696d652e20497420697320696e617070726f70726961746520746f2075736520496e7465726e6574"
        "2d447261667473206173207265666572656e6365206d6174657269616c206f7220746f2063697465207468656d"
        "206f74686572207468616e206173202fe2809c776f726b20696e2070726f67726573732e2fe2809d",
        "64a0861575861af460f062c79be643bd5e805cfd345cf389f108670ac76c8cb24c6cfc18755d43eea09ee94e38"
        "2d26b0bdb7b73c321b0100d4f03b7f355894cf332f830e710b97ce98c8a84abd0b948114ad176e008d33bd60f9"
        "82b1ff37c8559797a06ef4f0ef61c186324e2b3506383606907b6a7c02b0f9f6157b53c867e4b9166c767b804d"
        "46a59b5216cde7a4e99040c5a40433225ee282a1b0a06c523eaf4534d7f83fa1155b0047718cbc546a0d072b04"
        "b3564eea1b422273f548271a0bb2316053fa76991955ebd63159434ecebb4e466dae5a1073a6727627097a1049"
        "e617d91d361094fa68f0ff77987130305beaba2eda04df997b714d6c6f2c29a6ad5cb4022b02709b",
        "eead9d67890cbb22392336fea1851f38");
}

FL_TEST_CASE("wifi_portal_crypto - lengths, unaligned buffers and failure extents") {
    u8 keySpace[33] = {}, nonceSpace[13] = {}, aadSpace[132] = {};
    u8 inputSpace[132] = {}, cipherSpace[132] = {}, outputSpace[132] = {}, tagSpace[17] = {};
    for (size_t i = 0; i < 33; ++i)
        keySpace[i] = u8(i);
    for (size_t i = 0; i < 132; ++i) {
        inputSpace[i] = u8(i);
        aadSpace[i] = u8(i + 11);
    }
    const fl::span<const u8, 32> key(keySpace + 1, 32);
    const fl::span<const u8, 12> nonce(nonceSpace + 1, 12);
    fl::span<u8, 16> tag(tagSpace + 1, 16);
    // Includes empty plaintext, empty AAD, block and padding boundaries,
    // and deliberately unaligned key, nonce, plaintext, ciphertext and tag.
    for (size_t n = 0; n <= 130; ++n) {
        fl::span<const u8> input(inputSpace + 1, n);
        fl::span<u8> cipher(cipherSpace + 1, n), output(outputSpace + 1, n);
        const size_t aadLengths[] = {0, 1, 15, 16, 17, 63, 64, 65, 130};
        for (size_t ai = 0; ai < sizeof(aadLengths) / sizeof(aadLengths[0]); ++ai) {
            const size_t a = aadLengths[ai];
            fl::span<const u8> aad(aadSpace + 1, a);
            nonceSpace[1] = u8(n);
            nonceSpace[2] = u8(a); // Unique nonce per seal.
            FL_REQUIRE_TRUE(aeadSeal(key, nonce, aad, input, cipher, tag));
            FL_REQUIRE_TRUE(aeadOpen(key, nonce, aad, cipher, tag, output));
            for (size_t i = 0; i < n; ++i)
                FL_CHECK_EQ(output[i], input[i]);
            FL_REQUIRE_TRUE(aeadOpen(key, nonce, aad, cipher, tag, cipher));
            for (size_t i = 0; i < n; ++i)
                FL_CHECK_EQ(cipher[i], input[i]);
            tag[0] ^= 1;
            FL_CHECK_FALSE(aeadOpen(key, nonce, aad, cipher, tag, output));
            checkZero(output);
        }
    }
    FL_CHECK_EQ(cipherSpace[0], 0);
    FL_CHECK_EQ(cipherSpace[131], 0);
    FL_CHECK_EQ(outputSpace[0], 0);
    FL_CHECK_EQ(outputSpace[131], 0);
    const fl::span<const u8> input(inputSpace + 1, 32);
    fl::span<u8> shortOut(outputSpace + 1, 31);
    outputSpace[32] = 0xa5;
    FL_CHECK_FALSE(aeadSeal(key, nonce, fl::span<const u8>(), input, shortOut, tag));
    checkZero(shortOut);
    checkZero(fl::span<const u8>(tag.data(), 16));
    FL_CHECK_EQ(outputSpace[32], 0xa5);
    FL_CHECK_FALSE(aeadOpen(key, nonce, fl::span<const u8>(), input, tag, shortOut));
    checkZero(shortOut);
    FL_CHECK_EQ(outputSpace[32], 0xa5);
    FL_CHECK_FALSE(fl::net::wifi_portal::crypto::detail::chacha20(
        key, nonce, 0xffffffffu, fl::span<const u8>(inputSpace + 1, 65),
        fl::span<u8>(outputSpace + 1, 65)));
    checkZero(fl::span<const u8>(outputSpace + 1, 65));
    FL_CHECK_TRUE(fl::net::wifi_portal::crypto::detail::chacha20(
        key, nonce, 0xffffffffu, fl::span<const u8>(inputSpace + 1, 64),
        fl::span<u8>(outputSpace + 1, 64)));
}

FL_TEST_CASE("wifi_portal_crypto - finish scrubs streaming contexts") {
    const u8 secret[3] = {1, 2, 3};
    u8 digest[32] = {};
    Sha256 s;
    s.update(secret);
    s.finish(digest);
    checkZero(fl::span<const u8>(reinterpret_cast<const u8*>(&s), sizeof(s)));
    HmacSha256 h(secret);
    h.update(secret);
    h.finish(digest);
    checkZero(fl::span<const u8>(reinterpret_cast<const u8*>(&h), sizeof(h)));
}
