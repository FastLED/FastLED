#include "fl/audio/audio_context.h"
#include "fl/math/math.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/singleton.h"

namespace fl {
namespace audio {

namespace {
// What getFFT() returns when there is no memory for a result.
struct NoBins {
    const fft::Bins bins{0};
};
} // namespace

fl::size Context::hashFFTArgs(const fft::Args& args) FL_NO_EXCEPT {
    // Create a hash from fft::Args for O(1) cache lookup
    // Use simple hash combining of the integer fields
    fl::size hash = 0;
    hash = (hash * 31) ^ static_cast<fl::size>(args.samples);
    hash = (hash * 31) ^ static_cast<fl::size>(args.bands);
    hash = (hash * 31) ^ static_cast<fl::size>(args.sample_rate);

    // For floats, use bit representation via memcpy (safer than reinterpret_cast)
    u32 fmin_bits, fmax_bits;
    fl::memcpy(&fmin_bits, &args.fmin, sizeof(fmin_bits));
    fl::memcpy(&fmax_bits, &args.fmax, sizeof(fmax_bits));
    hash = (hash * 31) ^ static_cast<fl::size>(fmin_bits);
    hash = (hash * 31) ^ static_cast<fl::size>(fmax_bits);
    hash = (hash * 31) ^ static_cast<fl::size>(args.mode);
    hash = (hash * 31) ^ static_cast<fl::size>(args.window);
    return hash;
}

Context::Context(const Sample& sample)
    FL_NO_EXCEPT : mSample(sample)
    , mFFTHistoryDepth(0)
    , mFFTHistoryIndex(0)
{
    mFFTCache.reserve(MAX_FFT_CACHE_ENTRIES);
}

Context::~Context() FL_NO_EXCEPT = default;

shared_ptr<const fft::Bins> Context::getFFT(int bands, float fmin, float fmax, fft::Mode mode, fft::Window window) FL_NO_EXCEPT {
    fft::Args args(mSample.size(), bands, fmin, fmax, mSampleRate, mode, window);

    // O(1) cache lookup using hash map
    fl::size argsHash = hashFFTArgs(args);
    auto it = mFFTCacheMap.find(argsHash);
    if (it != mFFTCacheMap.end()) {
        int idx = it->second;
        if (idx >= 0 && idx < static_cast<int>(mFFTCache.size())) {
            // Double-check args match in case of hash collision
            if (mFFTCache[idx].args == args) {
                return mFFTCache[idx].bins;
            }
        }
    }

    // Not cached — try to recycle a previously-used fft::Bins with matching band count
    shared_ptr<fft::Bins> bins;
    for (size i = 0; i < mRecyclePool.size(); i++) {
        // A copy of this Context holds the same pool: only take unshared bins.
        if (mRecyclePool[i].use_count() == 1 &&
            static_cast<int>(mRecyclePool[i]->bands()) == bands) {
            bins = fl::move(mRecyclePool[i]);
            mRecyclePool.erase(mRecyclePool.begin() + i);
            bins->clear(); // Vectors keep capacity — zero allocs
            break;
        }
    }
    if (!bins) {
        bins = fl::make_shared<fft::Bins>(bands);
        if (!bins) { // out of memory
            return fl::make_shared_no_tracking(Singleton<NoBins>::instance().bins);
        }
    }

    fl::span<const fl::i16> sample = mSample.pcm();
    mFFT.run(sample, bins.get(), args, mSpectra);

    // Evict oldest if at capacity
    if (static_cast<int>(mFFTCache.size()) >= MAX_FFT_CACHE_ENTRIES) {
        // Remove the oldest entry's hash from hash map
        fl::size oldHash = hashFFTArgs(mFFTCache[0].args);
        mFFTCacheMap.erase(oldHash);

        // Shift all remaining entries and update map indices
        for (size i = 1; i < mFFTCache.size(); i++) {
            fl::size key = hashFFTArgs(mFFTCache[i].args);
            // A surviving entry may share the evicted entry's hash.
            if (!mFFTCacheMap.try_set(key, static_cast<int>(i - 1))) {
                mFFTCacheMap.clear();
                mFFTCache.clear();
                return bins;
            }
        }
        mFFTCache.erase(mFFTCache.begin());
    }

    FFTCacheEntry entry;
    entry.args = args;
    entry.bins = bins;
    int newIndex = static_cast<int>(mFFTCache.size());
    mFFTCache.push_back(fl::move(entry));

    // Add to hash map for O(1) future lookups
    if (mFFTCache.size() > static_cast<size>(newIndex) &&
        !mFFTCacheMap.try_set(argsHash, newIndex)) {
        mFFTCache.pop_back(); // Return the computed bins without caching.
    }

    return bins;
}

BandEnergy Context::getBandEnergy() FL_NO_EXCEPT {
    auto fft = getFFT(3, 20.0f, 11025.0f);
    BandEnergy out;
    span<const float> lin = fft->linear();
    if (lin.size() >= 3) {
        out.bass = lin[0];
        out.mid = lin[1];
        out.treb = lin[2];
    }
    return out;
}

shared_ptr<const fft::Bins> Context::getFFT16(fft::Mode mode, fft::Window window) FL_NO_EXCEPT {
    return getFFT(16, fft::Args::DefaultMinFrequency(),
                  fft::Args::DefaultMaxFrequency(), mode, window);
}

span<const float, 12> Context::getChroma() FL_NO_EXCEPT {
    const span<const float, 12> chroma(mChroma);
    if (mChromaValid) {
        return chroma;
    }
    for (float& energy : mChroma) {
        energy = 0.0f;
    }
    const auto fft = getFFT(32);
    const span<const float> bins = fft->linear();
    const fl::size numBins = bins.size();
    if (numBins != sizeof(mPitchClass)) {
        return chroma; // the FFT ran out of memory; the next call tries again
    }
    mChromaValid = true;

    if (!mPitchClassValid) {
        mPitchClassValid = true;
        // Linear bins are evenly spaced: freq = fmin + (bin + 0.5) * width.
        const float fmin = fft->linearFmin();
        const float width = (fft->linearFmax() - fmin) / static_cast<float>(numBins);
        for (fl::size i = 0; i < numBins; ++i) {
            const float freq = fmin + (static_cast<float>(i) + 0.5f) * width;
            mPitchClass[i] = -1;
            if (freq < 60.0f) continue; // Below C2
            // MIDI note = 69 + 12 * log2(freq / 440)
            const float midiNote =
                69.0f + 12.0f * (fl::logf(freq / 440.0f) / fl::logf(2.0f));
            i16 pitchClass = static_cast<i16>(midiNote + 0.5f) % 12;
            if (pitchClass < 0) pitchClass += 12;
            mPitchClass[i] = static_cast<i8>(pitchClass);
        }
    }

    for (fl::size i = 0; i < numBins; ++i) {
        if (bins[i] < 1e-6f || mPitchClass[i] < 0) continue;
        mChroma[mPitchClass[i]] += bins[i];
    }
    return chroma;
}

void Context::setFFTHistoryDepth(int depth) FL_NO_EXCEPT {
    if (mFFTHistoryDepth != depth) {
        mFFTHistory.clear();
        mFFTHistory.reserve(depth);
        mFFTHistoryDepth = depth;
        mFFTHistoryIndex = 0;
    }
}

const fft::Bins* Context::getHistoricalFFT(int framesBack) const FL_NO_EXCEPT {
    if (framesBack < 0 || framesBack >= static_cast<int>(mFFTHistory.size())) {
        return nullptr;
    }
    // Ring buffer lookup: walk backwards from the most-recently-written slot.
    // Adding history.size() before the modulo avoids negative values from
    // the subtraction, since C++ modulo of negative ints is implementation-defined.
    const int n = static_cast<int>(mFFTHistory.size());
    int index = (mFFTHistoryIndex - 1 - framesBack + n) % n;
    return &mFFTHistory[index];
}

void Context::setSample(const Sample& sample) FL_NO_EXCEPT {
    // Save current fft::FFT to history (use first cached entry if available)
    if (!mFFTCache.empty() && mFFTHistoryDepth > 0) {
        const shared_ptr<fft::Bins>& first = mFFTCache[0].bins;
        if (first) {
            if (static_cast<int>(mFFTHistory.size()) < mFFTHistoryDepth) {
                mFFTHistory.push_back(*first);
                // When the history fills up, wrap index to 0 for ring buffer mode
                mFFTHistoryIndex = static_cast<int>(mFFTHistory.size()) % mFFTHistoryDepth;
            } else {
                mFFTHistory[mFFTHistoryIndex] = *first;
                mFFTHistoryIndex = (mFFTHistoryIndex + 1) % mFFTHistoryDepth;
            }
        }
    }

    // Recycle bins that only the cache holds (use_count == 1).
    // These can be reused next frame without allocation.
    mRecyclePool.clear();
    for (size i = 0; i < mFFTCache.size(); i++) {
        if (mFFTCache[i].bins.use_count() == 1) {
            mRecyclePool.push_back(fl::move(mFFTCache[i].bins));
        }
    }

    mSample = sample;
    mSpectra.forget();
    mChromaValid = false;
    // Clear per-frame fft::FFT cache (new sample = new data)
    mFFTCache.clear();
    // Reset silence flag — pipeline must re-populate after NFT update this frame.
    mIsSilent = false;
}

void Context::clearCache() FL_NO_EXCEPT {
    mFFTCache.clear();
    mFFTCacheMap.clear();
    mRecyclePool.clear();
    mFFTHistory.clear();
    mFFTHistoryDepth = 0;
    mFFTHistoryIndex = 0;
    mSpectra = fft::SpectraCache();
    mChromaValid = false;
}

} // namespace audio
} // namespace fl
