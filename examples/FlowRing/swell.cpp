// swell.cpp - slow-attack audio envelopes for FlowRing.
#include "swell.h"

#include "fl/math/math.h"
#include "fl/stl/stdio.h"

namespace flowring {

namespace {

constexpr float kTwoPi = 6.28318530718f;

// Peak trackers relax toward this floor over ~15 s, so a quiet room still
// reaches full scale and a loud one does not pin everything at 1. The floor
// is well above mic hiss so steady noise cannot be stretched into "loud".
constexpr float kPeakFloor = 0.15f;
constexpr float kPeakRelaxMs = 15000.0f;

// Noise-floor trackers: drop quickly to a new minimum, creep up slowly. A
// fan or hiss settles into the floor and is subtracted; music sits above it.
constexpr float kFloorFallMs = 300.0f;
constexpr float kFloorRiseMs = 8000.0f;
constexpr float kFloorMargin = 1.25f;

// How long without signal before Auto falls back to the simulated song.
constexpr fl::u32 kLiveHoldMs = 4000;

// Beats closer than this are merged: a double-kick is one swell.
constexpr fl::u32 kMinBeatGapMs = 380;

constexpr float kDriveAttackMs = 2500.0f;
constexpr float kDriveReleaseMs = 4500.0f;
constexpr float kWarmthMs = 6000.0f;

float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

} // namespace

float Envelope::update(float target, float dtMs, float attackMs,
                       float releaseMs) {
    if (dtMs <= 0.0f)
        return mValue;
    const float tau = (target > mValue) ? attackMs : releaseMs;
    if (tau <= 0.0f) {
        mValue = target;
        return mValue;
    }
    // alpha = dt / (tau + dt): cheap, stable, never overshoots.
    mValue += (target - mValue) * (dtMs / (tau + dtMs));
    return mValue;
}

Swell::Swell(fl::shared_ptr<fl::audio::Processor> processor)
    : mProcessor(processor) {
    mWarmth.reset(0.5f);
}

void Swell::begin() {
    if (!mProcessor)
        return;
    // Callbacks only stamp; update() turns stamps into edges on our clock.
    Swell *self = this;
    mProcessor->onBeat([self]() { self->mBeatStamp = fl::millis(); });
}

float Swell::normalize(float v, float &floor, float &peak, float dtMs) {
    const float tau = (v < floor) ? kFloorFallMs : kFloorRiseMs;
    floor += (v - floor) * (dtMs / (tau + dtMs));
    v -= floor * kFloorMargin;
    if (v < 0.0f)
        v = 0.0f;
    if (v > peak) {
        peak = v;
    } else {
        peak += (kPeakFloor - peak) * (dtMs / (kPeakRelaxMs + dtMs));
        if (peak < kPeakFloor)
            peak = kPeakFloor;
    }
    return clamp01(v / peak);
}

void Swell::readLive(float &lvl, float &bass, float &mid, float &treb,
                     float &valence, bool &beat) {
    fl::audio::Processor &p = *mProcessor;
    lvl = p.getEqVolume();
    bass = p.getEqBass();
    mid = p.getEqMid();
    treb = p.getEqTreble();
    valence = p.getMoodValence();
    beat = false;
    if (mBeatStamp != 0 && mBeatStamp != mBeatSeen) {
        mBeatSeen = mBeatStamp;
        beat = true;
    }
}

// A synthetic song so the sketch demonstrates its sound response even with
// no microphone: 92 BPM kick, an off-beat hat, and a 24 s verse/chorus arc
// that swells and settles. It is deliberately musical, not random.
void Swell::readSimulated(float dtMs, float &lvl, float &bass, float &mid,
                          float &treb, float &valence, bool &beat) {
    const double beatSec = 60.0 / 92.0;
    const double prevBeats = mSimSec / beatSec;
    mSimSec += dtMs * 0.001;
    const double beats = mSimSec / beatSec;
    // Reduce every phase in double before dropping to float, so the song
    // stays sample-accurate however long the sketch runs.
    const float ph = static_cast<float>(beats - fl::floor(beats));
    const float t24 = static_cast<float>(fl::fmod(mSimSec, 24.0));
    const float t7 = static_cast<float>(fl::fmod(mSimSec, 7.0));
    const float t40 = static_cast<float>(fl::fmod(mSimSec, 40.0));
    const float phrase = 0.5f + 0.5f * fl::sin(kTwoPi * t24 / 24.0f - 1.5f);
    const float kick = fl::exp(-ph * 6.0f);
    const float hatPh = ph < 0.5f ? ph + 0.5f : ph - 0.5f;
    const float hat = fl::exp(-hatPh * 14.0f);

    lvl = 0.10f + 0.55f * phrase + 0.20f * kick * phrase;
    bass = 0.05f + 0.85f * kick * (0.35f + 0.65f * phrase);
    mid = 0.20f + 0.45f * phrase *
                      (0.6f + 0.4f * fl::sin(kTwoPi * t7 / 7.0f));
    treb = 0.05f + 0.35f * phrase * hat;
    valence = fl::sin(kTwoPi * t40 / 40.0f);
    beat = (fl::floor(prevBeats) != fl::floor(beats)) && phrase > 0.25f;
}

void Swell::update(fl::u32 nowMs, float dtMs) {
    float lvl = 0, bass = 0, mid = 0, treb = 0, valence = 0;
    bool beat = false;

    bool haveSignal = false;
    if (mProcessor) {
        // Probe for real audio regardless of mode so Auto can switch over.
        if (!mProcessor->isSilent() && mProcessor->getEqVolume() > 0.02f) {
            mLastLiveMs = nowMs;
            haveSignal = true;
        } else if (mLastLiveMs != 0 && nowMs - mLastLiveMs < kLiveHoldMs) {
            haveSignal = true;
        }
    }

    SoundSource src = tuning.source;
    if (src == SoundSource::Auto)
        src = haveSignal ? SoundSource::Live : SoundSource::Simulated;

    if (src == SoundSource::Live && mProcessor) {
        readLive(lvl, bass, mid, treb, valence, beat);
        lvl = normalize(lvl, mFloorLvl, mPeakLvl, dtMs);
        bass = normalize(bass, mFloorBass, mPeakBass, dtMs);
        mid = normalize(mid, mFloorMid, mPeakMid, dtMs);
        treb = normalize(treb, mFloorTreb, mPeakTreb, dtMs);
    } else if (src == SoundSource::Simulated) {
        readSimulated(dtMs, lvl, bass, mid, treb, valence, beat);
    } else {
        // Drain stale beat stamps so they do not fire on re-enable.
        mBeatSeen = mBeatStamp;
    }
    mState.live = (src == SoundSource::Live);

    const float atk = tuning.attackMs;
    const float rel = tuning.releaseMs;
    const float r = clamp01(tuning.reactivity);

    mState.level = r * mLevel.update(lvl, dtMs, atk, rel);
    mState.bass = r * mBass.update(bass, dtMs, atk, rel);
    mState.mid = r * mMid.update(mid, dtMs, atk, rel);
    mState.treble = r * mTreble.update(treb, dtMs, atk, rel);

    // Beats: merge close ones, then each adds to a target that itself
    // decays; the visible bloom chases that target with a soft attack.
    mState.beat = false;
    if (beat && nowMs - mLastBeatOut >= kMinBeatGapMs) {
        mLastBeatOut = nowMs;
        mState.beat = r > 0.0f;
        mBloomTarget += 0.45f * (0.4f + 0.6f * clamp01(lvl));
        if (mBloomTarget > 1.0f)
            mBloomTarget = 1.0f;
    }
    mBloomTarget -= mBloomTarget * (dtMs / (tuning.bloomReleaseMs + dtMs));
    mState.bloom =
        r * mBloom.update(mBloomTarget, dtMs, tuning.bloomAttackMs, 180.0f);

    mState.drive = mDrive.update(0.6f * mState.level + 0.4f * mState.bloom,
                                 dtMs, kDriveAttackMs, kDriveReleaseMs);

    const float v = valence < -1.0f ? -1.0f : (valence > 1.0f ? 1.0f : valence);
    const float warmTarget = 0.5f + 0.5f * r * v;
    mState.warmth = mWarmth.update(warmTarget, dtMs, kWarmthMs, kWarmthMs);
}

} // namespace flowring
