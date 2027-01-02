/// @file adpcm_encoder.hpp
/// @brief Unit tests for the IMA ADPCM WAV encoder

#include "test.h"
#include "fl/codec/adpcm_encoder.h"
#include "fl/math/math.h"
#include "fl/stl/detail/memory_file_handle.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/vector.h"

namespace {

// Growable, seekable sink so header back-patching can be checked.
class VectorFile : public fl::filebuf {
  public:
    fl::vector<fl::u8> mBytes;
    fl::size_t mPosition = 0;
    fl::size_t mCapacity = static_cast<fl::size_t>(-1);
    bool mError = false; // takes every byte, but reports an error
    bool mAppend = false; // like fopen("ab"): every write goes to the end
    bool mSeekFails = false;

    bool is_open() const FL_NO_EXCEPT override { return true; }
    void close() FL_NO_EXCEPT override {}
    fl::size_t read(char *, fl::size_t) FL_NO_EXCEPT override { return 0; }
    fl::size_t write(const char *data, fl::size_t n) FL_NO_EXCEPT override {
        fl::size_t written = 0;
        if (mAppend) {
            mPosition = mBytes.size();
        }
        for (; written < n && mPosition < mCapacity; ++written, ++mPosition) {
            const fl::u8 b = static_cast<fl::u8>(data[written]);
            if (mPosition < mBytes.size()) {
                mBytes[mPosition] = b;
            } else {
                mBytes.push_back(b);
            }
        }
        return written;
    }
    fl::size_t tell() FL_NO_EXCEPT override { return mPosition; }
    bool seek(fl::size_t pos, fl::seek_dir) FL_NO_EXCEPT override {
        if (mSeekFails) {
            return false;
        }
        mPosition = pos;
        return true;
    }
    fl::size_t size() const FL_NO_EXCEPT override { return mBytes.size(); }
    const char *path() const FL_NO_EXCEPT override { return "vector"; }
    bool is_eof() const FL_NO_EXCEPT override { return false; }
    bool has_error() const FL_NO_EXCEPT override { return mError; }
    void clear_error() FL_NO_EXCEPT override {}
    int error_code() const FL_NO_EXCEPT override { return 0; }
    const char *error_message() const FL_NO_EXCEPT override { return ""; }
};

inline fl::u32 le(const fl::vector<fl::u8> &b, fl::size at, int n) {
    fl::u32 v = 0;
    for (int i = 0; i < n; ++i) {
        v |= static_cast<fl::u32>(b[at + i]) << (8 * i);
    }
    return v;
}

// Independent reference decoder, written from the IMA specification.
inline fl::vector<fl::i16> decode(const fl::vector<fl::u8> &wav) {
    static const int kIndex[8] = {-1, -1, -1, -1, 2, 4, 6, 8};
    int steps[89];
    // The IMA table is hard-coded in the encoder; recreate it from known
    // values so that a typo there fails here.
    static const int kSteps[89] = {
        7,     8,     9,     10,    11,    12,    13,    14,    16,    17,
        19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
        50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
        130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
        337,   371,   408,   449,   494,   544,   598,   658,   724,   796,
        876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
        2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
        5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
        15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};
    for (int i = 0; i < 89; ++i) {
        steps[i] = kSteps[i];
    }
    fl::vector<fl::i16> out;
    const fl::size block = le(wav, 32, 2);
    const fl::size total = le(wav, 48, 4);
    for (fl::size at = 60; at + block <= wav.size(); at += block) {
        int pred = static_cast<fl::i16>(le(wav, at, 2));
        int index = wav[at + 2];
        out.push_back(static_cast<fl::i16>(pred));
        for (fl::size i = 4; i < block; ++i) {
            for (int shift = 0; shift <= 4; shift += 4) {
                const int code = (wav[at + i] >> shift) & 15;
                const int step = steps[index];
                int diff = step >> 3;
                if (code & 4) diff += step;
                if (code & 2) diff += step >> 1;
                if (code & 1) diff += step >> 2;
                pred += (code & 8) ? -diff : diff;
                pred = pred > 32767 ? 32767 : (pred < -32768 ? -32768 : pred);
                index += kIndex[code & 7];
                index = index < 0 ? 0 : (index > 88 ? 88 : index);
                out.push_back(static_cast<fl::i16>(pred));
            }
        }
    }
    if (out.size() > total) {
        out.resize(total);
    }
    return out;
}

inline fl::vector<fl::i16> sine(int n, float amplitude) {
    fl::vector<fl::i16> pcm;
    for (int i = 0; i < n; ++i) {
        pcm.push_back(static_cast<fl::i16>(
            amplitude * fl::sinf(6.2831853f * 440.0f * i / 16000.0f)));
    }
    return pcm;
}

} // anonymous namespace

FL_TEST_CASE("ADPCM encoder - WAV header and sizes are correct") {
    auto file = fl::make_shared<VectorFile>();
    fl::AdpcmEncoder enc;
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), file));
    FL_REQUIRE(enc.encode(sine(1600, 8000.0f)));
    FL_REQUIRE(enc.end());

    const auto &b = file->mBytes;
    FL_REQUIRE_GT(b.size(), fl::size(60));
    FL_CHECK_EQ(b[0], 'R');
    FL_CHECK_EQ(b[8], 'W');
    FL_CHECK_EQ(le(b, 4, 4), b.size() - 8);
    FL_CHECK_EQ(le(b, 20, 2), 0x11u); // IMA ADPCM
    FL_CHECK_EQ(le(b, 22, 2), 1u);
    FL_CHECK_EQ(le(b, 24, 4), 16000u);
    FL_CHECK_EQ(le(b, 34, 2), 4u);
    FL_CHECK_EQ(le(b, 48, 4), 1600u); // exact length survives block padding
    FL_CHECK_EQ(le(b, 56, 4), b.size() - 60);
    FL_CHECK_EQ((b.size() - 60) % le(b, 32, 2), 0u);
}

