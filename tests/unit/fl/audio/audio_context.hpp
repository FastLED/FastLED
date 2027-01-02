// Unit tests for audio::Context

#include "fl/audio/audio.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/fft/fft.h"
#include "fl/stl/int.h"
#include "fl/stl/malloc.h"
#include "fl/math/math.h"
#include "fl/math/math.h"
#include "fl/stl/span.h"
#include "fl/stl/vector.h"
#include "tests/unit/fl/audio/test_helpers.h"
#include "test_malloc_budget.h"

using namespace fl;

namespace {

static audio::Sample makeSineAudioSample(float freq, fl::u32 timestamp) {
    fl::vector<fl::i16> data;
    data.reserve(512);
    for (int i = 0; i < 512; ++i) {
        float phase = 2.0f * FL_M_PI * freq * i / 44100.0f;
        data.push_back(static_cast<fl::i16>(16000.0f * fl::sinf(phase)));
    }
    return audio::Sample(data, timestamp);
}

} // anonymous namespace

FL_TEST_CASE("audio::Context - basic accessors") {
    audio::Sample sample = makeSineAudioSample(440.0f, 5000);
    audio::Context ctx(sample);
    FL_CHECK_EQ(ctx.getTimestamp(), 5000u);
    FL_CHECK_GT(ctx.getRMS(), 0.0f);
    // A 440Hz sine at 44100 Hz has ~20 zero crossings per 512 samples.
    // ZCF = crossings / samples ≈ 0.04. Verify it's in a meaningful range.
    float zcf = ctx.getZCF();
    FL_CHECK_GT(zcf, 0.01f);
    FL_CHECK_LT(zcf, 0.15f);
    FL_CHECK_EQ(ctx.getPCM().size(), 512u);
    FL_CHECK_EQ(ctx.getSampleRate(), 44100);
}

FL_TEST_CASE("audio::Context - lazy audio::fft::FFT computation") {
    audio::Sample sample = makeSineAudioSample(1000.0f, 1000);
    audio::Context ctx(sample);
    FL_CHECK_FALSE(ctx.hasFFT());
    auto binsPtr = ctx.getFFT(16);
    const audio::fft::Bins& bins = *binsPtr;
    FL_CHECK(ctx.hasFFT());
    FL_CHECK_GT(bins.raw().size(), 0u);

    // The input is a 1kHz sine wave with amplitude 16000 (Q15 scale).
    // The audio::fft::FFT should contain meaningful energy, not just zeros.
    float maxBin = 0.0f;
    for (fl::size i = 0; i < bins.raw().size(); i++) {
        if (bins.raw()[i] > maxBin) {
            maxBin = bins.raw()[i];
        }
    }
    // With a strong 1kHz sine input, the peak audio::fft::FFT bin should have
    // significant energy (well above noise floor)
    FL_CHECK_GT(maxBin, 100.0f);
}

FL_TEST_CASE("audio::Context - audio::fft::FFT history") {
    audio::Sample sample1 = makeSineAudioSample(440.0f, 1000);
    audio::Context ctx(sample1);
    auto fft1 = ctx.getFFT(16);  // Retain shared_ptr so weak cache is alive for setSample

    // Initialize history tracking BEFORE calling setSample
    ctx.setFFTHistoryDepth(4);
    FL_CHECK(ctx.hasFFTHistory());

    // setSample pushes the current audio::fft::FFT into history (locks weak_ptr)
    audio::Sample sample2 = makeSineAudioSample(880.0f, 2000);
    ctx.setSample(sample2);
    auto fft2 = ctx.getFFT(16);  // Retain for next setSample

    audio::Sample sample3 = makeSineAudioSample(1200.0f, 3000);
    ctx.setSample(sample3);
    ctx.getFFT(16);  // Compute audio::fft::FFT for third sample

    const auto& history = ctx.getFFTHistory();
    FL_CHECK_EQ(history.size(), 2u);  // Two FFTs were pushed via setSample
}

FL_TEST_CASE("audio::Context - getHistoricalFFT") {
    audio::Sample sample1 = makeSineAudioSample(440.0f, 1000);
    audio::Context ctx(sample1);
    auto fft1 = ctx.getFFT(16);  // Retain so setSample can lock weak_ptr

    // Initialize history tracking before pushing samples
    ctx.setFFTHistoryDepth(4);

    // Push sample1's audio::fft::FFT into history via setSample
    audio::Sample sample2 = makeSineAudioSample(880.0f, 2000);
    ctx.setSample(sample2);
    ctx.getFFT(16);

    // Index 0 = most recent in history (sample1's audio::fft::FFT)
    const audio::fft::Bins* recent = ctx.getHistoricalFFT(0);
    FL_CHECK(recent != nullptr);

    // Index 1 = no second entry yet, should be null
    const audio::fft::Bins* prev = ctx.getHistoricalFFT(1);
    FL_CHECK(prev == nullptr);
}

