#pragma once

/// @file fl/codec/adpcm_encoder.h
/// @brief Mono IMA ADPCM encoder that writes a standard .wav file (about 4:1).

#include "fl/codec/iaudio_encoder.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"

namespace fl {

class AdpcmEncoder : public IAudioEncoder {
  public:
    bool begin(const AudioEncoderConfig &config,
               fl::filebuf_ptr out) FL_NO_EXCEPT override;
    bool encode(fl::span<const fl::i16> pcm) FL_NO_EXCEPT override;

    /// Pads the last block and writes the final sizes into the header. A
    /// sink that cannot seek (a socket or pipe) keeps the "unknown length"
    /// header, which most players accept.
    bool end() FL_NO_EXCEPT override;
    bool hasError(fl::string *msg = nullptr) const FL_NO_EXCEPT override;

  private:
    static constexpr fl::u32 kBlockBytes = 256;
    static constexpr fl::u32 kBlockHeaderBytes = 4;

    bool fail(const char *msg) FL_NO_EXCEPT;
    bool write(fl::span<const fl::u8> bytes) FL_NO_EXCEPT;
    bool writeHeader(fl::u32 totalSamples, fl::u32 dataBytes) FL_NO_EXCEPT;
    bool putSample(fl::i16 sample) FL_NO_EXCEPT;
    fl::u8 encodeNibble(fl::i16 sample) FL_NO_EXCEPT;

    fl::filebuf_ptr mOut;
    AudioEncoderConfig mConfig;
    fl::string mError;
    fl::size mStart = 0; // where the header sits in mOut
    bool mSeekable = false;
    fl::u32 mTotalSamples = 0;
    fl::u32 mDataBytes = 0;
    fl::u32 mBlockUsed = 0; // bytes filled in mBlock
    fl::i32 mPredictor = 0;
    fl::i32 mStepIndex = 0;
    bool mHighNibble = false;
    fl::u8 mBlock[kBlockBytes] = {};
};

FASTLED_SHARED_PTR(AdpcmEncoder);

} // namespace fl
