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
//
// All colour maths is 8.8 fixed point (CRGB16, see hd.h). The 2D engines
// still draw an 8-bit 32x32 grid -- that is their native output -- but the
// ring samples it bilinearly straight into 8.8, so nothing is rounded to
// 8 bits until the frame goes to the strip.
#include "concepts.h"

#include "fl/fx/2d/animartrix.hpp"
#include "fl/fx/2d/fluid_sim.h"
#include "fl/fx/2d/wave.h"
#include "fl/math/math.h"
#include "fl/math/xymap.h"
#include "fl/stl/vector.h"

namespace flowring {

namespace {

constexpr float kTau = 6.28318530718f;
constexpr int kGrid = 32; // source grid for 2D engines, sampled by the ring

float smooth(float e0, float e1, float x) {
    const float t = hdClamp01((x - e0) / (e1 - e0));
    return t * t * (3.0f - 2.0f * t);
}

float fract(float v) { return v - fl::floor(v); }

// Shortest distance between two positions on a ring measured in turns.
float ringDist(float a, float b) {
    float d = fract(a - b);
    return d > 0.5f ? 1.0f - d : d;
}

CRGB16 hdRgb(fl::u8 r, fl::u8 g, fl::u8 b) { return hdPromote(CRGB(r, g, b)); }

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
    return hdClamp01((static_cast<float>(n) - 12000.0f) / 41000.0f);
}

void scaleAll(fl::span<CRGB16> out, float k) {
    for (CRGB16 &c : out)
        hdScale(c, k);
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
const CRGBPalette16 &rainbowPal() {
    static const CRGBPalette16 p(RainbowColors_p);
    return p;
}

// ------------------------------------------------- 2D engine -> ring in 8.8

/// Owns a 32x32 grid, lets a 2D effect draw into it, then samples a circle
/// of the grid into 8.8 ring pixels.
class GridRing {
  public:
    GridRing(int n, float radiusFrac)
        : mXy(fl::XYMap::constructRectangularGrid(kGrid, kGrid)),
          mGrid(kGrid * kGrid), mRadiusFrac(radiusFrac) {
        mPoints.resize(n);
        const float c = (kGrid - 1) * 0.5f;
        const float r = radiusFrac * (kGrid * 0.5f - 1.0f);
        for (int i = 0; i < n; ++i) {
            const float a = kTau * i / n;
            mPoints[i] = fl::vec2f(c + fl::cos(a) * r, c + fl::sin(a) * r);
        }
    }
    const fl::XYMap &xy() const { return mXy; }
    float centre() const { return (kGrid - 1) * 0.5f; }
    float radius() const { return mRadiusFrac * (kGrid * 0.5f - 1.0f); }

    void render(fl::Fx2d &fx, fl::u32 tMs, fl::span<CRGB16> out) {
        fx.draw(fl::DrawContext(tMs, fl::span<CRGB>(mGrid)));
        const int n = static_cast<int>(out.size());
        for (int i = 0; i < n && i < static_cast<int>(mPoints.size()); ++i)
            out[i] = hdSampleGrid(mGrid.data(), kGrid, kGrid, mPoints[i]);
    }

  private:
    fl::XYMap mXy;
    fl::vector<CRGB> mGrid;
    fl::vector<fl::vec2f> mPoints;
    float mRadiusFrac;
};

// ---------------------------------------------------------------- 1 Tidepool

class Tidepool : public Concept {
  public:
    const char *name() const override { return "Tidepool"; }

  protected:
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        const int n = static_cast<int>(out.size());
        const float foamEdge = 0.62f - 0.25f * s.level - 0.15f * s.bloom;
        const CRGB16 foamColor = hdRgb(70, 190, 170);
        for (int i = 0; i < n; ++i) {
            const float a = kTau * i / n;
            // Integer harmonics keep the ring seamless; mixed directions make
            // the swell feel like water rather than a conveyor belt.
            const float w = 0.40f * fl::sin(3.0f * a + t * 0.23f) +
                            0.25f * fl::sin(5.0f * a - t * 0.17f + 1.3f) +
                            0.25f * fl::sin(2.0f * a + t * 0.11f + 4.0f) +
                            0.10f * fl::sin(7.0f * a - t * 0.29f + 2.2f);
            const float u = 0.5f + 0.5f * w;
            CRGB16 c = hdPal(oceanPal(), 0.15f + 0.6f * u + t * 0.004f,
                             0.30f + 0.45f * u + 0.20f * s.level);
            const float foam = smooth(foamEdge, 0.98f, u);
            hdAdd(c, foamColor, foam * (0.45f + 0.5f * s.level));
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
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB16> out) override {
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
            out[i] = hdPal(auroraPal(), 0.6f * n1 + t * 0.006f, bri);
        }
    }
};

// ------------------------------------------------------ 3/4/5 Animartrix

class AnimartrixConcept : public Concept {
  public:
    AnimartrixConcept(const char *label, fl::AnimartrixAnim anim, int n,
                      float pace)
        : mLabel(label), mPace(pace), mRing(n, 1.0f) {
        mFx = fl::make_shared<fl::Animartrix>(mRing.xy(), anim);
    }
    const char *name() const override { return mLabel; }

