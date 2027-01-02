#include "fl/codec/audio_encoder.h"
#include "fl/codec/adpcm_encoder.h"
#include "fl/math/math.h"
#include "fl/stl/cstring.h"
#include "fl/stl/chrono.h"
#include "fl/stl/noexcept.h"
#include "platforms/coroutine_runtime.h"
#include "platforms/is_platform.h"

#if defined(FL_IS_ESP32)
#include "fl/stl/atomic.h"
#include "fl/task/task.h"
// FL_CPU_CORES is defined here and has no top-level header.
// IWYU pragma: begin_keep
#include "platforms/esp/32/feature_flags/enabled.h" // ok platform headers
// IWYU pragma: end_keep
#elif defined(FL_IS_STUB)
#include "fl/stl/thread.h"
#endif

namespace fl {

// One of these per platform. The destructor waits for the body to return, so a
// task is never killed inside a file write or while it holds the mutex.
#if defined(FL_IS_ESP32)
class AudioEncoder::Task {
  public:
    static constexpr int kCores = FL_CPU_CORES;
    static constexpr bool kSupported = true;
    Task(fl::function<void()> body, int core, fl::size stackBytes,
         fl::u8 priority) FL_NO_EXCEPT {
        fl::task::CoroutineConfig config;
        config.func = [this, body]() {
            mRan.store(true);
            body();
        };
        config.name = "fl_audio_enc";
        config.stack_size = stackBytes;
        config.priority = priority;
        if (core >= 0) {
            config.core_id = core;
        }
        mHandle = fl::task::coroutine(config);
    }
    ~Task() FL_NO_EXCEPT {
        while (mHandle.isRunning()) {
            fl::platforms::ICoroutineRuntime::instance().suspendMainthread(
                1000);
        }
        mHandle.stop();
    }
    // It may have finished already, if the codec failed at once.
    bool started() const FL_NO_EXCEPT {
        return mHandle.isRunning() || mRan.load();
    }

  private:
    fl::atomic<bool> mRan{false};
    fl::task::Handle mHandle;
};
#elif defined(FL_IS_STUB)
// Host coroutines take turns with the main thread, which would deadlock a body
// that waits for audio from it, so use a real thread.
class AudioEncoder::Task {
  public:
    static constexpr int kCores = 2;
    static constexpr bool kSupported = FASTLED_MULTITHREADED != 0;
    Task(fl::function<void()> body, int, fl::size, fl::u8) FL_NO_EXCEPT
        : mThread(body) {}
    ~Task() FL_NO_EXCEPT { mThread.join(); }
    bool started() const FL_NO_EXCEPT { return true; }

  private:
    fl::thread mThread;
};
#else
class AudioEncoder::Task {
  public:
    static constexpr int kCores = 1;
    static constexpr bool kSupported = false;
    Task(fl::function<void()>, int, fl::size, fl::u8) FL_NO_EXCEPT {}
    bool started() const FL_NO_EXCEPT { return false; }
};
#endif

AudioEncoder::AudioEncoder() FL_NO_EXCEPT = default;

AudioEncoder::~AudioEncoder() FL_NO_EXCEPT { wait(); }

bool AudioEncoder::busy(State s) FL_NO_EXCEPT {
    return s == State::Opening || s == State::Running;
}

bool AudioEncoder::fail(const char *msg) FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    mError = msg;
    mState = State::Error;
    mStats.backlogSamples = 0;
    return false;
}

bool AudioEncoder::failCodec() FL_NO_EXCEPT {
    fl::string msg;
    mCodec->hasError(&msg);
    return fail(msg.empty() ? "Audio encoder: codec failed" : msg.c_str());
}

bool AudioEncoder::allocate(const Config &config) FL_NO_EXCEPT {
    // fl::size is 16 bits on AVR.
    const fl::u64 maxSamples = sizeof(fl::size) < 4 ? 0x7FFFu : 0x3FFFFFFFu;
    const fl::u64 frames =
        static_cast<fl::u64>(config.sampleRate) * config.bufferMs / 1000;
    const fl::u64 samples = frames * config.channels;
    if (samples == 0 || samples > maxSamples) {
        return fail("Audio encoder: bad buffer size");
    }
    if (mRing && mCapacity == samples) {
        return true;
    }
    // No recording is open, so encode() is not looking at the ring.
    mRing.reset();
    mCapacity = static_cast<fl::u32>(samples);
    mRing.reset(PSRamAllocator<fl::i16>::Alloc(mCapacity));
    return mRing || fail("Audio encoder: not enough memory");
}

bool AudioEncoder::begin(const Config &config,
                         fl::filebuf_ptr out) FL_NO_EXCEPT {
    if (isBusy()) {
        return false;
    }
    mTask.reset(); // the last recording's, already done
    const bool background = config.background && Task::kSupported;
    if (config.channels == 0) {
        return fail("Audio encoder: bad channel count");
    }
    if (background) {
        if (config.core < -1 ||
            (Task::kCores > 1 && config.core >= Task::kCores)) {
            return fail("Audio encoder: no such CPU core");
        }
        if (!allocate(config)) {
            return false;
        }
    }
    mCodec = config.codec ? config.codec
                          : IAudioEncoderPtr(fl::make_shared<AdpcmEncoder>());
    if (!mCodec) {
        return fail("Audio encoder: not enough memory");
    }
    {
        fl::unique_lock<fl::mutex> lock(mMutex);
        mError.clear();
        mStats = Stats();
        mTail = 0;
        mChannels = config.channels;
        mInputEnded = false;
        mBackground = background;
        // Without a ring there is nowhere to keep audio until the codec is up.
        mState = background ? State::Opening : State::Idle;
    }
    if (!mCodec->begin(AudioEncoderConfig(config.sampleRate, config.channels),
                       out)) {
        return failCodec();
    }
    mFile = config.closeWhenDone ? out : fl::filebuf_ptr();
    {
        fl::unique_lock<fl::mutex> lock(mMutex);
        mState = State::Running;
    }
    if (background) {
        mTask = fl::make_unique<Task>([this]() { runTask(); }, config.core,
                                      config.stackBytes, config.priority);
        if (!mTask || !mTask->started()) {
            mTask.reset();
            mCodec->end();
            mFile.reset();
            return fail("Audio encoder: not enough memory for the task");
        }
    }
    return true;
}