FL_TEST_CASE("audio::Context - clearCache resets audio::fft::FFT state") {
    audio::Sample sample = makeSineAudioSample(440.0f, 1000);
    audio::Context ctx(sample);
    ctx.getFFT(16);
    FL_CHECK(ctx.hasFFT());
    ctx.clearCache();
    FL_CHECK_FALSE(ctx.hasFFT());
}

FL_TEST_CASE("audio::Context - setSampleRate round-trip") {
    audio::Sample sample = makeSineAudioSample(440.0f, 1000);
    audio::Context ctx(sample);
    FL_CHECK_EQ(ctx.getSampleRate(), 44100);
    ctx.setSampleRate(22050);
    FL_CHECK_EQ(ctx.getSampleRate(), 22050);
}

FL_TEST_CASE("audio::Context - setSample updates state") {
    audio::Sample sample1 = makeSineAudioSample(440.0f, 1000);
    audio::Context ctx(sample1);
    FL_CHECK_EQ(ctx.getTimestamp(), 1000u);

    audio::Sample sample2 = makeSineAudioSample(880.0f, 2000);
    ctx.setSample(sample2);
    FL_CHECK_EQ(ctx.getTimestamp(), 2000u);
}

FL_TEST_CASE("audio::Context - new sample produces fresh audio::fft::FFT data") {
    audio::Sample sample1 = makeSineAudioSample(440.0f, 1000);
    audio::Context ctx(sample1);

    // Get audio::fft::FFT for first sample, capture a bin value, then release
    float firstMaxBin;
    {
        auto fft1 = ctx.getFFT(16);
        firstMaxBin = 0.0f;
        for (fl::size i = 0; i < fft1->raw().size(); i++) {
            if (fft1->raw()[i] > firstMaxBin) firstMaxBin = fft1->raw()[i];
        }
    }

    // New sample with different frequency
    audio::Sample sample2 = makeSineAudioSample(2000.0f, 2000);
    ctx.setSample(sample2);

    // This should recycle the bins but populate with NEW data
    auto fft2 = ctx.getFFT(16);
    FL_CHECK_GT(fft2->raw().size(), 0u);

    // Verify it has valid data (non-zero energy)
    float secondMaxBin = 0.0f;
    for (fl::size i = 0; i < fft2->raw().size(); i++) {
        if (fft2->raw()[i] > secondMaxBin) secondMaxBin = fft2->raw()[i];
    }
    FL_CHECK_GT(secondMaxBin, 100.0f);
}

FL_TEST_CASE("audio::Context - silence flag") {
    audio::Sample sample = makeSineAudioSample(440.0f, 1000);
    audio::Context ctx(sample);

    // Default: no silence claim until pipeline populates the flag.
    FL_CHECK_FALSE(ctx.isSilent());

    // Pipeline owner (Processor/Reactive) sets it after NFT update.
    ctx.setSilent(true);
    FL_CHECK(ctx.isSilent());

    // Next frame — setSample() must reset the flag so a stale claim can't
    // survive a frame where NFT is disabled or the pipeline forgot to populate.
    audio::Sample sample2 = makeSineAudioSample(880.0f, 2000);
    ctx.setSample(sample2);
    FL_CHECK_FALSE(ctx.isSilent());

    // And re-populating works after setSample.
    ctx.setSilent(true);
    FL_CHECK(ctx.isSilent());
}

namespace {

// Both kinds of transform, and the chroma, against runs that share nothing.
void checkMatchesFreshContext(audio::Context& context, const audio::Sample& sample) {
    using audio::fft::Mode;
    audio::Context fresh(sample);
    fresh.setSampleRate(context.getSampleRate());
    for (Mode mode : {Mode::LOG_REBIN, Mode::CQ_NAIVE}) {
        auto got = context.getFFT16(mode);
        auto want = fresh.getFFT16(mode);
        FL_REQUIRE_EQ(got->raw().size(), want->raw().size());
        for (fl::size i = 0; i < want->raw().size(); ++i) {
            FL_CHECK_EQ(got->raw()[i], want->raw()[i]);
            FL_CHECK_EQ(got->linear()[i], want->linear()[i]);
        }
    }
    for (int i = 0; i < 12; ++i) {
        FL_CHECK_EQ(context.getChroma()[i], fresh.getChroma()[i]);
    }
}

} // anonymous namespace

