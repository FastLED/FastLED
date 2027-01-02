#pragma once

/// @file fl/codec/iaudio_encoder.h
/// @brief Interface for streaming audio encoders; the counterpart to IDecoder.

#include "fl/fs/file_handle.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"
#include "fl/stl/string.h"

namespace fl {

struct AudioEncoderConfig {
    fl::u32 sampleRate = 16000; // Hz
    fl::u8 channels = 1;

    AudioEncoderConfig() FL_NO_EXCEPT = default;
    AudioEncoderConfig(fl::u32 rate, fl::u8 ch) FL_NO_EXCEPT : sampleRate(rate),
                                                               channels(ch) {}
};

/// PCM goes in, encoded bytes come out of `out`.
///
/// An encoder may be slower than real time. Wrap it in SpooledEncoder when the
/// caller, such as a microphone task, cannot wait. Call all methods from one
/// thread unless the implementation says otherwise.
class IAudioEncoder {
  public:
    virtual ~IAudioEncoder() FL_NO_EXCEPT = default;

    /// Start a new stream. Reusable: begin() may follow end(). On failure,
    /// release `out`; end() is not called.
    virtual bool begin(const AudioEncoderConfig &config,
                       fl::filebuf_ptr out) FL_NO_EXCEPT = 0;

    /// Encode samples, interleaved when there are two channels. Any amount, as
    /// long as it is a multiple of the channel count.
    virtual bool encode(fl::span<const fl::i16> pcm) FL_NO_EXCEPT = 0;

    /// Flush buffered samples and finish the stream. Does not close `out`.
    /// Returns false when any part of the stream could not be written. Also
    /// called after encode() fails, to release `out`.
    virtual bool end() FL_NO_EXCEPT = 0;

    virtual bool hasError(fl::string *msg = nullptr) const FL_NO_EXCEPT = 0;
};

FASTLED_SHARED_PTR(IAudioEncoder);

} // namespace fl
