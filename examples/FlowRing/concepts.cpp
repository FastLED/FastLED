// concepts.cpp - the ten FlowRing moods.
//
//  #  Concept            Mood          Engine            Sound mapping
//  1  Tidepool           serene        layered sines     loudness raises foam
//  2  Aurora Veil        wonder        3D noise          mids open curtains
//  3  Molten Glass       sensual       Animartrix LAVA1  level/bloom glow
//  4  Polar Drift        contemplative Animartrix POLAR  drive bends time
//  5  Moonlit Water      melancholy    Animartrix WATER  bloom glints
//  6  Ink in Water       mysterious    fluid (Ink)       beats drop ink
//  7  Nebula Current     dreamy        fluid (Aurora)    level stirs current
//  8  Heartbeat Ripples  romantic      2D wave sim       beats drop ripples
//  9  Twin Currents      balance       counter-flows     bass vs treble border
// 10  Spectral Halo      joy           rainbow + lobes   three band lobes
#include "concepts.h"

#include "fl/fx/2d/animartrix.hpp"
#include "fl/fx/2d/fluid_sim.h"
#include "fl/fx/2d/wave.h"
#include "fl/fx/fx2d_to_1d.h"
#include "fl/math/math.h"
#include "fl/math/xymap.h"
#include "fl/stl/vector.h"

