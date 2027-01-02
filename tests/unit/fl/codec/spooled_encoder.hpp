/// @file spooled_encoder.hpp
/// @brief Unit tests for the non-blocking encoder wrapper

#include "test.h"
#include "fl/codec/adpcm_encoder.h"
#include "fl/codec/spooled_encoder.h"
#include "fl/stl/detail/memory_file_handle.h"
#include "fl/stl/function.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/thread.h"
#include "fl/stl/vector.h"

namespace spooled_encoder_test {

// Keeps the PCM it was handed, so tests can see exactly what was encoded.
class CaptureEncoder : public fl::IAudioEncoder {
  public:
    fl::vector<fl::i16> pcm;
    int ends = 0;
    int failAfter = -1;
    bool failBegin = false;
    bool failEnd = false;
    bool failed = false;
    fl::function<void()> duringBegin; // audio arriving while a file opens

    bool begin(const fl::AudioEncoderConfig &, fl::filebuf_ptr)
        FL_NO_EXCEPT override {
        pcm.clear();
        failed = failBegin;
        if (duringBegin) {
            duringBegin();
        }
        return !failed;
    }
    bool encode(fl::span<const fl::i16> in) FL_NO_EXCEPT override {
        if (failAfter >= 0 && int(pcm.size()) >= failAfter) {
            failed = true;
            return false;
        }
        for (fl::i16 s : in) {
            pcm.push_back(s);
        }
        return true;
    }
    bool end() FL_NO_EXCEPT override {
        ++ends;
        failed = failed || failEnd;
        return !failed;
    }
    bool hasError(fl::string *msg = nullptr) const FL_NO_EXCEPT override {
        if (failed && msg) {
            *msg = "disk full";
        }
        return failed;
    }
};

// 1000 samples per second keeps the arithmetic readable.
inline fl::AudioEncoderConfig mono() { return fl::AudioEncoderConfig(1000, 1); }

// A counter as audio: any gap or reordering is visible.
struct Source {
    int next = 0;
    bool feed(fl::IAudioEncoder &enc, int n) {
        fl::vector<fl::i16> block;
        for (int i = 0; i < n; ++i) {
            block.push_back(static_cast<fl::i16>(next++));
        }
        return enc.encode(block);
    }
};

inline bool contiguous(const fl::vector<fl::i16> &pcm) {
    for (fl::size i = 1; i < pcm.size(); ++i) {
        if (pcm[i] != pcm[i - 1] + 1) {
            return false;
        }
    }
    return true;
}

// Record `samples` with an encoder at speedPercent of real time.
inline void record(fl::SpooledEncoder &enc, Source &src, int samples,
                   int speedPercent) {
    int credit = 0;
    for (int fed = 0; enc.isBusy(); fed += 10) {
        if (fed < samples) {
            src.feed(enc, 10);
        } else {
            enc.endInput();
        }
        credit += speedPercent;
        for (; credit >= 100; credit -= 100) {
            enc.pump();
        }
    }
}

} // namespace spooled_encoder_test

FL_TEST_CASE("SpooledEncoder - is a drop-in for the encoder it wraps") {
    using namespace spooled_encoder_test;
    auto direct = fl::make_shared<fl::memorybuf>(8192);
    auto spooled = fl::make_shared<fl::memorybuf>(8192);
    fl::AdpcmEncoder plain;
    fl::SpooledEncoder wrapped(fl::make_shared<fl::AdpcmEncoder>(), 4000);
    fl::IAudioEncoder *encoders[] = {&plain, &wrapped};
    fl::shared_ptr<fl::memorybuf> files[] = {direct, spooled};
    for (int i = 0; i < 2; ++i) {
        Source src;
        FL_REQUIRE(encoders[i]->begin(mono(), files[i]));
        FL_REQUIRE(src.feed(*encoders[i], 1500));
        FL_REQUIRE(src.feed(*encoders[i], 700));
        FL_REQUIRE(encoders[i]->end());
    }
    FL_REQUIRE_EQ(spooled->size(), direct->size());
    bool same = true;
    while (direct->available()) {
        char a = 0, b = 0;
        direct->read(&a, 1);
        spooled->read(&b, 1);
        same = same && a == b;
    }
    FL_CHECK_TRUE(same);
}