  protected:
    float pace() const override { return mPace; }
    void draw(const FrameInfo &f, float, fl::u32 tMs, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        mRing.render(*mFx, tMs, out);
        // Silence rests at 60 %; music breathes it up to full.
        scaleAll(out, hdClamp01(0.60f + 0.30f * s.level + 0.25f * s.bloom));
    }

  private:
    const char *mLabel;
    float mPace;
    GridRing mRing;
    fl::shared_ptr<fl::Animartrix> mFx;
};

// ------------------------------------------------------------ 6/7 Fluid

class FluidConcept : public Concept {
  public:
    FluidConcept(const char *label, fl::FluidColorMode mode, int n,
                 float swirl)
        : mLabel(label), mSwirl(swirl), mRing(n, 0.72f) {
        fl::FluidSimConfig cfg;
        cfg.colorMode = mode;
        cfg.dissipation = 0.993f;
        cfg.jetSpeed = 0.18f;
        cfg.splatRadius = 3.0f;
        mFluid = fl::make_shared<fl::FluidSim>(mRing.xy(), cfg);
    }
    const char *name() const override { return mLabel; }

  protected:
    float pace() const override { return 0.7f; }
    void draw(const FrameInfo &f, float t, fl::u32 tMs, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        fl::FluidSimConfig &cfg = mFluid->config();
        cfg.forceStrength = 7.0f * (0.6f + 0.8f * s.level + 0.5f * s.bloom);
        cfg.dyeEnergy = 0.7f + 0.9f * s.bloom + 0.4f * s.level;

        // A slow tangential current along the ring: three stirring points
        // orbit the centre and push the dye around the circle.
        const float c = mRing.centre();
        const float r = mRing.radius();
        const float dt = hdClamp01(f.dtMs * 0.001f);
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
        mRing.render(*mFluid, tMs, out);
    }

  private:
    const char *mLabel;
    float mSwirl;
    float mDropTurn = 0.0f;
    GridRing mRing;
    fl::shared_ptr<fl::FluidSim> mFluid;
};

// ------------------------------------------------------ 8 Heartbeat Ripples

class HeartbeatRipples : public Concept {
  public:
    explicit HeartbeatRipples(int n) : mRing(n, 0.62f) {
        fl::WaveFx::Args args;
        args.factor = fl::SuperSample::SUPER_SAMPLE_2X;
        args.half_duplex = true;
        args.speed = 0.11f;
        args.dampening = 1.6f;
        args.crgbMap = fl::make_shared<fl::WaveCrgbGradientMap>(ripplePal());
        mWave = fl::make_shared<fl::WaveFx>(mRing.xy(), args);
    }
    const char *name() const override { return "Heartbeat Ripples"; }

