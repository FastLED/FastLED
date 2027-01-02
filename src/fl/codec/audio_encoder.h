#pragma once

/// @file fl/codec/audio_encoder.h
/// @brief Records audio to a file without holding up the caller.
///
///     fl::AudioEncoder enc;
///     fl::AudioEncoder::Config config;
///     config.sampleRate = 16000;
///     config.core = 0;            // optional: which CPU does the work
///
///     enc.begin(config, file);
///     enc.encode(samples);        // as often as you like; returns at once
///     enc.end();                  // returns at once; the file gets finished
///     if (!enc.isBusy()) { ... }  // the file is complete, or hasError()
///
/// encode() copies samples into a buffer (PSRAM when the board has it) and a
/// background task runs the codec. That rides out slow SD card writes, and
/// codecs slower than real time. A codec running at a fraction `s` of real
/// time keeps up for bufferMs / (1 - s); stats().droppedSamples says whether
/// it did.
///
/// Chips without background tasks (most other than ESP32) have no buffer:
/// there encode() runs the codec itself. The same sketch works on both.

#include "fl/codec/iaudio_encoder.h"
#include "fl/stl/allocator.h"
#include "fl/stl/mutex.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"
#include "fl/stl/string.h"
#include "fl/stl/unique_ptr.h"

namespace fl {

class AudioEncoder {
  public:
    struct Config {
        fl::u32 sampleRate = 16000; // Hz
        fl::u8 channels = 1;
        IAudioEncoderPtr codec; // null for IMA ADPCM in a WAV file

        /// False makes encode() run the codec itself on every chip.
        bool background = true;
        fl::u32 bufferMs = 1000; // audio that can wait for the codec
        int core = -1;           // 0 or 1 to pick a CPU, -1 for either
        fl::u8 priority = 1;     // 1 is the priority of the Arduino loop()
        fl::size stackBytes = 8192; // for the codec and the file system

        /// Close the file at the end, in the background too. Storage may only
        /// notice then that the last bytes did not fit. Set false to keep
        /// using it: a memorybuf, for one, is emptied by closing.
        bool closeWhenDone = true;
    };

    struct Stats {
        fl::u32 backlogSamples = 0;     // waiting for the codec
        fl::u32 peakBacklogSamples = 0; // worst case this recording
        fl::u32 encodedSamples = 0;
        fl::u32 droppedSamples = 0; // lost because the buffer was full
    };

    AudioEncoder() FL_NO_EXCEPT;
    /// Finishes the file first, so this can wait for the codec.
    ~AudioEncoder() FL_NO_EXCEPT;
    AudioEncoder(const AudioEncoder &) FL_NO_EXCEPT = delete;
    AudioEncoder &operator=(const AudioEncoder &) FL_NO_EXCEPT = delete;

    /// Start a recording. This one does wait for the codec to write its
    /// header. False, with the reason in hasError(), if that fails, the
    /// settings are bad or memory runs out; also false while still busy.
    bool begin(const Config &config, fl::filebuf_ptr out) FL_NO_EXCEPT;

    /// Queue samples, interleaved if stereo. May be called from another thread
    /// than the rest, but not from an interrupt handler. False if no recording
    /// is open or some samples were lost: the end of a block that does not
    /// fit, or all of one that is not a multiple of the channel count. Later
    /// audio is still accepted.
    bool encode(fl::span<const fl::i16> pcm) FL_NO_EXCEPT;

    /// No more audio is coming. What is queued is still encoded, then the file
    /// is finished.
    void end() FL_NO_EXCEPT;

    /// end(), then wait for the file. True if it is complete: nothing failed
    /// and nothing was dropped.
    bool wait() FL_NO_EXCEPT;

    /// True from begin() until the file is finished or has failed.
    bool isBusy() const FL_NO_EXCEPT;
    Stats stats() const FL_NO_EXCEPT;
    bool hasError(fl::string *msg = nullptr) const FL_NO_EXCEPT;

  private:
    enum class State : fl::u8 {
        Idle,
        Opening, // queueing audio while the codec starts
        Running,
        Done,
        Error,
    };
    class Task; // the platform's way to run runTask()

    static constexpr fl::u32 kChunkSamples = 256;

    static bool busy(State s) FL_NO_EXCEPT;
    bool fail(const char *msg) FL_NO_EXCEPT;
    bool failCodec() FL_NO_EXCEPT;
    bool allocate(const Config &config) FL_NO_EXCEPT;
    bool encodeNow(fl::span<const fl::i16> pcm) FL_NO_EXCEPT;
    void finish() FL_NO_EXCEPT;
    bool step() FL_NO_EXCEPT;
    void runTask() FL_NO_EXCEPT;

    IAudioEncoderPtr mCodec;
    fl::filebuf_ptr mFile; // to close at the end, or null
    fl::unique_ptr<Task> mTask; // null when encode() runs the codec
    fl::mutex mCodecMutex; // taken first; for codec calls without a task
    fl::i16 mChunk[kChunkSamples] = {}; // used by the task

    mutable fl::mutex mMutex; // guards everything below
    fl::unique_ptr<fl::i16[], PSRamDeleter<fl::i16>> mRing;
    fl::u32 mCapacity = 0; // of mRing, in samples
    fl::string mError;
    Stats mStats;
    fl::u32 mTail = 0; // oldest sample; the count is mStats.backlogSamples
    fl::u8 mChannels = 1;
    State mState = State::Idle;
    bool mBackground = false; // only begin() changes it
    bool mInputEnded = false;
};

} // namespace fl