FL_TEST_CASE("SpooledEncoder - lossless at any speed if everything fits") {
    using namespace spooled_encoder_test;
    for (int speed : {1, 10, 50, 94, 100, 300}) {
        auto inner = fl::make_shared<CaptureEncoder>();
        fl::SpooledEncoder enc(inner, 3000, 10);
        Source src;
        FL_REQUIRE(enc.begin(mono(), nullptr));
        record(enc, src, 3000, speed);
        FL_CHECK_FALSE(enc.hasError());
        FL_CHECK_EQ(enc.stats().droppedSamples, 0u);
        FL_CHECK_EQ(inner->pcm.size(), fl::size(3000));
        FL_CHECK(contiguous(inner->pcm));
        FL_CHECK_EQ(inner->ends, 1);
    }
}

FL_TEST_CASE("SpooledEncoder - a small ring keeps up for ring / (1 - speed)") {
    using namespace spooled_encoder_test;
    // 1000 / (1 - 0.5) = 2000 samples: 50% is the limit for this recording.
    for (int speed : {40, 55}) {
        auto inner = fl::make_shared<CaptureEncoder>();
        fl::SpooledEncoder enc(inner, 1000, 10);
        Source src;
        FL_REQUIRE(enc.begin(mono(), nullptr));
        record(enc, src, 2000, speed);
        const auto s = enc.stats();
        FL_CHECK_EQ(s.droppedSamples > 0, speed < 50);
        FL_CHECK_EQ(contiguous(inner->pcm), speed > 50);
        FL_CHECK_EQ(enc.end(), speed > 50);
        // Nothing vanishes unreported, and a loss does not end the stream.
        FL_CHECK_FALSE(enc.hasError());
        FL_CHECK_EQ(s.encodedSamples + s.droppedSamples, 2000u);
        FL_CHECK_EQ(s.encodedSamples, inner->pcm.size());
        FL_CHECK_LE(s.peakBacklogSamples, 1000u);
    }
}

FL_TEST_CASE("SpooledEncoder - reusable, wrapping the ring each time") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    fl::SpooledEncoder enc(inner, 300, 10);
    Source src;
    for (int i = 0; i < 5; ++i) {
        const int first = src.next;
        FL_REQUIRE(enc.begin(mono(), nullptr));
        FL_CHECK_FALSE(enc.begin(mono(), nullptr)); // still busy
        record(enc, src, 500, 60);
        FL_CHECK_EQ(inner->pcm.size(), fl::size(500));
        FL_CHECK_EQ(inner->pcm[0], first);
        FL_CHECK(contiguous(inner->pcm));
    }
}

FL_TEST_CASE("SpooledEncoder - audio arriving while the file opens is kept") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    fl::SpooledEncoder enc(inner, 2000);
    Source src;
    inner->duringBegin = [&]() { src.feed(enc, 300); };
    FL_REQUIRE(enc.begin(mono(), nullptr));
    src.feed(enc, 200);
    FL_REQUIRE(enc.end());
    FL_CHECK_EQ(inner->pcm.size(), fl::size(500));
    FL_CHECK_EQ(inner->pcm[0], 0);
    FL_CHECK(contiguous(inner->pcm));
}