FL_TEST_CASE("audio::Context - a reused buffer is a new block") {
    audio::Sample sample = makeSineAudioSample(440.0f, 0);
    audio::Context context(sample);
    checkMatchesFreshContext(context, sample);
    const fl::i16* before = context.getPCM().data();
    const float loud = context.getFFT16()->raw()[5];
    sample.applyGain(0.25f); // same address, new content
    context.setSample(sample);
    FL_REQUIRE(context.getPCM().data() == before);
    FL_CHECK_NE(context.getFFT16()->raw()[5], loud);
    checkMatchesFreshContext(context, sample);
}

FL_TEST_CASE("audio::Context - a new sample rate changes the bins at once") {
    const audio::Sample sample = makeSineAudioSample(2000.0f, 0);
    audio::Context context(sample);
    checkMatchesFreshContext(context, sample);
    for (int rate : {22050, 48000, 44100}) {
        context.setSampleRate(rate); // same block
        checkMatchesFreshContext(context, sample);
    }
}

FL_TEST_CASE("audio::Context - a copy and its original do not disturb each other") {
    const audio::Sample first = makeSineAudioSample(440.0f, 0);
    const audio::Sample second = makeSineAudioSample(3000.0f, 12);
    const audio::Sample third = makeSineAudioSample(1000.0f, 24);
    audio::Context context(first);
    checkMatchesFreshContext(context, first);
    context.setSample(second); // leaves bins to recycle, which the copy gets too
    audio::Context copy(context);
    auto held = copy.getFFT16();
    checkMatchesFreshContext(context, second);
    checkMatchesFreshContext(copy, second);
    copy.setSample(third);
    checkMatchesFreshContext(copy, third);
    checkMatchesFreshContext(context, second);
    context = copy;
    context.setSample(first);
    checkMatchesFreshContext(context, first);
    checkMatchesFreshContext(copy, third);
}

// getFFT() calls on one block share its transforms. Every band layout the
// detectors ask for must still match a run of its own, in any order and after
// the block changes.
FL_TEST_CASE("audio::Context - shared transforms give the same bins") {
    using audio::fft::Args;
    using audio::fft::Mode;
    using audio::fft::Window;
    struct Layout {
        int bands;
        float fmin;
        float fmax;
        Mode mode;
        Window window;
    };
    const Layout layouts[] = {
        {16, 90.0f, 14080.0f, Mode::LOG_REBIN, Window::BLACKMAN_HARRIS},
        {16, 30.0f, 14080.0f, Mode::CQ_NAIVE, Window::BLACKMAN_HARRIS},
        {3, 20.0f, 11025.0f, Mode::AUTO, Window::BLACKMAN_HARRIS},
        {64, 100.0f, 10000.0f, Mode::AUTO, Window::BLACKMAN_HARRIS},
        {64, 200.0f, 3500.0f, Mode::AUTO, Window::BLACKMAN_HARRIS},
        {32, 90.0f, 14080.0f, Mode::AUTO, Window::HANNING},
        {16, 174.6f, 4698.3f, Mode::AUTO, Window::BLACKMAN_HARRIS},
        {32, 90.0f, 14080.0f, Mode::AUTO, Window::BLACKMAN_HARRIS},
        {16, 90.0f, 14080.0f, Mode::CQ_NAIVE, Window::BLACKMAN_HARRIS},
        {64, 30.0f, 14080.0f, Mode::CQ_OCTAVE, Window::BLACKMAN_HARRIS},
        {16, 90.0f, 5120.0f, Mode::AUTO, Window::BLACKMAN_HARRIS},
    };
    auto context = fl::make_shared<audio::Context>(makeSineAudioSample(440.0f, 0));
    for (int block = 0; block < 4; ++block) {
        // The third block is shorter: the transform length changes too.
        const audio::Sample sample =
            fl::audio::test::makeSample(200.0f * (block * 3 + 1), block * 12, 12000.0f,
                                        block == 2 ? 256 : 512);
        context->setSample(sample);
        for (const Layout& l : layouts) {
            auto shared = context->getFFT(l.bands, l.fmin, l.fmax, l.mode, l.window);
            audio::fft::Bins alone(l.bands);
            audio::fft::FFT().run(sample.pcm(), &alone,
                                  Args(sample.size(), l.bands, l.fmin, l.fmax,
                                       44100, l.mode, l.window));
            FL_REQUIRE_EQ(shared->raw().size(), alone.raw().size());
            FL_REQUIRE_EQ(shared->linear().size(), alone.linear().size());
            for (fl::size i = 0; i < alone.raw().size(); ++i) {
                FL_CHECK_EQ(shared->raw()[i], alone.raw()[i]);
            }
            for (fl::size i = 0; i < alone.linear().size(); ++i) {
                FL_CHECK_EQ(shared->linear()[i], alone.linear()[i]);
            }
        }
    }
}

