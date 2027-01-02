#include "fl/codec/spooled_encoder.h"
#include "fl/math/math.h"
#include "fl/stl/cstring.h"
#include "fl/stl/chrono.h"
#include "fl/stl/noexcept.h"
#include "platforms/coroutine_runtime.h"
#include "platforms/is_platform.h"

#if defined(FL_IS_ESP32)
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
class SpooledEncoder::Task {
  public:
    static constexpr int kCores = FL_CPU_CORES;
    static constexpr bool kSupported = true;
    Task(fl::function<void()> body, int core, fl::size stackBytes,
         fl::u8 priority) FL_NO_EXCEPT {
        fl::task::CoroutineConfig config;
        config.func = body;
        config.name = "fl_spool";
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
    bool started() const FL_NO_EXCEPT { return mHandle.isRunning(); }

  private:
    fl::task::Handle mHandle;
};
#elif defined(FL_IS_STUB)
// Host coroutines take turns with the main thread, which would deadlock a body
// that waits for audio from it, so use a real thread.
class SpooledEncoder::Task {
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
class SpooledEncoder::Task {
  public:
    static constexpr int kCores = 1;
    static constexpr bool kSupported = false;
    Task(fl::function<void()>, int, fl::size, fl::u8) FL_NO_EXCEPT {}
    bool started() const FL_NO_EXCEPT { return false; }
};
#endif

bool SpooledEncoder::busy(State s) FL_NO_EXCEPT {
    return s == State::Opening || s == State::Running;
}

SpooledEncoder::SpooledEncoder(IAudioEncoderPtr encoder, fl::u32 bufferSamples,
                               fl::u32 chunkSamples) FL_NO_EXCEPT
    : mEncoder(encoder),
      mCapacity(bufferSamples),
      mChunkSamples(chunkSamples) {}

bool SpooledEncoder::fail(const char *msg) FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    mError = msg;
    mState = State::Error;
    mStats.backlogSamples = 0;
    return false;
}

fl::string SpooledEncoder::encoderError() const FL_NO_EXCEPT {
    fl::string msg;
    mEncoder->hasError(&msg);
    return msg.empty() ? fl::string("Spooled: encoder failed") : msg;
}

SpooledEncoder::~SpooledEncoder() FL_NO_EXCEPT { stopTask(); }

bool SpooledEncoder::startTask(int core, fl::size stackBytes,
                               fl::u8 priority) FL_NO_EXCEPT {
    if (!Task::kSupported || mTask || core < -1 ||
        (Task::kCores > 1 && core >= Task::kCores)) {
        return false;
    }
    if (!allocate()) {
        return false;
    }
    {
        fl::unique_lock<fl::mutex> lock(mMutex);
        mStopTask = false;
    }
    mTask = fl::make_unique<Task>([this]() { runTask(); }, core, stackBytes,
                                  priority);
    if (mTask && mTask->started()) {
        return true;
    }
    mTask.reset();
    return false;
}

void SpooledEncoder::runTask() FL_NO_EXCEPT {
    auto &runtime = fl::platforms::ICoroutineRuntime::instance();
    fl::u32 lastRest = fl::millis();
    while (true) {
        {
            fl::unique_lock<fl::mutex> lock(mMutex);
            if (mStopTask) {
                return;
            }
        }
        // Rest when idle, and now and then under load: a core that never
        // idles trips the ESP32 task watchdog.
        if (!step() || fl::millis() - lastRest >= 50) {
            runtime.suspendMainthread(1000);
            lastRest = fl::millis();
        }
    }
}

void SpooledEncoder::stopTask() FL_NO_EXCEPT {
    if (!mTask) {
        return;
    }
    {
        fl::unique_lock<fl::mutex> lock(mMutex);
        mStopTask = true;
    }
    mTask.reset();
}

bool SpooledEncoder::allocate() FL_NO_EXCEPT {
    if (mRing && mChunk.size() == mChunkSamples) {
        return true;
    }
    // fl::size is 16 bits on AVR.
    const fl::u32 maxSamples = sizeof(fl::size) < 4 ? 0x7FFFu : 0x3FFFFFFFu;
    if (mCapacity == 0 || mCapacity > maxSamples || mChunkSamples == 0 ||
        mChunkSamples > maxSamples) {
        return fail("Spooled: bad buffer or chunk size");
    }
    mChunk.resize(mChunkSamples);
    if (!mRing) {
        // No stream is open yet, so encode() is not looking at the ring.
        mRing.reset(PSRamAllocator<fl::i16>::Alloc(mCapacity));
    }
    if (!mRing || mChunk.size() != mChunkSamples) {
        return fail("Spooled: not enough memory");
    }
    return true;
}

bool SpooledEncoder::begin(const AudioEncoderConfig &config,
                           fl::filebuf_ptr out) FL_NO_EXCEPT {
    if (isBusy()) {
        return false;
    }
    if (!mEncoder) {
        return fail("Spooled: no encoder");
    }
    if (!allocate()) {
        return false;
    }
    if (config.channels == 0 || config.channels > mChunkSamples ||
        config.channels > mCapacity) {
        return fail("Spooled: bad channel count");
    }
    {
        fl::unique_lock<fl::mutex> lock(mMutex);
        mError.clear();
        mStats = Stats();
        mTail = 0;
        mChannels = config.channels;
        mInputEnded = false;
        mState = State::Opening;
    }
    if (!mEncoder->begin(config, out)) {
        return fail(encoderError().c_str());
    }
    fl::unique_lock<fl::mutex> lock(mMutex);
    mState = State::Running;
    return true;
}

bool SpooledEncoder::encode(fl::span<const fl::i16> pcm) FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    if (!busy(mState) || mInputEnded) {
        return false;
    }
    const fl::u32 offered = static_cast<fl::u32>(pcm.size());
    // Only ever queue whole frames, or left and right would swap.
    fl::u32 room = mCapacity - mStats.backlogSamples;
    room = offered % mChannels ? 0 : room - room % mChannels;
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

void SpooledEncoder::endInput() FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    mInputEnded = true;
}