FL_TEST_CASE("ADPCM encoder - audio survives the round trip") {
    const auto pcm = sine(8000, 12000.0f);
    auto file = fl::make_shared<VectorFile>();
    fl::AdpcmEncoder enc;
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), file));
    // Uneven chunks must produce the same stream as one large write.
    fl::size at = 0;
    for (fl::size n = 1; at < pcm.size(); n = (n * 7) % 311 + 1) {
        const fl::size take = fl::min(n, pcm.size() - at);
        FL_REQUIRE(enc.encode(fl::span<const fl::i16>(pcm).subspan(at, take)));
        at += take;
    }
    FL_REQUIRE(enc.end());

    const auto out = decode(file->mBytes);
    FL_REQUIRE_EQ(out.size(), pcm.size());
    double signal = 0, noise = 0;
    for (fl::size i = 0; i < pcm.size(); ++i) {
        const double d = double(out[i]) - pcm[i];
        signal += double(pcm[i]) * pcm[i];
        noise += d * d;
    }
    FL_CHECK_GT(signal, noise * 1000.0); // better than 30 dB
    FL_CHECK_LT(file->mBytes.size(), pcm.size() * 2 * 27 / 100); // about 4:1

    auto once = fl::make_shared<VectorFile>();
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), once));
    FL_REQUIRE(enc.encode(pcm));
    FL_REQUIRE(enc.end());
    FL_CHECK_EQ(once->mBytes, file->mBytes);
}

FL_TEST_CASE("ADPCM encoder - full-scale square wave does not wrap") {
    fl::vector<fl::i16> pcm;
    for (int i = 0; i < 2000; ++i) {
        pcm.push_back((i / 100) % 2 ? 32767 : -32768);
    }
    auto file = fl::make_shared<VectorFile>();
    fl::AdpcmEncoder enc;
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), file));
    FL_REQUIRE(enc.encode(pcm));
    FL_REQUIRE(enc.end());
    const auto out = decode(file->mBytes);
    FL_REQUIRE_EQ(out.size(), pcm.size());
    for (int i = 99; i < 2000; i += 100) { // settled end of each half cycle
        FL_CHECK_EQ(out[i] > 0, pcm[i] > 0);
    }
}

FL_TEST_CASE("ADPCM encoder - a pipe cannot be patched but still records") {
    auto pipe = fl::make_shared<fl::memorybuf>(8192);
    fl::AdpcmEncoder enc;
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), pipe));
    FL_REQUIRE(enc.encode(sine(1600, 8000.0f)));
    FL_CHECK_TRUE(enc.end());
    FL_CHECK_GT(pipe->size(), fl::size(60));
}

FL_TEST_CASE("ADPCM encoder - errors are reported") {
    fl::AdpcmEncoder enc;
    fl::string msg;
    FL_CHECK_FALSE(enc.encode(sine(10, 1.0f)));
    FL_CHECK_FALSE(enc.begin(fl::AudioEncoderConfig(16000, 1), nullptr));
    auto file = fl::make_shared<VectorFile>();
    FL_CHECK_FALSE(enc.begin(fl::AudioEncoderConfig(16000, 2), file));
    FL_CHECK_TRUE(enc.hasError(&msg));
    FL_CHECK_FALSE(msg.empty());
    FL_CHECK_FALSE(enc.begin(fl::AudioEncoderConfig(0, 1), file));

    file->mCapacity = 400; // disk fills up part way
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), file));
    FL_CHECK_FALSE(enc.encode(sine(4000, 8000.0f)));
    FL_CHECK_TRUE(enc.hasError());
    FL_CHECK_FALSE(enc.end());
}

FL_TEST_CASE("ADPCM encoder - a sink that fails to flush is an error") {
    for (bool atEnd : {false, true}) {
        auto file = fl::make_shared<VectorFile>();
        fl::AdpcmEncoder enc;
        FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), file));
        file->mError = !atEnd;
        FL_CHECK_EQ(enc.encode(sine(1600, 8000.0f)), atEnd);
        file->mError = true;
        FL_CHECK_FALSE(enc.end());
        FL_CHECK_TRUE(enc.hasError());
    }
}

FL_TEST_CASE("ADPCM encoder - append mode is reported, not silently broken") {
    auto file = fl::make_shared<VectorFile>();
    file->mAppend = true;
    fl::AdpcmEncoder enc;
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), file));
    FL_REQUIRE(enc.encode(sine(1600, 8000.0f)));
    FL_CHECK_FALSE(enc.end());
    FL_CHECK_TRUE(enc.hasError());
}

FL_TEST_CASE("AdpcmEncoder - a file that can no longer seek is an error") {
    auto file = fl::make_shared<VectorFile>();
    fl::AdpcmEncoder enc;
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), file));
    fl::i16 pcm[100] = {};
    FL_REQUIRE(enc.encode(pcm));
    file->mSeekFails = true; // e.g. the card filled up with bytes unwritten
    FL_CHECK_FALSE(enc.end());
    FL_CHECK_TRUE(enc.hasError());
}

FL_TEST_CASE("AdpcmEncoder - a sink that never could seek is fine") {
    auto sink = fl::make_shared<VectorFile>();
    sink->mSeekFails = true;
    fl::AdpcmEncoder enc;
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(16000, 1), sink));
    fl::i16 pcm[100] = {};
    FL_REQUIRE(enc.encode(pcm));
    FL_CHECK_TRUE(enc.end());
}
