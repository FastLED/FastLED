#include "fl/audio/audio.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/detector/backbeat.h"
#include "fl/audio/detector/beat.h"
#include "fl/audio/detector/buildup.h"
#include "fl/audio/detector/chord.h"
#include "fl/audio/detector/downbeat.h"
#include "fl/audio/detector/drop.h"
#include "fl/audio/detector/equalizer.h"
#include "fl/audio/detector/frequency_bands.h"
#include "fl/audio/detector/key.h"
#include "fl/audio/detector/mood_analyzer.h"
#include "fl/audio/detector/percussion.h"
#include "fl/audio/detector/tempo_analyzer.h"
#include "fl/audio/detector/transient.h"
#include "fl/audio/detector/vibe.h"
#include "fl/audio/detector/vocal.h"
#include "fl/stl/malloc.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/vector.h"
#include "tests/unit/fl/audio/test_helpers.h"
#include "test.h"

namespace {
int gRefusedMallocs = 0;
bool refuseMalloc(size_t) FL_NO_EXCEPT {
    ++gRefusedMallocs;
    return false;
}
} // namespace

template <typename Detector> void checkDetectorWithoutBins() {
    const fl::vector<fl::i16> tone(512, 1000);
    auto context = fl::make_shared<fl::audio::Context>(fl::audio::Sample(tone, 0));
    Detector detector;
    gRefusedMallocs = 0;
    fl::libc_impl::set_malloc_hook(refuseMalloc);
    detector.update(context);
    fl::audio::fft::Bins bins(16);
    fl::audio::fft::FFT().run(tone, &bins, fl::audio::fft::Args(512, 16));
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK(bins.raw().empty());
    FL_CHECK_GT(gRefusedMallocs, 0);
}

// Bins reuse up to 32 old buffers. Takes them all, so that none is left for a
// detector.
fl::vector<fl::audio::fft::Bins> takeSpareBuffers() {
    fl::vector<fl::audio::fft::Bins> taken(32, fl::audio::fft::Bins(16));
    for (auto &bins : taken) {
        fl::audio::fft::FFT().run(fl::span<const fl::i16>(), &bins,
                                  fl::audio::fft::Args(0, 16));
    }
    return taken;
}

FL_TEST_CASE("every detector survives an FFT without bins") {
    using namespace fl::audio::detector;
    const auto taken = takeSpareBuffers();
    checkDetectorWithoutBins<Backbeat>();
    checkDetectorWithoutBins<Beat>();
    checkDetectorWithoutBins<BuildupDetector>();
    checkDetectorWithoutBins<ChordDetector>();
    checkDetectorWithoutBins<Downbeat>();
    checkDetectorWithoutBins<DropDetector>();
    checkDetectorWithoutBins<EqualizerDetector>();
    checkDetectorWithoutBins<FrequencyBands>();
    checkDetectorWithoutBins<KeyDetector>();
    checkDetectorWithoutBins<MoodAnalyzer>();
    checkDetectorWithoutBins<Percussion>();
    checkDetectorWithoutBins<TempoAnalyzer>();
    checkDetectorWithoutBins<Transient>();
    checkDetectorWithoutBins<Vibe>();
    checkDetectorWithoutBins<Vocal>();
}

FL_TEST_CASE("Backbeat and Downbeat survive a beat without bins") {
    using namespace fl::audio;
    // They only look at the FFT on a beat, so this one comes from outside.
    auto beat = fl::make_shared<detector::Beat>();
    const auto kick = fl::make_shared<Context>(fl::audio::test::makeSample(100.0f, 1000));
    beat->update(kick);
    FL_REQUIRE(beat->isBeat());
    detector::Backbeat backbeat(beat);
    detector::Downbeat downbeat(beat);
    int beats = 0;
    downbeat.onMeasureBeat.add([&beats](fl::u8) { ++beats; });
    backbeat.update(kick);
    const float strength = backbeat.getStrength();

    const auto context = fl::make_shared<Context>(fl::audio::test::makeSample(100.0f, 1500));
    const auto taken = takeSpareBuffers();
    fl::libc_impl::set_malloc_hook(refuseMalloc);
    backbeat.update(context);
    downbeat.update(context);
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK_FALSE(context->hasFFT());
    FL_CHECK_FALSE(backbeat.isBackbeat());
    FL_CHECK_LT(backbeat.getStrength(), strength); // it did look at the bins
    downbeat.fireCallbacks();
    FL_CHECK_EQ(beats, 1); // the beat still counts
}