bool SpooledEncoder::pump() FL_NO_EXCEPT { return !mTask && step(); }

bool SpooledEncoder::step() FL_NO_EXCEPT {
    fl::u32 count = 0;
    {
        fl::unique_lock<fl::mutex> lock(mMutex);
        if (mState != State::Running) {
            return false;
        }
        count = fl::min(mStats.backlogSamples,
                        mChunkSamples - mChunkSamples % mChannels);
        if (count == 0 && !mInputEnded) {
            return false; // caught up; wait for more audio
        }
        const fl::u32 first = fl::min(count, mCapacity - mTail);
        fl::memcpy(mChunk.data(), mRing.get() + mTail,
                   first * sizeof(fl::i16));
        fl::memcpy(mChunk.data() + first, mRing.get(),
                   (count - first) * sizeof(fl::i16));
        mTail = (mTail + count) % mCapacity;
        mStats.backlogSamples -= count;
    }

    // The slow part runs unlocked, so encode() is never held up by it.
    if (count) {
        if (!mEncoder->encode(fl::span<const fl::i16>(mChunk.data(), count))) {
            const fl::string msg = encoderError();
            mEncoder->end(); // let it release its output
            fail(msg.c_str()); // last: begin() may follow from now on
            return true;
        }
        fl::unique_lock<fl::mutex> lock(mMutex);
        mStats.encodedSamples += count;
        return true;
    }

    if (!mEncoder->end()) {
        fail(encoderError().c_str());
        return true;
    }
    fl::unique_lock<fl::mutex> lock(mMutex);
    mState = State::Done;
    return true;
}

bool SpooledEncoder::end() FL_NO_EXCEPT {
    endInput();
    while (isBusy()) {
        if (!pump()) { // the task is doing it
            fl::platforms::ICoroutineRuntime::instance().suspendMainthread(
                1000);
        }
    }
    fl::unique_lock<fl::mutex> lock(mMutex);
    return mState == State::Done && mStats.droppedSamples == 0;
}

bool SpooledEncoder::isBusy() const FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    return busy(mState);
}

SpooledEncoder::Stats SpooledEncoder::stats() const FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    return mStats;
}

bool SpooledEncoder::hasError(fl::string *msg) const FL_NO_EXCEPT {
    fl::unique_lock<fl::mutex> lock(mMutex);
    if (msg) {
        *msg = mError;
    }
    return mState == State::Error;
}

} // namespace fl
