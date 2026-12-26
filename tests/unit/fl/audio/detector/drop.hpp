#include "fl/audio/audio.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/detector/beat.h"
#include "fl/audio/detector/drop.h"
#include "fl/stl/malloc.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/vector.h"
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
    // Bins reuse up to 32 old buffers. Take them all, so that none is left for
    // the detector.
    fl::vector<fl::audio::fft::Bins> taken(32, fl::audio::fft::Bins(16));
    for (auto &bins : taken) {
        fl::audio::fft::FFT().run(fl::span<const fl::i16>(), &bins,
                                  fl::audio::fft::Args(0, 16));
    }
    gRefusedMallocs = 0;
    fl::libc_impl::set_malloc_hook(refuseMalloc);
    detector.update(context);
    fl::audio::fft::Bins bins(16);
    fl::audio::fft::FFT().run(tone, &bins, fl::audio::fft::Args(512, 16));
    fl::libc_impl::set_malloc_hook(nullptr);
    FL_CHECK(bins.raw().empty());
    FL_CHECK_GT(gRefusedMallocs, 0);
}

FL_TEST_CASE("DropDetector and Beat survive an FFT without bins") {
    checkDetectorWithoutBins<fl::audio::detector::DropDetector>();
    checkDetectorWithoutBins<fl::audio::detector::Beat>();
}
