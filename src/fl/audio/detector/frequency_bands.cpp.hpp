#include "fl/audio/detector/frequency_bands.h"
#include "fl/audio/audio_context.h"
#include "fl/audio/fft/fft.h"
#include "fl/math/math.h"
#include "fl/stl/noexcept.h"

namespace fl {
namespace audio {
namespace detector {

// Diagnostic FFT counter. Deliberately a plain constant-initialized static,
// NOT a fl::Singleton -- see the rationale on `sVibeFFTCount` in vibe.cpp.hpp
// and FastLED#3486.
// FL_LINT_ALLOW_GLOBAL(constant-initialized POD scalar -- already elidable under -fdata-sections; Singleton wrapping is a net size regression and loses constant-initialization. See FastLED#3486.)
static int sFrequencyBandsFFTCount = 0;
int FrequencyBands::getPrivateFFTCount() FL_NO_EXCEPT { return sFrequencyBandsFFTCount; }
void FrequencyBands::resetPrivateFFTCount() FL_NO_EXCEPT { sFrequencyBandsFFTCount = 0; }

namespace {
// Number of fft::FFT bins — higher count gives better frequency resolution
// and cleaner band separation. With 64 bins, the CQ kernel provides
// good frequency isolation for all three bands (bass, mid, treble).
constexpr int kNumBands = 64;

// fft::FFT frequency range covering bass through treble.
// Range [100, 10000] covers the bass (20-250), mid (250-4000), and treble
// (4000-20000) ranges with good CQ kernel resolution. The ratio of 100x
// keeps the highest-frequency kernel window large enough for the 512-sample
// fft::FFT (N_window = 512 / (10000/100) = 5 samples minimum).
constexpr float kFFTMinFreq = 100.0f;
constexpr float kFFTMaxFreq = 10000.0f;

} // namespace

FrequencyBands::FrequencyBands()
    FL_NO_EXCEPT : mBass(0.0f)
    , mMid(0.0f)
    , mTreble(0.0f)
    , mBassMin(20.0f)
    , mBassMax(250.0f)
    , mMidMin(250.0f)
    , mMidMax(4000.0f)
    , mTrebleMin(4000.0f)
    , mTrebleMax(20000.0f)
{}

FrequencyBands::~FrequencyBands() FL_NO_EXCEPT = default;

void FrequencyBands::update(shared_ptr<Context> context) FL_NO_EXCEPT {
    // Use sample rate from context if available
    mSampleRate = context->getSampleRate();

    // Use shared master fft::FFT via context (downsampled to our config)
    mRetainedFFT = context->getFFT(kNumBands, kFFTMinFreq, kFFTMaxFreq);
    const fft::Bins& fftBins = *mRetainedFFT;
    sFrequencyBandsFFTCount++;  // Diagnostic counter (no private fft::FFT anymore)

    span<const i16> pcm = context->getPCM();

    // Calculate energy for each band using fractional bin overlap
    updateBinEdges(fftBins, kFFTMinFreq, kFFTMaxFreq);
    float bassEnergy = calculateBandEnergy(fftBins, mBassMin, mBassMax);
    float midEnergy = calculateBandEnergy(fftBins, mMidMin, mMidMax);
    float trebleEnergy = calculateBandEnergy(fftBins, mTrebleMin, mTrebleMax);

    // Compute dt from actual audio buffer duration: pcmSize / sampleRate
    const float dt = computeAudioDt(pcm.size(), mSampleRate);
    mBass = mBassSmoother.update(bassEnergy, dt);
    mMid = mMidSmoother.update(midEnergy, dt);
    mTreble = mTrebleSmoother.update(trebleEnergy, dt);

    // Per-band normalization — mirrors EnergyAnalyzer pattern
    auto normalizeBand = [](float val, AttackDecayFilter<float>& filter,
                            float frameDt) -> float {
        float runningMax = filter.update(val, frameDt);
        if (runningMax < 0.001f) runningMax = 0.001f;
        return fl::min(1.0f, val / runningMax);
    };
    mBassNorm = normalizeBand(mBass, mBassMaxFilter, dt);
    mMidNorm = normalizeBand(mMid, mMidMaxFilter, dt);
    mTrebleNorm = normalizeBand(mTreble, mTrebleMaxFilter, dt);
}

void FrequencyBands::fireCallbacks() FL_NO_EXCEPT {
    if (onLevelsUpdate) {
        onLevelsUpdate(mBass, mMid, mTreble);
    }
    if (onBassLevel) {
        onBassLevel(mBass);
    }
    if (onMidLevel) {
        onMidLevel(mMid);
    }
    if (onTrebleLevel) {
        onTrebleLevel(mTreble);
    }
}

void FrequencyBands::reset() FL_NO_EXCEPT {
    mBass = 0.0f;
    mMid = 0.0f;
    mTreble = 0.0f;
    mBassSmoother.reset();
    mMidSmoother.reset();
    mTrebleSmoother.reset();
    mBassMaxFilter.reset(0.0f);
    mMidMaxFilter.reset(0.0f);
    mTrebleMaxFilter.reset(0.0f);
    mBassNorm = 0.0f;
    mMidNorm = 0.0f;
    mTrebleNorm = 0.0f;
}

void FrequencyBands::updateBinEdges(const fft::Bins& fft, float fftMinFreq,
                                    float fftMaxFreq) FL_NO_EXCEPT {
    const fl::size numBins = fft.raw().size();
    if (numBins == 0 || mBinEdges.size() == numBins + 1) {
        return;
    }
    // Log-spaced boundaries that match the CQ kernel's actual frequency layout.
    mBinEdges.resize(numBins + 1);
    if (mBinEdges.size() != numBins + 1) {
        return; // out of memory
    }
    mBinEdges[0] = fftMinFreq;
    for (fl::size i = 1; i < numBins; ++i) {
        mBinEdges[i] = fft.binBoundary(static_cast<i16>(i - 1));
    }
    mBinEdges[numBins] = fftMaxFreq;
}

float FrequencyBands::calculateBandEnergy(const fft::Bins& fft, float minFreq,
                                          float maxFreq) FL_NO_EXCEPT {
    const int numBins = static_cast<int>(fft.raw().size());
    if (numBins <= 1 || mBinEdges.size() != fft.raw().size() + 1) {
        return 0.0f;
    }

    float totalEnergy = 0.0f;
    float totalWeight = 0.0f;

    for (int i = 0; i < numBins; i++) {
        const float binLow = mBinEdges[i];
        const float binHigh = mBinEdges[i + 1];

        // Calculate fractional overlap between this bin and the target band
        float overlapMin = fl::max(binLow, minFreq);
        float overlapMax = fl::min(binHigh, maxFreq);

        if (overlapMax <= overlapMin) {
            continue; // No overlap
        }

        float binWidth = binHigh - binLow;
        float overlapFraction = (overlapMax - overlapMin) / binWidth;

        totalEnergy += fft.raw()[i] * overlapFraction;
        totalWeight += overlapFraction;
    }

    // Normalize by total fractional weight to make bands comparable
    return (totalWeight > 0.0f) ? totalEnergy / totalWeight : 0.0f;
}

} // namespace detector
} // namespace audio
} // namespace fl