bool AudioEncoder::encode(fl::span<const fl::i16> pcm) FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    if (!mBackground) {
        lock.unlock();
        return encodeNow(pcm);
    }
    if (!busy(mState) || mInputEnded) {
        return false;
    }
    const fl::u32 offered = static_cast<fl::u32>(pcm.size());
    // Only ever queue whole frames, or left and right would swap. The ring
    // holds whole frames too.
    const fl::u32 room =
        offered % mChannels ? 0 : mCapacity - mStats.backlogSamples;
    const fl::u32 count = fl::min(offered, room);
    if (count) {
        const fl::u32 head = (mTail + mStats.backlogSamples) % mCapacity;
        const fl::u32 first = fl::min(count, mCapacity - head);
        fl::memcpy(mRing.get() + head, pcm.data(), first * sizeof(fl::i16));
        fl::memcpy(mRing.get(), pcm.data() + first,
                   (count - first) * sizeof(fl::i16));
        mStats.backlogSamples += count;
        mStats.peakBacklogSamples =
            fl::max(mStats.peakBacklogSamples, mStats.backlogSamples);
    }
    mStats.droppedSamples += offered - count;
    return count == offered;
}

bool AudioEncoder::encodeNow(fl::span<const fl::i16> pcm) FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> codec(mCodecMutex);
    {
        fl::unique_lock<fl::mutex> lock(mMutex);
        if (mState != State::Running) {
            return false;
        }
        if (pcm.size() % mChannels) {
            mStats.droppedSamples += static_cast<fl::u32>(pcm.size());
            return false;
        }
    }
    if (!mCodec->encode(pcm)) {
        mCodec->end(); // let it release its output
        mFile.reset();
        return failCodec();
    }
    fl::unique_lock<fl::mutex> lock(mMutex);
    mStats.encodedSamples += static_cast<fl::u32>(pcm.size());
    return true;
}

void AudioEncoder::finish() FL_NO_EXCEPT {
    const bool encoded = mCodec->end();
    const fl::filebuf_ptr file = fl::move(mFile);
    if (!encoded) {
        failCodec();
        return;
    }
    if (file) {
        file->close();
        if (file->has_error()) {
            fail("Audio encoder: could not save the end of the file");
            return;
        }
    }
    fl::unique_lock<fl::mutex> lock(mMutex);
    mState = State::Done;
}

// Encodes one chunk, or finishes the file. False if there is nothing to do yet.
bool AudioEncoder::step() FL_NO_EXCEPT {
    fl::u32 count = 0;
    {
        fl::unique_lock<fl::mutex> lock(mMutex);
        count = fl::min(mStats.backlogSamples,
                        kChunkSamples - kChunkSamples % mChannels);
        if (count == 0 && !mInputEnded) {
            return false; // caught up; wait for more audio
        }
        const fl::u32 first = fl::min(count, mCapacity - mTail);
        fl::memcpy(mChunk, mRing.get() + mTail, first * sizeof(fl::i16));
        fl::memcpy(mChunk + first, mRing.get(),
                   (count - first) * sizeof(fl::i16));
        mTail = (mTail + count) % mCapacity;
        mStats.backlogSamples -= count;
    }

    // The slow part runs unlocked, so encode() is never held up by it.
    if (count == 0) {
        finish();
    } else if (mCodec->encode(fl::span<const fl::i16>(mChunk, count))) {
        fl::unique_lock<fl::mutex> lock(mMutex);
        mStats.encodedSamples += count;
    } else {
        mCodec->end(); // let it release its output
        mFile.reset();
        failCodec();
    }
    return true;
}

void AudioEncoder::runTask() FL_NO_EXCEPT {
    auto &runtime = fl::platforms::ICoroutineRuntime::instance();
    fl::u32 lastRest = fl::millis();
    while (isBusy()) {
        // Rest when idle, and now and then under load: a core that never
        // idles trips the ESP32 task watchdog.
        if (!step() || fl::millis() - lastRest >= 50) {
            runtime.suspendMainthread(1000);
            lastRest = fl::millis();
        }
    }
}

void AudioEncoder::end() FL_NO_EXCEPT {
    if (!mBackground) {
        // encode() may still be running on another thread.
        fl::unique_lock<fl::mutex> codec(mCodecMutex);
        if (isBusy()) {
            finish();
        }
        return;
    }
    fl::unique_lock<fl::mutex> lock(mMutex);
    mInputEnded = true;
}

bool AudioEncoder::wait() FL_NO_EXCEPT {
    end();
    while (isBusy()) {
        fl::platforms::ICoroutineRuntime::instance().suspendMainthread(1000);
    }
    mTask.reset(); // gives its stack back
    fl::unique_lock<fl::mutex> lock(mMutex);
    return mState == State::Done && mStats.droppedSamples == 0;
}

bool AudioEncoder::isBusy() const FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    return busy(mState);
}

AudioEncoder::Stats AudioEncoder::stats() const FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    return mStats;
}

bool AudioEncoder::hasError(fl::string *msg) const FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    if (msg) {
        *msg = mError;
    }
    return mState == State::Error;
}

} // namespace fl