FL_TEST_CASE("audio::Context - chroma follows the block") {
    audio::Context context(makeSineAudioSample(440.0f, 0));
    for (float freq : {3000.0f, 6000.0f, 1000.0f}) {
        context.setSample(makeSineAudioSample(freq, 0));
        auto fft = context.getFFT(32);
        float expected[12] = {};
        const float width = (fft->linearFmax() - fft->linearFmin()) / 32.0f;
        for (int i = 0; i < 32; ++i) {
            const float f = fft->linearFmin() + (i + 0.5f) * width;
            const float note = 69.0f + 12.0f * (fl::logf(f / 440.0f) / fl::logf(2.0f));
            expected[static_cast<int>(note + 0.5f) % 12] += fft->linear()[i];
        }
        for (int pass = 0; pass < 2; ++pass) {
            for (int i = 0; i < 12; ++i) {
                FL_CHECK_EQ(context.getChroma()[i], expected[i]);
            }
        }
    }
}

FL_TEST_CASE("audio::Context - chroma of a computed FFT needs no memory") {
    const audio::Sample sample = makeSineAudioSample(3000.0f, 0);
    audio::Context reference(sample);
    const auto expected = reference.getChroma();
    audio::Context context(sample);
    context.getFFT(32);
    {
        fl::audio::test::FullHeap heap;
        context.getChroma();
        FL_CHECK_EQ(heap.refusals(), 0);
    }
    float total = 0.0f;
    for (int i = 0; i < 12; ++i) {
        FL_CHECK_EQ(context.getChroma()[i], expected[i]);
        total += expected[i];
    }
    FL_CHECK_GT(total, 0.0f);
}

FL_TEST_CASE("audio::Context - an FFT result without memory has no bins") {
    audio::Context context(makeSineAudioSample(1000.0f, 0));
    fl::libc_impl::set_malloc_hook([](size_t) { return false; });
    const auto none = context.getFFT(16);
    const audio::BandEnergy energy = context.getBandEnergy();
    const float chroma = context.getChroma()[0];
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_REQUIRE(none);
    FL_CHECK(none->raw().empty());
    FL_CHECK(none->linear().empty());
    FL_CHECK_EQ(energy.bass, 0.0f);
    FL_CHECK_EQ(chroma, 0.0f);

    // Not cached: the next call computes it.
    const auto fft = context.getFFT(16);
    FL_REQUIRE_EQ(fft->raw().size(), 16u);
    float total = 0.0f;
    for (float bin : fft->raw()) {
        total += bin;
    }
    FL_CHECK_GT(total, 0.0f);
    total = 0.0f;
    for (float pitchClass : context.getChroma()) {
        total += pitchClass;
    }
    FL_CHECK_GT(total, 0.0f);
}

FL_TEST_CASE("audio::Context returns uncached bins when the cache index cannot grow #5941") {
    const audio::Sample sample = audio::test::makeSample(440.0f, 0);
    bool sawUncached = false;
    for (int allowed = 0; allowed < 128; ++allowed) {
        audio::Context context(sample);
        fl::shared_ptr<const fl::audio::fft::Bins> bins;
        bool refused;
        {
            fl_test::MallocBudget budget(allowed);
            bins = context.getFFT(16);
            refused = budget.refused();
        }
        FL_REQUIRE(bins);
        if (refused && !context.hasFFT() && bins->linear().size() > 0) {
            sawUncached = true;
        }
        // With memory back, the result is cached and reused.
        auto again = context.getFFT(16);
        FL_CHECK(again.get() == context.getFFT(16).get());
        if (!refused) break;
    }
    FL_CHECK(sawUncached);
}