  protected:
    float pace() const override { return 0.8f; }
    void drop(float turns, float amp) {
        const float c = mRing.centre();
        const float r = mRing.radius();
        const int x = static_cast<int>(c + fl::cos(turns * kTau) * r);
        const int y = static_cast<int>(c + fl::sin(turns * kTau) * r);
        for (int dy = -1; dy <= 1; ++dy)
            for (int dx = -1; dx <= 1; ++dx)
                mWave->setf(x + dx, y + dy, amp);
    }
    void draw(const FrameInfo &f, float t, fl::u32 tMs, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        // Beats drop ripples; silence still lets one fall now and then, like
        // a slow pulse at rest.
        const bool idleDrop = (t - mLastDropT) > 3.4f;
        if (s.beat || idleDrop) {
            mLastDropT = t;
            mDropTurn = fract(mDropTurn + 0.381966f);
            drop(mDropTurn, s.beat ? 0.7f + 0.3f * s.level : 0.8f);
        }
        mRing.render(*mWave, tMs, out);
        // A faint rose undertow so the ring never goes fully dark between
        // ripples. The 2x lift on the wave happens in 8.8, so faint ripple
        // tails keep their fraction instead of doubling 8-bit steps.
        const int n = static_cast<int>(out.size());
        const float under = 0.10f + 0.10f * s.level + 0.10f * s.bloom;
        for (int i = 0; i < n; ++i) {
            hdScale(out[i], 2.0f);
            hdAdd(out[i],
                  hdPal(rosePal(), 0.35f + 0.2f * fl::sin(kTau * i / n + t * 0.09f),
                        1.0f),
                  under);
        }
    }

  private:
    float mLastDropT = -10.0f;
    float mDropTurn = 0.0f;
    GridRing mRing;
    fl::shared_ptr<fl::WaveFx> mWave;
};

// ---------------------------------------------------------- 9 Twin Currents

class TwinCurrents : public Concept {
  public:
    const char *name() const override { return "Twin Currents"; }

  protected:
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        const int n = static_cast<int>(out.size());
        // Bass and a warm mood push the warm current's territory; treble
        // pushes the cool one. Smoothed, so the border tides rather than
        // jitters.
        const float balance = 0.6f * (s.bass - s.treble) +
                              0.8f * (s.warmth - 0.5f);
        const float bri = 0.50f + 0.35f * s.level;
        const CRGB16 seamColor = hdRgb(255, 225, 190);
        for (int i = 0; i < n; ++i) {
            const float u = static_cast<float>(i) / n;
            const float a = u * kTau;
            float w = 0.5f + 0.5f * fl::sin(2.0f * a + t * 0.15f +
                                            0.8f * fl::sin(3.0f * a - t * 0.07f));
            w = smooth(0.2f, 0.8f, w + 0.25f * balance);
            const CRGB16 warm = hdPal(warmPal(), u - t * 0.025f, bri);
            const CRGB16 cool = hdPal(coolPal(), u + t * 0.022f, bri);
            CRGB16 c = hdLerp(cool, warm, w);
            // Where the currents meet they shear into a pale seam of light.
            float seam = 1.0f - fl::fabs(w - 0.5f) * 2.0f;
            seam = seam * seam * seam * seam;
            hdAdd(c, seamColor, seam * (0.12f + 0.5f * s.bloom));
            out[i] = c;
        }
    }
};

// ---------------------------------------------------------- 10 Spectral Halo

class SpectralHalo : public Concept {
  public:
    const char *name() const override { return "Spectral Halo"; }

  protected:
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        const int n = static_cast<int>(out.size());
        const float bands[3] = {s.bass, s.mid, s.treble};
        const CRGB16 tint[3] = {hdRgb(255, 30, 90), hdRgb(255, 170, 30),
                                hdRgb(90, 210, 255)};
        float centre[3];
        for (int k = 0; k < 3; ++k) {
            const float dir = (k == 1) ? -1.0f : 1.0f;
            centre[k] = fract(k / 3.0f + dir * t * 0.025f);
        }
        // A 16-bit-index rainbow (65536 hues around the ring, not 256),
        // softened toward pastel by mixing in its own luminance.
        const float bri = (55.0f + 50.0f * s.level) / 255.0f;
        for (int i = 0; i < n; ++i) {
            const float u = static_cast<float>(i) / n;
            CRGB16 c = hdPal(rainbowPal(), u + t * 0.012f, bri);
            const fl::u32 luma =
                (c.r.raw() * 54u + c.g.raw() * 183u + c.b.raw() * 19u) >> 8;
            const CRGB16 grey(u8x8::from_raw(hdSat(luma)),
                              u8x8::from_raw(hdSat(luma)),
                              u8x8::from_raw(hdSat(luma)));
            c = hdLerp(c, grey, 0.25f);
            for (int k = 0; k < 3; ++k) {
                const float width = 0.035f + 0.11f * bands[k];
                const float d = ringDist(u, centre[k]) / width;
                const float g = fl::exp(-d * d);
                hdAdd(c, tint[k], g * (0.20f + 0.80f * bands[k]));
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

void Concept::render(const FrameInfo &f, fl::span<CRGB16> out) {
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
