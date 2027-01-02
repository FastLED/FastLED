#pragma once

/// @file fl/codec/spooled_encoder.h
/// @brief Wraps any audio encoder so that encode() never waits for it.
///
/// encode() copies samples into a ring (PSRAM when the board has it) and
/// returns. The wrapped encoder works through them in its own task, which can
/// be given to either CPU core. That rides out slow SD card writes, and
/// encoders slower than real time:
///
///     SpooledEncoder enc(make_shared<AdpcmEncoder>(), 5 * 16000);
///     enc.startTask(0);           // first core; loop() runs on the second
///
///     enc.begin(config, file);
///     enc.encode(samples);        // as often as you like; returns at once
///     enc.endInput();             // enough; the task finishes the file
///     if (!enc.isBusy()) { ... }  // the file is complete, or hasError()
///
/// Without a task (most chips other than ESP32), call pump() from loop().
///
/// A ring that holds the whole recording is lossless at any encoder speed.
/// Otherwise an encoder running at a fraction `s` of real time can keep up for
/// ring / (1 - s) samples. stats().droppedSamples says whether it did.

#include "fl/codec/iaudio_encoder.h"
#include "fl/stl/allocator.h"
#include "fl/stl/mutex.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/span.h"
#include "fl/stl/stdint.h"
#include "fl/stl/string.h"
#include "fl/stl/unique_ptr.h"
#include "fl/stl/vector.h"

namespace fl {

class SpooledEncoder : public IAudioEncoder {
  public:
    struct Stats {
        fl::u32 backlogSamples = 0;     // waiting to be encoded
        fl::u32 peakBacklogSamples = 0; // worst case this stream
        fl::u32 encodedSamples = 0;
        fl::u32 droppedSamples = 0; // lost because the ring was full
    };

    /// @param encoder does the real work. Do not use it directly while this
    ///                object is busy.
    /// @param bufferSamples ring size, two bytes each
    /// @param chunkSamples most samples encoded by one pump()
    SpooledEncoder(IAudioEncoderPtr encoder, fl::u32 bufferSamples,
                   fl::u32 chunkSamples = 256) FL_NO_EXCEPT;
    /// Stops the task. A stream that is still busy is left unfinished.
    ~SpooledEncoder() FL_NO_EXCEPT override;
    SpooledEncoder(const SpooledEncoder &) FL_NO_EXCEPT = delete;
    SpooledEncoder &operator=(const SpooledEncoder &) FL_NO_EXCEPT = delete;

    /// Allocate the buffers now. startTask() and begin() do this if needed,
    /// but clearing a large ring takes time, and until it is done encode()
    /// refuses audio. Call once before recording if the first samples matter.
    bool allocate() FL_NO_EXCEPT;

    /// @name Background task
    /// @{
    /// Encode in a task from now on, for this stream and later ones.
    /// @param core 0 for the first CPU core, 1 for the second, -1 for either.
    ///             Ignored by chips with one core.
    /// @param stackBytes what the wrapped encoder and the file system need
    /// @param priority 1 is the priority of the Arduino loop()
    /// @returns false if the core does not exist, a task is already running,
    ///          memory ran out, or tasks are not supported here (call pump()
    ///          yourself then).
    bool startTask(int core = -1, fl::size stackBytes = 8192,
                   fl::u8 priority = 1) FL_NO_EXCEPT;
    /// Waits for the chunk being encoded, then ends the task. An open stream
    /// stays open: pump() it, or start another task.
    void stopTask() FL_NO_EXCEPT;
    /// @}

    /// @name Control side: call these, and the two above, from one thread.
    /// @{
    /// Audio is accepted as soon as this is called, even if `out` opens slowly.
    /// False while an earlier stream is still busy.
    bool begin(const AudioEncoderConfig &config,
               fl::filebuf_ptr out) FL_NO_EXCEPT override;
    /// Encode one chunk, or finish the stream after endInput(). Returns true
    /// if it did something. Does nothing while a task is doing this.
    bool pump() FL_NO_EXCEPT;
    /// Encode everything that is left and finish the stream. This one waits
    /// for the encoder; use endInput() to avoid that. False if the stream
    /// failed or any audio was dropped.
    bool end() FL_NO_EXCEPT override;
    /// @}

    /// @name Capture side: may be another thread, but not an interrupt handler.
    /// @{
    /// Queue samples. False if some were dropped, or no stream is open. The
    /// end of a block is dropped when the ring is full, and all of it when it
    /// is not a multiple of the channel count. Later audio is still accepted.
    bool encode(fl::span<const fl::i16> pcm) FL_NO_EXCEPT override;
    /// No more audio is coming. Returns at once; pump() does the rest.
    void endInput() FL_NO_EXCEPT;
    /// @}

    /// True from begin() until the stream is finished or has failed.
    bool isBusy() const FL_NO_EXCEPT;
    Stats stats() const FL_NO_EXCEPT;
    bool hasError(fl::string *msg = nullptr) const FL_NO_EXCEPT override;

  private:
    enum class State : fl::u8 {
        Idle,
        Opening, // queueing audio while the wrapped encoder starts
        Running,
        Done,
        Error,
    };
    class Task; // the platform's way to run runTask()

    static bool busy(State s) FL_NO_EXCEPT {
        return s == State::Opening || s == State::Running;
    }
    bool fail(const char *msg) FL_NO_EXCEPT;
    fl::string encoderError() const FL_NO_EXCEPT;
    bool step() FL_NO_EXCEPT;
    void runTask() FL_NO_EXCEPT;

    const IAudioEncoderPtr mEncoder;
    const fl::u32 mCapacity;
    const fl::u32 mChunkSamples;
    fl::vector<fl::i16> mChunk; // used by whoever calls step()
    fl::unique_ptr<Task> mTask;

    mutable fl::mutex mMutex; // guards everything below
    fl::unique_ptr<fl::i16[], PSRamDeleter<fl::i16>> mRing;
    fl::string mError;
    Stats mStats;
    fl::u32 mTail = 0; // oldest sample; the count is mStats.backlogSamples
    fl::u8 mChannels = 1;
    State mState = State::Idle;
    bool mInputEnded = false;
    bool mStopTask = false;
};

FASTLED_SHARED_PTR(SpooledEncoder);

} // namespace fl