namespace flowring {

namespace {

constexpr float kTau = 6.28318530718f;
constexpr int kGrid = 32; // source grid for 2D engines, sampled by the ring

float clampUnit(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

float smooth(float e0, float e1, float x) {
    const float t = clampUnit((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

float fract(float v) { return v - fl::floor(v); }

// Shortest distance between two positions on a ring measured in turns.
float ringDist(float a, float b) {
    float d = fract(a - b);
    return d > 0.5f ? 1.0f - d : d;
}

// 16-bit palette lookup: no visible banding across hundreds of LEDs.
CRGB palAt(const CRGBPalette16 &p, float pos, float bri) {
    const fl::u16 idx = static_cast<fl::u16>(fract(pos) * 65535.0f);
    return ColorFromPaletteExtended(
        p, idx, static_cast<fl::u8>(clampUnit(bri) * 255.0f), LINEARBLEND);
}

void addScaled(CRGB &dst, const CRGB &c, float k) {
    const fl::u8 s = static_cast<fl::u8>(clampUnit(k) * 255.0f);
    CRGB add = c;
    add.nscale8_video(s);
    dst += add;
}

// Seamless noise around the ring: sample 3D noise on a circle, so LED 0
// and LED n-1 are neighbours in noise space too. inoise16's lattice repeats
// every 256 units, so wrapping z there is seamless and keeps the fixed-point
// conversion in range however long the clock runs.
float ringNoise(float turns, float radius, float z) {
    const float a = turns * kTau;
    const float x = 8.0f + fl::cos(a) * radius;
    const float y = 8.0f + fl::sin(a) * radius;
    const fl::u16 n = inoise16(static_cast<fl::u32>(x * 65536.0f),
                               static_cast<fl::u32>(y * 65536.0f),
                               static_cast<fl::u32>(fl::fmod(z, 256.0f) * 65536.0f));
    // inoise16 rarely leaves ~[12k, 53k]; stretch that to [0, 1].
    return clampUnit((static_cast<float>(n) - 12000.0f) / 41000.0f);
}

// Ring sampling map inside a square grid. radiusFrac < 1 pulls the ring
// away from the grid border (fluid solvers have walls there).
fl::ScreenMap makeSampleMap(int n, float radiusFrac) {
    return fl::ScreenMap(n, 0.25f, [=](int i, fl::vec2f &pt) {
        const float c = (kGrid - 1) * 0.5f;
        const float r = radiusFrac * (kGrid * 0.5f - 1.0f);
        const float a = kTau * i / n;
        pt.x = c + fl::cos(a) * r;
        pt.y = c + fl::sin(a) * r;
    });
}

void scaleAll(fl::span<CRGB> out, float k) {
    const fl::u8 s = static_cast<fl::u8>(clampUnit(k) * 255.0f);
    for (CRGB &c : out)
        c.nscale8_video(s);
}

// ---------------------------------------------------------------- palettes

const CRGBPalette16 &oceanPal() {
    static const CRGBPalette16 p(CRGB(0, 4, 24), CRGB(0, 30, 80),
                                 CRGB(0, 110, 130), CRGB(0, 40, 90));
    return p;
}
const CRGBPalette16 &auroraPal() {
    static const CRGBPalette16 p(CRGB(40, 0, 90), CRGB(0, 170, 80),
                                 CRGB(0, 140, 150), CRGB(150, 0, 110));
    return p;
}
const CRGBPalette16 &rosePal() {
    static const CRGBPalette16 p(CRGB(0, 0, 0), CRGB(70, 0, 30),
                                 CRGB(200, 30, 80), CRGB(255, 180, 90));
    return p;
}
// Ripple amplitudes on the ring are small once a wave has spread, so this
// map reaches rose quickly and saves gold and pearl for the crests.
const CRGBPalette16 &ripplePal() {
    static const CRGBPalette16 p(CRGB(0, 0, 0), CRGB(190, 25, 75),
                                 CRGB(255, 150, 80), CRGB(255, 225, 200));
    return p;
}
const CRGBPalette16 &warmPal() {
    static const CRGBPalette16 p(CRGB(170, 35, 0), CRGB(255, 110, 10),
                                 CRGB(230, 60, 20), CRGB(255, 180, 70));
    return p;
}
const CRGBPalette16 &coolPal() {
    static const CRGBPalette16 p(CRGB(0, 70, 190), CRGB(0, 180, 220),
                                 CRGB(70, 60, 230), CRGB(140, 215, 255));
    return p;
}

// ---------------------------------------------------------------- 1 Tidepool

class Tidepool : public Concept {
  public:
    const char *name() const override { return "Tidepool"; }

  protected:
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB> out) override {
        const SwellState &s = *f.sound;
        const int n = static_cast<int>(out.size());
        const float foamEdge = 0.62f - 0.25f * s.level - 0.15f * s.bloom;
        for (int i = 0; i < n; ++i) {
            const float a = kTau * i / n;
            // Integer harmonics keep the ring seamless; mixed directions make
            // the swell feel like water rather than a conveyor belt.
            const float w = 0.40f * fl::sin(3.0f * a + t * 0.23f) +
                            0.25f * fl::sin(5.0f * a - t * 0.17f + 1.3f) +
                            0.25f * fl::sin(2.0f * a + t * 0.11f + 4.0f) +
                            0.10f * fl::sin(7.0f * a - t * 0.29f + 2.2f);
            const float u = 0.5f + 0.5f * w;
            CRGB c = palAt(oceanPal(), 0.15f + 0.6f * u + t * 0.004f,
                           0.30f + 0.45f * u + 0.20f * s.level);
            const float foam = smooth(foamEdge, 0.98f, u);
            addScaled(c, CRGB(70, 190, 170), foam * (0.45f + 0.5f * s.level));
            out[i] = c;
        }
    }
};

// ---------------------------------------------------------------- 2 Aurora

class AuroraVeil : public Concept {
  public:
    const char *name() const override { return "Aurora Veil"; }

  protected:
    float pace() const override { return 0.9f; }
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB> out) override {
        const SwellState &s = *f.sound;
        const int n = static_cast<int>(out.size());
        const float spin = t * 0.012f;
        for (int i = 0; i < n; ++i) {
            const float turns = static_cast<float>(i) / n + spin;
            const float n1 = ringNoise(turns, 1.7f, t * 0.07f);
            const float n2 = ringNoise(turns, 4.5f + 1.5f * s.treble,
                                       t * 0.13f + 50.0f);
            const float curtain = smooth(0.30f, 0.85f, 0.7f * n1 + 0.3f * n2);
            const float bri = 0.06f + curtain * (0.50f + 0.45f * s.mid) +
                              0.20f * s.bloom * curtain;
            out[i] = palAt(auroraPal(), 0.6f * n1 + t * 0.006f, bri);
        }
    }
};

// ------------------------------------------------------ 3/4/5 Animartrix

class AnimartrixConcept : public Concept {
  public:
    AnimartrixConcept(const char *label, fl::AnimartrixAnim anim, int n,
                      float pace)
        : mLabel(label), mPace(pace), mXy(fl::XYMap::constructRectangularGrid(
                                          kGrid, kGrid)) {
        auto fx = fl::make_shared<fl::Animartrix>(mXy, anim);
        mSampler = fl::make_shared<fl::Fx2dTo1d>(
            static_cast<fl::u16>(n), fx, makeSampleMap(n, 1.0f),
            fl::Fx2dTo1d::BILINEAR);
    }
    const char *name() const override { return mLabel; }

  protected:
    float pace() const override { return mPace; }
    void draw(const FrameInfo &f, float, fl::u32 tMs, fl::span<CRGB> out) override {
        const SwellState &s = *f.sound;
        mSampler->draw(fl::DrawContext(tMs, out));
        // Silence rests at 60 %; music breathes it up to full.
        scaleAll(out, 0.60f + 0.30f * s.level + 0.25f * s.bloom);
    }

  private:
    const char *mLabel;
    float mPace;
    fl::XYMap mXy;
    fl::shared_ptr<fl::Fx2dTo1d> mSampler;
};

// ------------------------------------------------------------ 6/7 Fluid

class FluidConcept : public Concept {
  public:
    FluidConcept(const char *label, fl::FluidColorMode mode, int n,
                 float swirl)
        : mLabel(label), mSwirl(swirl),
          mXy(fl::XYMap::constructRectangularGrid(kGrid, kGrid)) {
        fl::FluidSimConfig cfg;
        cfg.colorMode = mode;
        cfg.dissipation = 0.993f;
        cfg.jetSpeed = 0.18f;
        cfg.splatRadius = 3.0f;
        mFluid = fl::make_shared<fl::FluidSim>(mXy, cfg);
        mSampler = fl::make_shared<fl::Fx2dTo1d>(
            static_cast<fl::u16>(n), mFluid, makeSampleMap(n, 0.72f),
            fl::Fx2dTo1d::BILINEAR);
    }
    const char *name() const override { return mLabel; }

  protected:
    float pace() const override { return 0.7f; }
    void draw(const FrameInfo &f, float t, fl::u32 tMs, fl::span<CRGB> out) override {
        const SwellState &s = *f.sound;
        fl::FluidSimConfig &cfg = mFluid->config();
        cfg.forceStrength = 7.0f * (0.6f + 0.8f * s.level + 0.5f * s.bloom);
        cfg.dyeEnergy = 0.7f + 0.9f * s.bloom + 0.4f * s.level;

        // A slow tangential current along the ring: three stirring points
        // orbit the centre and push the dye around the circle.
        const float c = (kGrid - 1) * 0.5f;
        const float r = 0.72f * (kGrid * 0.5f - 1.0f);
        const float dt = clampUnit(f.dtMs * 0.001f);
        const float stir = mSwirl * (0.5f + 0.9f * s.drive);
        for (int k = 0; k < 3; ++k) {
            const float a = t * 0.05f + k * kTau / 3.0f;
            mFluid->addForce(dt, c + fl::cos(a) * r, c + fl::sin(a) * r,
                             -fl::sin(a) * stir, fl::cos(a) * stir, 3.0f);
        }
        // Each beat lets a soft bead of dye into the current.
        if (s.beat) {
            mDropTurn = fract(mDropTurn + 0.381966f); // golden-ratio walk
            const float a = mDropTurn * kTau;
            mFluid->addDensity(0.05f, c + fl::cos(a) * r, c + fl::sin(a) * r,
                               0.6f + 1.2f * s.level, 2.5f);
        }
        mSampler->draw(fl::DrawContext(tMs, out));
    }

  private:
    const char *mLabel;
    float mSwirl;
    float mDropTurn = 0.0f;
    fl::XYMap mXy;
    fl::shared_ptr<fl::FluidSim> mFluid;
    fl::shared_ptr<fl::Fx2dTo1d> mSampler;
};

// ------------------------------------------------------ 8 Heartbeat Ripples

class HeartbeatRipples : public Concept {
  public:
    explicit HeartbeatRipples(int n)
        : mXy(fl::XYMap::constructRectangularGrid(kGrid, kGrid)) {
        fl::WaveFx::Args args;
        args.factor = fl::SuperSample::SUPER_SAMPLE_2X;
        args.half_duplex = true;
        args.speed = 0.11f;
        args.dampening = 1.6f;
        args.crgbMap = fl::make_shared<fl::WaveCrgbGradientMap>(ripplePal());
        mWave = fl::make_shared<fl::WaveFx>(mXy, args);
        mSampler = fl::make_shared<fl::Fx2dTo1d>(
            static_cast<fl::u16>(n), mWave, makeSampleMap(n, 0.62f),
            fl::Fx2dTo1d::BILINEAR);
    }
    const char *name() const override { return "Heartbeat Ripples"; }

  protected:
    float pace() const override { return 0.8f; }
    void drop(float turns, float amp) {
        const float c = (kGrid - 1) * 0.5f;
        const float r = 0.62f * (kGrid * 0.5f - 1.0f);
        const int x = static_cast<int>(c + fl::cos(turns * kTau) * r);
        const int y = static_cast<int>(c + fl::sin(turns * kTau) * r);
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                mWave->setf(x + dx, y + dy, amp);
    }
    void draw(const FrameInfo &f, float t, fl::u32 tMs, fl::span<CRGB> out) override {
        const SwellState &s = *f.sound;
        // Beats drop ripples; silence still lets one fall now and then, like
        // a slow pulse at rest.
        const bool idleDrop = (t - mLastDropT) > 3.4f;
        if (s.beat || idleDrop) {
            mLastDropT = t;
            mDropTurn = fract(mDropTurn + 0.381966f);
            drop(mDropTurn, s.beat ? 0.7f + 0.3f * s.level : 0.8f);
        }
        mSampler->draw(fl::DrawContext(tMs, out));
        for (CRGB &c : out)
            c *= 2; // saturating: lifts spread-out ripples into view
        // A faint rose undertow so the ring never goes fully dark between
        // ripples.
        const int n = static_cast<int>(out.size());
        for (int i = 0; i < n; ++i) {
            addScaled(out[i],
                      palAt(rosePal(), 0.35f + 0.2f * fl::sin(kTau * i / n +
                                                             t * 0.09f),
                            1.0f),
                      0.10f + 0.10f * s.level + 0.10f * s.bloom);
        }
    }

  private:
    float mLastDropT = -10.0f;
    float mDropTurn = 0.0f;
    fl::XYMap mXy;
    fl::shared_ptr<fl::WaveFx> mWave;
    fl::shared_ptr<fl::Fx2dTo1d> mSampler;
};

// ---------------------------------------------------------- 9 Twin Currents

class TwinCurrents : public Concept {
  public:
    const char *name() const override { return "Twin Currents"; }

  protected:
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB> out) override {
        const SwellState &s = *f.sound;
        const int n = static_cast<int>(out.size());
        // Bass and a warm mood push the warm current's territory; treble
        // pushes the cool one. Smoothed, so the border tides rather than
        // jitters.
        const float balance = 0.6f * (s.bass - s.treble) +
                              0.8f * (s.warmth - 0.5f);
        for (int i = 0; i < n; ++i) {
            const float u = static_cast<float>(i) / n;
            const float a = u * kTau;
            float w = 0.5f + 0.5f * fl::sin(2.0f * a + t * 0.15f +
                                            0.8f * fl::sin(3.0f * a - t * 0.07f));
            w = smooth(0.2f, 0.8f, w + 0.25f * balance);
            const float bri = 0.50f + 0.35f * s.level;
            const CRGB warm = palAt(warmPal(), u - t * 0.025f, bri);
            const CRGB cool = palAt(coolPal(), u + t * 0.022f, bri);
            CRGB c = blend(cool, warm, static_cast<fl::u8>(w * 255.0f));
            // Where the currents meet they shear into a pale seam of light.
            float seam = 1.0f - fl::fabs(w - 0.5f) * 2.0f;
            seam = seam * seam * seam * seam;
            addScaled(c, CRGB(255, 225, 190), seam * (0.12f + 0.5f * s.bloom));
            out[i] = c;
        }
    }
};

// ---------------------------------------------------------- 10 Spectral Halo

class SpectralHalo : public Concept {
  public:
    const char *name() const override { return "Spectral Halo"; }

  protected:
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB> out) override {
        const SwellState &s = *f.sound;
        const int n = static_cast<int>(out.size());
        const float bands[3] = {s.bass, s.mid, s.treble};
        const CRGB tint[3] = {CRGB(255, 30, 90), CRGB(255, 170, 30),
                              CRGB(90, 210, 255)};
        float centre[3];
        for (int k = 0; k < 3; ++k) {
            const float dir = (k == 1) ? -1.0f : 1.0f;
            centre[k] = fract(k / 3.0f + dir * t * 0.025f);
        }
        for (int i = 0; i < n; ++i) {
            const float u = static_cast<float>(i) / n;
            const fl::u8 hue = static_cast<fl::u8>(fract(u + t * 0.012f) * 255.0f);
            CRGB c = CHSV(hue, 190, static_cast<fl::u8>(55 + 50 * s.level));
            for (int k = 0; k < 3; ++k) {
                const float width = 0.035f + 0.11f * bands[k];
                const float d = ringDist(u, centre[k]) / width;
                const float g = fl::exp(-d * d);
                addScaled(c, tint[k], g * (0.20f + 0.80f * bands[k]));
            }
            out[i] = c;
        }
    }
};

fl::vector<fl::shared_ptr<Concept>> &registry() {
    static fl::vector<fl::shared_ptr<Concept>> r;
    return r;
}

} // namespace

void Concept::render(const FrameInfo &f, fl::span<CRGB> out) {
    const float rate =
        f.flowSpeed * pace() * (1.0f + driveDepth() * f.sound->drive);
    mClockMs += static_cast<double>(f.dtMs * rate);
    draw(f, static_cast<float>(mClockMs * 0.001),
         static_cast<fl::u32>(mClockMs), out);
}

void buildConcepts(int n) {
    auto &r = registry();
    r.clear();
    r.push_back(fl::make_shared<Tidepool>());
    r.push_back(fl::make_shared<AuroraVeil>());
    r.push_back(fl::make_shared<AnimartrixConcept>(
        "Molten Glass", fl::AnimartrixAnim::LAVA1, n, 0.55f));
    r.push_back(fl::make_shared<AnimartrixConcept>(
        "Polar Drift", fl::AnimartrixAnim::POLAR_WAVES, n, 0.45f));
    r.push_back(fl::make_shared<AnimartrixConcept>(
        "Moonlit Water", fl::AnimartrixAnim::WATER, n, 0.5f));
    r.push_back(fl::make_shared<FluidConcept>(
        "Ink in Water", fl::FluidColorMode::Ink, n, 6.0f));
    r.push_back(fl::make_shared<FluidConcept>(
        "Nebula Current", fl::FluidColorMode::Aurora, n, 9.0f));
    r.push_back(fl::make_shared<HeartbeatRipples>(n));
    r.push_back(fl::make_shared<TwinCurrents>());
    r.push_back(fl::make_shared<SpectralHalo>());
}

int conceptCount() { return static_cast<int>(registry().size()); }

Concept *conceptAt(int index) {
    auto &r = registry();
    if (index < 0 || index >= static_cast<int>(r.size()))
        return nullptr;
    return r[index].get();
}

} // namespace flowring