FL_TEST_CASE("SpooledEncoder - endInput finishes without blocking") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    fl::SpooledEncoder enc(inner, 1000, 50);
    Source src;
    FL_REQUIRE(enc.begin(mono(), nullptr));
    FL_CHECK_FALSE(enc.pump()); // nothing queued yet
    FL_CHECK(src.feed(enc, 120));
    enc.endInput();
    FL_CHECK_EQ(inner->pcm.size(), fl::size(0));
    FL_CHECK_FALSE(src.feed(enc, 30)); // too late
    int pumps = 0;
    while (enc.pump()) {
        ++pumps;
    }
    FL_CHECK_EQ(pumps, 4); // 50 + 50 + 20, then the end of the stream
    FL_CHECK_FALSE(enc.isBusy());
    FL_CHECK_EQ(inner->pcm.size(), fl::size(120));
    FL_CHECK(enc.end()); // already finished
}

FL_TEST_CASE("SpooledEncoder - never splits a stereo pair") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    fl::SpooledEncoder enc(inner, 101, 7); // odd on purpose
    fl::vector<fl::i16> block; // left is even, right is odd
    for (int i = 0; i < 60; ++i) {
        block.push_back(static_cast<fl::i16>(i));
    }
    FL_REQUIRE(enc.begin(fl::AudioEncoderConfig(1000, 2), nullptr));
    FL_CHECK(enc.encode(block));
    FL_CHECK_FALSE(enc.encode(block)); // overflows
    enc.pump();
    FL_CHECK_EQ(inner->pcm.size(), fl::size(6));
    FL_CHECK_FALSE(enc.encode(block));
    block.pop_back();
    FL_CHECK_FALSE(enc.encode(block)); // half a frame would swap the channels
    FL_CHECK_FALSE(enc.end()); // audio is missing
    FL_CHECK_FALSE(enc.hasError()); // but the file itself is fine
    bool paired = inner->pcm.size() % 2 == 0;
    for (fl::size i = 0; i < inner->pcm.size(); ++i) {
        paired = paired && (inner->pcm[i] & 1) == int(i & 1);
    }
    FL_CHECK_TRUE(paired);
}

FL_TEST_CASE("SpooledEncoder - encoder failures surface and are recoverable") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    fl::SpooledEncoder enc(inner, 1000, 10);
    Source src;
    fl::string msg;

    inner->failBegin = true;
    FL_CHECK_FALSE(enc.begin(mono(), nullptr));
    FL_CHECK(enc.hasError());
    FL_CHECK_FALSE(enc.isBusy());

    inner->failBegin = false;
    inner->failAfter = 100;
    FL_REQUIRE(enc.begin(mono(), nullptr));
    FL_CHECK_FALSE(enc.hasError());
    record(enc, src, 500, 100);
    FL_CHECK(enc.hasError(&msg));
    FL_CHECK_EQ(msg, fl::string("disk full"));
    FL_CHECK_EQ(inner->ends, 1); // told to release its file
    FL_CHECK_FALSE(src.feed(enc, 10));
    FL_CHECK_FALSE(enc.end());

    inner->failAfter = -1;
    inner->failEnd = true;
    FL_REQUIRE(enc.begin(mono(), nullptr));
    FL_CHECK_FALSE(enc.end());
    FL_CHECK(enc.hasError());
}

FL_TEST_CASE("SpooledEncoder - bad setup is rejected") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    Source src;
    fl::SpooledEncoder unopened(inner, 100);
    FL_CHECK_FALSE(src.feed(unopened, 10));
    FL_CHECK_FALSE(unopened.pump());
    FL_CHECK_FALSE(unopened.end());
    FL_CHECK_FALSE(unopened.begin(fl::AudioEncoderConfig(1000, 0), nullptr));
    fl::SpooledEncoder noEncoder(nullptr, 100);
    FL_CHECK_FALSE(noEncoder.begin(mono(), nullptr));
    fl::SpooledEncoder noBuffer(inner, 0);
    FL_CHECK_FALSE(noBuffer.begin(mono(), nullptr));
    FL_CHECK_FALSE(noBuffer.startTask());
    fl::SpooledEncoder halfFrame(inner, 1); // no room for one stereo pair
    FL_CHECK_FALSE(halfFrame.begin(fl::AudioEncoderConfig(1000, 2), nullptr));
    fl::SpooledEncoder noChunk(inner, 100, 0);
    FL_CHECK_FALSE(noChunk.begin(mono(), nullptr));
}

