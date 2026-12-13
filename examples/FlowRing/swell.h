// swell.h - turns raw audio into slow, elegant control signals.
//
// The rule of this sketch: sound never *moves* anything directly. It
// changes how bright, how saturated, how fast time flows and how much
// energy is injected -- and every one of those goes through an envelope
// whose attack is hundreds of milliseconds, not tens. A kick drum becomes a
// swell that blooms over ~1/4 s and lingers for seconds, so the ring reads
// as *breathing with* the music rather than flashing at it.
#pragma once

#include "fl/audio/audio_processor.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/stdint.h"

namespace flowring {

/// Asymmetric one-pole follower: separate attack and release time constants.
class Envelope {
  public:
    float update(float target, float dtMs, float attackMs, float releaseMs);
    float value() const { return mValue; }
    void reset(float v) { mValue = v; }

  private:
    float mValue = 0.0f;
};

/// Where the swell takes its input from.
enum class SoundSource { Auto = 0, Live = 1, Simulated = 2, Off = 3 };

struct SwellTuning {
    float attackMs = 450.0f;   ///< rise time for level / bands
    float releaseMs = 2200.0f; ///< fall time for level / bands
    float bloomAttackMs = 260.0f;
    float bloomReleaseMs = 1600.0f;
    float reactivity = 0.8f; ///< 0 = ambient lamp, 1 = full response
    SoundSource source = SoundSource::Auto;
};

/// Everything a concept is allowed to know about the sound. All values are
/// already smoothed and scaled by reactivity, in [0, 1].
struct SwellState {
    float level = 0.0f;   ///< overall loudness (slow)
    float bass = 0.0f;    ///< low band (slow)
    float mid = 0.0f;     ///< mid band (slow)
    float treble = 0.0f;  ///< high band (slow)
    float bloom = 0.0f;   ///< soft beat swell: rises ~1/4 s, decays ~1.6 s
    float drive = 0.0f;   ///< time-rate boost, very slow (~3 s)
    float warmth = 0.5f;  ///< 0 cool .. 1 warm, from mood valence (~6 s)
    bool beat = false;    ///< a beat landed this frame (rate limited)
    bool live = false;    ///< true when real audio is driving the swell
};

class Swell {
  public:
    explicit Swell(fl::shared_ptr<fl::audio::Processor> processor);
    void begin();
    void update(fl::u32 nowMs, float dtMs);
    const SwellState &state() const { return mState; }
    SwellTuning tuning;

  private:
    void readLive(float &lvl, float &bass, float &mid, float &treb,
                  float &valence, bool &beat);
    void readSimulated(float dtMs, float &lvl, float &bass, float &mid,
                       float &treb, float &valence, bool &beat);
    float normalize(float v, float &floor, float &peak, float dtMs);

    fl::shared_ptr<fl::audio::Processor> mProcessor;
    SwellState mState;
    Envelope mLevel, mBass, mMid, mTreble, mBloom, mDrive, mWarmth;
    float mBloomTarget = 0.0f;
    float mPeakLvl = 0.2f, mPeakBass = 0.2f, mPeakMid = 0.2f, mPeakTreb = 0.2f;
    float mFloorLvl = 0.0f, mFloorBass = 0.0f, mFloorMid = 0.0f,
          mFloorTreb = 0.0f;
    fl::u32 mBeatStamp = 0;
    fl::u32 mBeatSeen = 0;
    fl::u32 mLastBeatOut = 0;
    fl::u32 mLastLiveMs = 0;
    double mSimSec = 0.0; // simulated-song clock; double keeps ms precision
};

} // namespace flowring
