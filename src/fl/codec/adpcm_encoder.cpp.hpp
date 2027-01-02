#include "fl/codec/adpcm_encoder.h"
#include "fl/stl/noexcept.h"

namespace fl {

namespace adpcm_detail {

constexpr fl::u32 kHeaderBytes = 60;
constexpr fl::u32 kUnknownLength = 0xFFFFFFFFu;

static const fl::i16 kSteps[89] = {
    7,     8,     9,     10,    11,    12,    13,    14,    16,    17,
    19,    21,    23,    25,    28,    31,    34,    37,    41,    45,
    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,
    130,   143,   157,   173,   190,   209,   230,   253,   279,   307,
    337,   371,   408,   449,   494,   544,   598,   658,   724,   796,
    876,   963,   1060,  1166,  1282,  1411,  1552,  1707,  1878,  2066,
    2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,
    5894,  6484,  7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899,
    15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767};

static const fl::i8 kIndexStep[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

inline fl::u8 *putLe(fl::u8 *p, fl::u32 value, int bytes) FL_NO_EXCEPT {
    for (int i = 0; i < bytes; ++i) {
        *p++ = static_cast<fl::u8>(value >> (8 * i));
    }
    return p;
}

inline fl::u8 *putTag(fl::u8 *p, const char *tag) FL_NO_EXCEPT {
    for (int i = 0; i < 4; ++i) {
        *p++ = static_cast<fl::u8>(tag[i]);
    }
    return p;
}

} // namespace adpcm_detail

bool AdpcmEncoder::fail(const char *msg) FL_NO_EXCEPT {
    mError = msg;
    mOut.reset();
    return false;
}

bool AdpcmEncoder::hasError(fl::string *msg) const FL_NO_EXCEPT {
    if (msg) {
        *msg = mError;
    }
    return !mError.empty();
}

bool AdpcmEncoder::write(fl::span<const fl::u8> bytes) FL_NO_EXCEPT {
    const fl::size written = mOut->write(
        reinterpret_cast<const char *>(bytes.data()), // ok reinterpret cast
        bytes.size());
    // A buffered sink can take every byte and still fail to flush them.
    return (written == bytes.size() && !mOut->has_error()) ||
           fail("ADPCM: write failed");
}

bool AdpcmEncoder::writeHeader(fl::u32 totalSamples,
                               fl::u32 dataBytes) FL_NO_EXCEPT {
    const fl::u32 samplesPerBlock = (kBlockBytes - kBlockHeaderBytes) * 2 + 1;
    const bool known = dataBytes != adpcm_detail::kUnknownLength;
    fl::u8 h[adpcm_detail::kHeaderBytes];
    fl::u8 *p = h;
    p = adpcm_detail::putTag(p, "RIFF");
    p = adpcm_detail::putLe(p,
                            known ? dataBytes + adpcm_detail::kHeaderBytes - 8
                                  : adpcm_detail::kUnknownLength,
                            4);
    p = adpcm_detail::putTag(p, "WAVE");
    p = adpcm_detail::putTag(p, "fmt ");
    p = adpcm_detail::putLe(p, 20, 4);
    p = adpcm_detail::putLe(p, 0x11, 2); // WAVE_FORMAT_IMA_ADPCM
    p = adpcm_detail::putLe(p, mConfig.channels, 2);
    p = adpcm_detail::putLe(p, mConfig.sampleRate, 4);
    const fl::u64 bytesPerSecond = static_cast<fl::u64>(mConfig.sampleRate) *
                                   kBlockBytes / samplesPerBlock;
    p = adpcm_detail::putLe(p, static_cast<fl::u32>(bytesPerSecond), 4);
    p = adpcm_detail::putLe(p, kBlockBytes, 2);
    p = adpcm_detail::putLe(p, 4, 2); // bits per sample
    p = adpcm_detail::putLe(p, 2, 2); // extra format bytes
    p = adpcm_detail::putLe(p, samplesPerBlock, 2);
    p = adpcm_detail::putTag(p, "fact");
    p = adpcm_detail::putLe(p, 4, 4);
    p = adpcm_detail::putLe(p, totalSamples, 4);
    p = adpcm_detail::putTag(p, "data");
    adpcm_detail::putLe(p, dataBytes, 4);
    return write(h);
}

bool AdpcmEncoder::begin(const AudioEncoderConfig &config,
                         fl::filebuf_ptr out) FL_NO_EXCEPT {
    mError.clear();
    mOut.reset();
    if (!out || !out->is_open()) {
        return fail("ADPCM: output is not open");
    }
    if (config.channels != 1) {
        return fail("ADPCM: only mono is supported");
    }
    if (config.sampleRate == 0) {
        return fail("ADPCM: sample rate must not be zero");
    }
    mConfig = config;
    mOut = out;
    mStart = out->tell();
    mSeekable = out->seek(mStart, seek_dir::beg);
    mTotalSamples = 0;
    mDataBytes = 0;
    mBlockUsed = 0;
    mPredictor = 0;
    mStepIndex = 0;
    mHighNibble = false;
    return writeHeader(adpcm_detail::kUnknownLength,
                       adpcm_detail::kUnknownLength);
}

fl::u8 AdpcmEncoder::encodeNibble(fl::i16 sample) FL_NO_EXCEPT {
    fl::i32 step = adpcm_detail::kSteps[mStepIndex];
    fl::i32 diff = static_cast<fl::i32>(sample) - mPredictor;
    fl::u8 code = 0;
    if (diff < 0) {
        code = 8;
        diff = -diff;
    }
    // Accumulate exactly what a decoder will, so rounding never drifts.
    fl::i32 delta = step >> 3;
    for (fl::u8 bit = 4; bit; bit >>= 1) {
        if (diff >= step) {
            code |= bit;
            diff -= step;
            delta += step;
        }
        step >>= 1;
    }
    mPredictor += (code & 8) ? -delta : delta;
    if (mPredictor > 32767) {
        mPredictor = 32767;
    } else if (mPredictor < -32768) {
        mPredictor = -32768;
    }
    mStepIndex += adpcm_detail::kIndexStep[code & 7];
    if (mStepIndex < 0) {
        mStepIndex = 0;
    } else if (mStepIndex > 88) {
        mStepIndex = 88;
    }
    return code;
}

bool AdpcmEncoder::putSample(fl::i16 sample) FL_NO_EXCEPT {
    if (mBlockUsed == 0) {
        // Each block opens with one uncompressed sample and the step index.
        mPredictor = sample;
        fl::u8 *p = adpcm_detail::putLe(
            mBlock, static_cast<fl::u16>(sample), 2);
        *p++ = static_cast<fl::u8>(mStepIndex);
        *p = 0;
        mBlockUsed = kBlockHeaderBytes;
        mHighNibble = false;
        return true;
    }
    const fl::u8 code = encodeNibble(sample);
    if (!mHighNibble) {
        mBlock[mBlockUsed] = code;
        mHighNibble = true;
        return true;
    }
    mBlock[mBlockUsed++] |= static_cast<fl::u8>(code << 4);
    mHighNibble = false;
    if (mBlockUsed < kBlockBytes) {
        return true;
    }
    mBlockUsed = 0;
    mDataBytes += kBlockBytes;
    return write(mBlock);
}

bool AdpcmEncoder::encode(fl::span<const fl::i16> pcm) FL_NO_EXCEPT {
    if (!mOut) {
        return mError.empty() ? fail("ADPCM: begin() was not called") : false;
    }
    if (pcm.size() >= adpcm_detail::kUnknownLength - mTotalSamples) {
        return fail("ADPCM: too long for a WAV file");
    }
    for (fl::i16 sample : pcm) {
        if (!putSample(sample)) {
            return false;
        }
        ++mTotalSamples;
    }
    return true;
}

bool AdpcmEncoder::end() FL_NO_EXCEPT {
    if (!mOut) {
        return false;
    }
    while (mBlockUsed != 0) {
        // Hold the last level; the fact chunk records the true length.
        if (!putSample(static_cast<fl::i16>(mPredictor))) {
            return false;
        }
    }
    const fl::size finish = mStart + adpcm_detail::kHeaderBytes + mDataBytes;
    if (mSeekable) {
        // Seeking writes out cached data, so this can fail on a full disk.
        if (!mOut->seek(mStart, seek_dir::beg)) {
            return fail("ADPCM: seek failed");
        }
        if (!writeHeader(mTotalSamples, mDataBytes)) {
            return false;
        }
        if (mOut->tell() != mStart + adpcm_detail::kHeaderBytes) {
            // Append mode seeks happily, then writes at the end anyway.
            return fail("ADPCM: open the output for writing, not appending");
        }
        if (!mOut->seek(finish, seek_dir::beg)) {
            return fail("ADPCM: seek failed");
        }
    }
    mOut.reset();
    return true;
}

} // namespace fl