FL_TEST_CASE("SpooledEncoder - capture and encode on separate threads") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    fl::SpooledEncoder enc(inner, 700, 10);
    Source src;
    FL_REQUIRE(enc.begin(mono(), nullptr));
    fl::thread capture([&]() {
        for (int i = 0; i < 2000; ++i) {
            src.feed(enc, 10);
        }
        enc.endInput();
    });
    while (enc.isBusy()) {
        enc.pump();
    }
    capture.join();
    const auto s = enc.stats();
    FL_CHECK_FALSE(enc.hasError());
    FL_CHECK_EQ(s.encodedSamples + s.droppedSamples, 20000u);
    FL_CHECK_EQ(s.encodedSamples, inner->pcm.size());
    // Audio may be dropped here, but never repeated or reordered.
    bool ordered = true;
    for (fl::size i = 1; i < inner->pcm.size(); ++i) {
        ordered = ordered && inner->pcm[i] > inner->pcm[i - 1];
    }
    FL_CHECK_TRUE(ordered);
}

FL_TEST_CASE("SpooledEncoder - background task, on either core") {
    using namespace spooled_encoder_test;
    for (int core : {-1, 0, 1}) {
        auto inner = fl::make_shared<CaptureEncoder>();
        fl::SpooledEncoder enc(inner, 5000, 10);
        Source src;
        FL_REQUIRE(enc.startTask(core));
        FL_CHECK_FALSE(enc.startTask(core)); // one is enough
        inner->duringBegin = [&]() { // the task must wait for begin()
            src.feed(enc, 100);
            fl::this_thread::sleep_for(fl::chrono::milliseconds(5)); // ok sleep for
        };
        for (int i = 0; i < 3; ++i) { // the task outlives each stream
            const int first = src.next;
            FL_REQUIRE(enc.begin(mono(), nullptr));
            FL_CHECK_FALSE(enc.pump()); // the task's job now
            FL_CHECK(src.feed(enc, 1900));
            FL_CHECK(enc.end());
            FL_CHECK_EQ(inner->pcm.size(), fl::size(2000));
            FL_CHECK_EQ(inner->pcm[0], first);
            FL_CHECK(contiguous(inner->pcm));
        }
    }
}

FL_TEST_CASE("SpooledEncoder - stopping the task keeps the stream intact") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    fl::SpooledEncoder enc(inner, 20000, 10);
    Source src;
    enc.stopTask(); // harmless
    FL_REQUIRE(enc.begin(mono(), nullptr));
    FL_REQUIRE(src.feed(enc, 20000));
    for (int i = 0; i < 5; ++i) {
        FL_REQUIRE(enc.startTask());
        enc.stopTask();
    }
    FL_CHECK(enc.end()); // finished by this thread
    FL_CHECK_EQ(inner->pcm.size(), fl::size(20000));
    FL_CHECK(contiguous(inner->pcm));
}

FL_TEST_CASE("SpooledEncoder - a core that does not exist is refused") {
    using namespace spooled_encoder_test;
    fl::SpooledEncoder enc(fl::make_shared<CaptureEncoder>(), 100);
    FL_CHECK_FALSE(enc.startTask(2)); // cores are 0 and 1
    FL_CHECK_FALSE(enc.startTask(-2));
}

FL_TEST_CASE("SpooledEncoder - destroyed while its task is busy") {
    using namespace spooled_encoder_test;
    auto inner = fl::make_shared<CaptureEncoder>();
    {
        fl::SpooledEncoder enc(inner, 20000, 10);
        Source src;
        FL_REQUIRE(enc.startTask(0));
        FL_REQUIRE(enc.begin(mono(), nullptr));
        src.feed(enc, 20000);
    }
    FL_CHECK(contiguous(inner->pcm));
}
