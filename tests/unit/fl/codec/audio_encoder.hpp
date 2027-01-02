/// @file audio_encoder.hpp
/// @brief Unit tests for the non-blocking encoder wrapper

#include "test.h"
#include "fl/codec/adpcm_encoder.h"
#include "fl/codec/audio_encoder.h"
#include "fl/stl/detail/memory_file_handle.h"
#include "fl/stl/function.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/thread.h"
#include "fl/stl/vector.h"

namespace {

// Keeps the PCM it was handed, so tests can see exactly what was encoded.
class CaptureEncoder : public fl::IAudioEncoder {
  public:
    fl::vector<fl::i16> pcm;
    int ends = 0;
    int failAfter = -1;
    fl::atomic<bool> hold{false};
    fl::atomic<bool> encoding{false};
    bool overlapped = false; // end() ran during encode()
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
        encoding.store(true);
        while (hold.load()) { // as slow as an SD card can be
            fl::this_thread::sleep_for(fl::chrono::milliseconds(1)); // ok sleep for
        }
        for (fl::i16 s : in) {
            pcm.push_back(s);
        }
        encoding.store(false);
        return true;
    }
    bool end() FL_NO_EXCEPT override {
        ++ends;
        overlapped = overlapped || encoding.load();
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
inline fl::AudioEncoder::Config settings(fl::shared_ptr<CaptureEncoder> codec,
                                         fl::u32 bufferMs = 1000) {
    fl::AudioEncoder::Config c;
    c.sampleRate = 1000;
    c.codec = codec;
    c.bufferMs = bufferMs;
    return c;
}

// A counter as audio: any gap or reordering is visible.
struct Source {
    int next = 0;
    template <typename Encoder> bool feed(Encoder &enc, int n) {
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

// Storage that only finds out on close that the last bytes did not fit.
class LateFailure : public fl::memorybuf {
  public:
    bool mClosed = false;
    LateFailure() FL_NO_EXCEPT : fl::memorybuf(8192) {}
    void close() FL_NO_EXCEPT override { mClosed = true; }
    bool has_error() const FL_NO_EXCEPT override { return mClosed; }
};

} // anonymous namespace

FL_TEST_CASE("AudioEncoder - the default records the same ADPCM as the codec") {
    fl::vector<fl::i16> audio;
    for (int i = 0; i < 2200; ++i) {
        audio.push_back(static_cast<fl::i16>((i * 977) % 20000 - 10000));
    }
    for (bool background : {true, false}) {
        auto direct = fl::make_shared<fl::memorybuf>(8192);
        fl::AdpcmEncoder codec;
        FL_REQUIRE(codec.begin(fl::AudioEncoderConfig(16000, 1), direct));
        FL_REQUIRE(codec.encode(audio));
        FL_REQUIRE(codec.end());
        auto out = fl::make_shared<fl::memorybuf>(8192);
        fl::AudioEncoder enc;
        fl::AudioEncoder::Config c;
        c.background = background;
        c.closeWhenDone = false; // closing a memorybuf empties it
        FL_REQUIRE(enc.begin(c, out));
        FL_REQUIRE(enc.encode(audio));
        FL_REQUIRE(enc.wait());
        FL_REQUIRE_EQ(out->size(), direct->size());
        bool same = true;
        while (direct->available()) {
            char a = 0, b = 0;
            direct->read(&a, 1);
            out->read(&b, 1);
            same = same && a == b;
        }
        FL_CHECK_TRUE(same);
    }
}

FL_TEST_CASE("AudioEncoder - a stuck codec holds up neither encode nor end") {
    auto codec = fl::make_shared<CaptureEncoder>();
    fl::AudioEncoder enc;
    Source src;
    FL_REQUIRE(enc.begin(settings(codec, 2000), nullptr));
    codec->hold.store(true);
    for (int i = 0; i < 150; ++i) {
        FL_CHECK_TRUE(src.feed(enc, 10));
    }
    enc.end();
    FL_CHECK_FALSE(src.feed(enc, 10)); // too late
    FL_CHECK_TRUE(enc.isBusy());
    FL_CHECK_EQ(codec->ends, 0);
    codec->hold.store(false);
    FL_CHECK_TRUE(enc.wait());
    FL_CHECK_FALSE(enc.isBusy());
    FL_CHECK_EQ(codec->pcm.size(), fl::size(1500));
    FL_CHECK_TRUE(contiguous(codec->pcm));
    FL_CHECK_EQ(codec->ends, 1);
    FL_CHECK_EQ(enc.stats().encodedSamples, 1500u);
}

FL_TEST_CASE("AudioEncoder - a full buffer drops audio and says so") {
    auto codec = fl::make_shared<CaptureEncoder>();
    fl::AudioEncoder enc;
    Source src;
    FL_REQUIRE(enc.begin(settings(codec, 500), nullptr));
    codec->hold.store(true);
    int refused = 0;
    for (int i = 0; i < 200; ++i) {
        refused += src.feed(enc, 10) ? 0 : 1;
    }
    FL_CHECK_GT(refused, 0);
    codec->hold.store(false);
    FL_CHECK_FALSE(enc.wait()); // audio is missing
    FL_CHECK_FALSE(enc.hasError()); // but the file itself is fine
    const auto s = enc.stats();
    FL_CHECK_EQ(s.encodedSamples + s.droppedSamples, 2000u);
    FL_CHECK_EQ(s.encodedSamples, codec->pcm.size());
    FL_CHECK_EQ(s.peakBacklogSamples, 500u);
    FL_CHECK_EQ(s.backlogSamples, 0u);
}

FL_TEST_CASE("AudioEncoder - reusable on either CPU, or without a task") {
    auto codec = fl::make_shared<CaptureEncoder>();
    fl::AudioEncoder enc;
    Source src;
    for (int core : {-1, 0, 1, 1, 0}) {
        for (bool background : {true, false}) {
            auto c = settings(codec, 700);
            c.core = core;
            c.background = background;
            const int first = src.next;
            FL_REQUIRE(enc.begin(c, nullptr));
            FL_CHECK_FALSE(enc.begin(c, nullptr)); // still recording
            FL_CHECK_TRUE(src.feed(enc, 400));
            FL_CHECK_TRUE(src.feed(enc, 300));
            FL_CHECK_TRUE(enc.wait());
            FL_REQUIRE_EQ(codec->pcm.size(), fl::size(700));
            FL_CHECK_EQ(codec->pcm[0], first);
            FL_CHECK_TRUE(contiguous(codec->pcm));
        }
    }
}

FL_TEST_CASE("AudioEncoder - audio arriving while the file opens is kept") {
    auto codec = fl::make_shared<CaptureEncoder>();
    fl::AudioEncoder enc;
    Source src;
    codec->duringBegin = [&]() { src.feed(enc, 300); };
    FL_REQUIRE(enc.begin(settings(codec), nullptr));
    src.feed(enc, 200);
    FL_REQUIRE(enc.wait());
    FL_REQUIRE_EQ(codec->pcm.size(), fl::size(500));
    FL_CHECK_EQ(codec->pcm[0], 0);
    FL_CHECK_TRUE(contiguous(codec->pcm));
}

FL_TEST_CASE("AudioEncoder - never splits a stereo pair") {
    fl::vector<fl::i16> block; // left is even, right is odd
    for (int i = 0; i < 60; ++i) {
        block.push_back(static_cast<fl::i16>(i));
    }
    for (bool background : {true, false}) {
        auto codec = fl::make_shared<CaptureEncoder>();
        fl::AudioEncoder enc;
        auto c = settings(codec, 51); // 51 pairs
        c.channels = 2;
        c.background = background;
        FL_REQUIRE(enc.begin(c, nullptr));
        codec->hold.store(background);
        for (int i = 0; i < 20; ++i) {
            enc.encode(block);
        }
        codec->hold.store(false);
        block.pop_back();
        FL_CHECK_FALSE(enc.encode(block)); // half a pair
        block.push_back(59);
        FL_CHECK_FALSE(enc.wait());
        bool paired = codec->pcm.size() % 2 == 0;
        for (fl::size i = 0; i < codec->pcm.size(); ++i) {
            paired = paired && (codec->pcm[i] & 1) == int(i & 1);
        }
        FL_CHECK_TRUE(paired);
    }
}

FL_TEST_CASE("AudioEncoder - codec failures surface and are recoverable") {
    for (bool background : {true, false}) {
        auto codec = fl::make_shared<CaptureEncoder>();
        fl::AudioEncoder enc;
        auto c = settings(codec);
        c.background = background;
        Source src;
        fl::string msg;

        codec->failBegin = true;
        FL_CHECK_FALSE(enc.begin(c, nullptr));
        FL_CHECK_TRUE(enc.hasError());
        FL_CHECK_FALSE(enc.isBusy());

        codec->failBegin = false;
        codec->failAfter = 1;
        FL_REQUIRE(enc.begin(c, nullptr));
        FL_CHECK_FALSE(enc.hasError());
        for (int i = 0; i < 5; ++i) {
            src.feed(enc, 300); // more than one chunk
        }
        FL_CHECK_FALSE(enc.wait());
        FL_CHECK_TRUE(enc.hasError(&msg));
        FL_CHECK_EQ(msg, fl::string("disk full"));
        FL_CHECK_EQ(codec->ends, 1); // told to release its file
        FL_CHECK_FALSE(src.feed(enc, 10));

        codec->failAfter = -1;
        codec->failEnd = true;
        FL_REQUIRE(enc.begin(c, nullptr));
        FL_CHECK_FALSE(enc.wait());
        FL_CHECK_TRUE(enc.hasError());

        codec->failEnd = false;
        FL_REQUIRE(enc.begin(c, nullptr));
        FL_CHECK_TRUE(enc.wait());
    }
}

FL_TEST_CASE("AudioEncoder - bad settings are rejected") {
    auto codec = fl::make_shared<CaptureEncoder>();
    Source src;
    fl::AudioEncoder enc;
    FL_CHECK_FALSE(src.feed(enc, 10)); // nothing is open
    enc.end();
    FL_CHECK_FALSE(enc.wait());
    auto c = settings(codec);
    c.channels = 0;
    FL_CHECK_FALSE(enc.begin(c, nullptr));
    c = settings(codec, 0); // no buffer
    FL_CHECK_FALSE(enc.begin(c, nullptr));
    for (int core : {-2, 2}) { // cores are 0 and 1
        c = settings(codec);
        c.core = core;
        FL_CHECK_FALSE(enc.begin(c, nullptr));
        FL_CHECK_TRUE(enc.hasError());
    }
    FL_CHECK_TRUE(enc.begin(settings(codec), nullptr));
}

FL_TEST_CASE("AudioEncoder - destroying it finishes the file") {
    auto codec = fl::make_shared<CaptureEncoder>();
    {
        fl::AudioEncoder enc;
        Source src;
        FL_REQUIRE(enc.begin(settings(codec, 20000), nullptr));
        FL_REQUIRE(src.feed(enc, 20000));
    }
    FL_CHECK_EQ(codec->pcm.size(), fl::size(20000));
    FL_CHECK_TRUE(contiguous(codec->pcm));
    FL_CHECK_EQ(codec->ends, 1);
}

FL_TEST_CASE("AudioEncoder - capture from another thread") {
    auto codec = fl::make_shared<CaptureEncoder>();
    fl::AudioEncoder enc;
    Source src;
    FL_REQUIRE(enc.begin(settings(codec, 700), nullptr));
    fl::thread capture([&]() {
        for (int i = 0; i < 2000; ++i) {
            src.feed(enc, 10);
        }
    });
    capture.join();
    enc.wait();
    const auto s = enc.stats();
    FL_CHECK_FALSE(enc.hasError());
    FL_CHECK_EQ(s.encodedSamples + s.droppedSamples, 20000u);
    FL_CHECK_EQ(s.encodedSamples, codec->pcm.size());
    // Audio may be dropped here, but never repeated or reordered.
    bool ordered = true;
    for (fl::size i = 1; i < codec->pcm.size(); ++i) {
        ordered = ordered && codec->pcm[i] > codec->pcm[i - 1];
    }
    FL_CHECK_TRUE(ordered);
}

FL_TEST_CASE("AudioEncoder - without a task, end() waits for encode()") {
    auto codec = fl::make_shared<CaptureEncoder>();
    fl::AudioEncoder enc;
    auto c = settings(codec);
    c.background = false;
    FL_REQUIRE(enc.begin(c, nullptr));
    codec->hold.store(true);
    Source source;
    fl::thread capture([&]() { source.feed(enc, 10); });
    while (!codec->encoding.load()) {
        fl::this_thread::sleep_for(fl::chrono::milliseconds(1)); // ok sleep for
    }
    fl::atomic<bool> ending{false};
    fl::thread owner([&]() {
        ending.store(true);
        enc.end();
    });
    while (!ending.load()) {
        fl::this_thread::sleep_for(fl::chrono::milliseconds(1)); // ok sleep for
    }
    fl::this_thread::sleep_for(fl::chrono::milliseconds(20)); // ok sleep for
    codec->hold.store(false);
    capture.join();
    owner.join();
    FL_CHECK_FALSE(codec->overlapped);
    FL_CHECK_EQ(codec->ends, 1);
    FL_CHECK_TRUE(enc.wait());
    FL_CHECK_EQ(enc.stats().encodedSamples, 10u);
}

FL_TEST_CASE("AudioEncoder - reports data lost when the file is closed") {
    for (bool background : {true, false}) {
        for (bool close : {true, false}) {
            auto file = fl::make_shared<LateFailure>();
            fl::AudioEncoder enc;
            fl::AudioEncoder::Config c;
            c.background = background;
            c.closeWhenDone = close;
            FL_REQUIRE(enc.begin(c, file));
            Source source;
            FL_REQUIRE(source.feed(enc, 100));
            FL_CHECK_EQ(enc.wait(), !close);
            FL_CHECK_EQ(enc.hasError(), close);
            FL_CHECK_EQ(file->mClosed, close);
        }
    }
}
