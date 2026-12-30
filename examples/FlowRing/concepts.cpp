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
// All colour maths is 8.8 fixed point (CRGB16, see hd.h) with pure-integer
// inner loops sized to run at 54-63 FPS on no-FPU RISC-V MCUs (ESP32-C6).
// The 2D engines draw right-sized 8-bit grids (8x8 to 20x20), and the ring
// samples them bilinearly straight into 8.8 via precomputed GridTaps so
// nothing is rounded to 8 bits until the frame goes to the strip.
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

float fract(float v) { return v - fl::floor(v); }

inline fl::u32 ringStepQ32(int n) {
    return static_cast<fl::u32>(0x100000000ULL / static_cast<fl::u32>(n));
}

CRGB16 hdRgb(fl::u8 r, fl::u8 g, fl::u8 b) { return hdPromote(CRGB(r, g, b)); }

// Pure-integer smoothstep: maps x in [e0..e1] -> [0..256].
inline fl::u32 smoothU8(fl::i32 x, fl::i32 e0, fl::i32 invSpanQ16) {
    if (x <= e0) return 0u;
    const fl::u32 t = static_cast<fl::u32>((static_cast<fl::i64>(x - e0) * invSpanQ16) >> 16);
    if (t >= 256u) return 256u;
    // t*t*(3 - 2*t) in Q8: (t*t*(768 - 2*t)) >> 16
    return (t * t * (768u - 2u * t)) >> 16;
}

// Pure-integer seamless ring noise (zero soft-float inside pixel loops!).
// radiusQ16 = radius * 65536; zQ16 = fmod(z, 256) * 65536.
// Returns stretched noise in [0..65535].
inline fl::u16 ringNoiseInt(fl::u16 ang16, fl::u32 radiusQ16, fl::u32 zQ16) {
    // cos16/sin16 return [-32767..32767]; multiply by radiusQ16 >> 15 -> signed offset in Q16.
    const fl::i32 dx = static_cast<fl::i32>((static_cast<fl::i64>(cos16(ang16)) * radiusQ16) >> 15);
    const fl::i32 dy = static_cast<fl::i32>((static_cast<fl::i64>(sin16(ang16)) * radiusQ16) >> 15);
    const fl::u32 x = static_cast<fl::u32>((8 << 16) + dx);
    const fl::u32 y = static_cast<fl::u32>((8 << 16) + dy);
    const fl::u16 n = inoise16(x, y, zQ16);
    if (n <= 12000u) return 0u;
    if (n >= 53000u) return 65535u;
    // (n - 12000) * 65535 / 41000 ~= ((n - 12000) * 104754) >> 16
    const fl::u32 scaled = (static_cast<fl::u32>(n - 12000u) * 104754u) >> 16;
    return scaled > 65535u ? 65535u : static_cast<fl::u16>(scaled);
}

// Fast integer exp(-x) in Q8 (256 = 1.0) for x in [0..6.4] encoded as xQ8 (256 = 1.0).
// 53-entry LUT at 0.125 (32 in Q8) intervals -> 0 soft-float expf() calls!
inline fl::u32 expNegQ8(fl::u32 xQ8) {
    static const fl::u16 kLut[53] = {
        256, 226, 199, 176, 155, 137, 121, 107,
         94,  83,  73,  65,  57,  50,  44,  39,
         35,  31,  27,  24,  21,  18,  16,  14,
         13,  11,  10,   9,   8,   7,   6,   5,
          5,   4,   4,   3,   3,   2,   2,   2,
          2,   1,   1,   1,   1,   1,   1,   1,
          1,   1,   0,   0,   0
    };
    const fl::u32 idx = xQ8 >> 5; // / 32 (step 0.125)
    if (idx >= 51u) return 0u;
    const fl::u32 frac = xQ8 & 31u;
    const fl::u32 a = kLut[idx];
    const fl::u32 b = kLut[idx + 1u];
    return a - (((a - b) * frac) >> 5);
}

inline fl::u16 radToAngle16(float rad) {
    const float turns = rad * (1.0f / kTau);
    const float f = turns - fl::floor(turns);
    return static_cast<fl::u16>(f * 65536.0f);
}

inline fl::u16 turnsToU16(float turns) {
    const float f = turns - fl::floor(turns);
    return static_cast<fl::u16>(f * 65536.0f);
}

void scaleAll(fl::span<CRGB16> out, float k) {
    const fl::u32 g = hdGainRaw(k);
    for (CRGB16 &c : out)
        hdScaleRaw(c, g);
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

/// Owns a square 2D grid, lets a 2D effect draw into it, then samples a circle
/// of the grid into 8.8 ring pixels via precomputed GridTaps.
class GridRing {
  public:
    GridRing(int n, float radiusFrac, int gridSize)
        : mGridSize(gridSize),
          mXy(fl::XYMap::constructRectangularGrid(gridSize, gridSize)),
          mGrid(gridSize * gridSize), mRadiusFrac(radiusFrac) {
        mTaps.resize(n);
        const float c = (gridSize - 1) * 0.5f;
        const float r = radiusFrac * (gridSize * 0.5f - 1.0f);
        for (int i = 0; i < n; ++i) {
            const float a = kTau * i / n;
            mTaps[i] = makeGridTap(gridSize, gridSize,
                                   fl::vec2f(c + fl::cos(a) * r, c + fl::sin(a) * r));
        }
    }
    const fl::XYMap &xy() const { return mXy; }
    float centre() const { return (mGridSize - 1) * 0.5f; }
    float radius() const { return mRadiusFrac * (mGridSize * 0.5f - 1.0f); }

    void render(fl::Fx2d &fx, fl::u32 tMs, fl::span<CRGB16> out) {
        fx.draw(fl::DrawContext(tMs, fl::span<CRGB>(mGrid)));
        const int n = static_cast<int>(out.size());
        const int m = static_cast<int>(mTaps.size());
        const int lim = n < m ? n : m;
        const CRGB *g = mGrid.data();
        for (int i = 0; i < lim; ++i)
            out[i] = hdSampleGridTap(g, mTaps[i]);
    }

  private:
    int mGridSize;
    fl::XYMap mXy;
    fl::vector<CRGB> mGrid;
    fl::vector<GridTap> mTaps;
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
        if (n <= 0)
            return;
        const fl::u32 step1 = ringStepQ32(n);
        const fl::u32 step2 = step1 * 2u;
        const fl::u32 step3 = step1 * 3u;
        const fl::u32 step5 = step1 * 5u;
        const fl::u32 step7 = step1 * 7u;
        fl::u32 p3 = static_cast<fl::u32>(radToAngle16(t * 0.38f)) << 16;
        fl::u32 p5 = static_cast<fl::u32>(radToAngle16(-t * 0.28f + 1.3f)) << 16;
        fl::u32 p2 = static_cast<fl::u32>(radToAngle16(t * 0.20f + 4.0f)) << 16;
        fl::u32 p7 = static_cast<fl::u32>(radToAngle16(-t * 0.44f + 2.2f)) << 16;

        const fl::u16 palOff = turnsToU16(0.15f + t * 0.011f);
        const fl::u32 briBase = hdGainRaw(0.30f + 0.20f * s.level); // Q8
        const float foamEdgeF = 0.62f - 0.25f * s.level - 0.15f * s.bloom;
        const fl::i32 foamEdge = static_cast<fl::i32>(hdClamp01(foamEdgeF) * 65535.0f);
        const fl::i32 foamSpan = 64225 - foamEdge; // 0.98 * 65535
        const fl::i32 invFoamSpanQ16 = foamSpan > 0 ? (256 * 65536) / foamSpan : (256 * 65536);
        const fl::u32 foamScale = hdGainRaw(0.45f + 0.5f * s.level); // Q8
        const CRGB16 foamColor = hdRgb(70, 190, 170);
        const CRGBPalette16 &pal = oceanPal();

        for (int i = 0; i < n; ++i) {
            // Integer harmonics in [-32767..32767], exact weights 40/25/25/10 -> sum in [-32767..32767]
            const fl::i32 w = (40 * sin16(static_cast<fl::u16>(p3 >> 16)) +
                               25 * sin16(static_cast<fl::u16>(p5 >> 16)) +
                               25 * sin16(static_cast<fl::u16>(p2 >> 16)) +
                               10 * sin16(static_cast<fl::u16>(p7 >> 16))) / 100;
            const fl::u32 u = static_cast<fl::u32>(w + 32768); // [0..65535]
            const fl::u16 palIdx = static_cast<fl::u16>(palOff + ((u * 39322u) >> 16)); // 0.6 * u
            const fl::u16 bri = static_cast<fl::u16>(briBase + ((u * 115u) >> 16));     // + 0.45 * u (Q8)
            CRGB16 c = hdPalRaw(pal, palIdx, bri);
            const fl::u32 foam = smoothU8(static_cast<fl::i32>(u), foamEdge, invFoamSpanQ16);
            if (foam > 0u) {
                hdAddRaw(c, foamColor, (foam * foamScale) >> 8);
            }
            out[i] = c;
            p3 += step3;
            p5 += step5;
            p2 += step2;
            p7 += step7;
        }
    }
};

// ---------------------------------------------------------------- 2 Aurora

class AuroraVeil : public Concept {
  public:
    const char *name() const override { return "Aurora Veil"; }

  protected:
    float pace() const override { return 1.0f; }
    void draw(const FrameInfo &f, float t, fl::u32, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        const int n = static_cast<int>(out.size());
        if (n <= 0)
            return;
        const fl::u32 stepQ32 = ringStepQ32(n);
        fl::u32 angQ32 = static_cast<fl::u32>(turnsToU16(t * 0.015f)) << 16;

        const fl::u32 r1Q16 = static_cast<fl::u32>(1.7f * 65536.0f);
        const fl::u32 r2Q16 = static_cast<fl::u32>((4.5f + 1.5f * s.treble) * 65536.0f);
        const fl::u32 z1Q16 = static_cast<fl::u32>(fl::fmod(t * 0.09f, 256.0f) * 65536.0f);
        const fl::u32 z2Q16 = static_cast<fl::u32>(fl::fmod(t * 0.15f + 50.0f, 256.0f) * 65536.0f);

        constexpr fl::i32 kEdge0 = 19661; // 0.30 * 65535
        constexpr fl::i32 kInvSpanQ16 = (256 * 65536) / (55705 - 19661); // 0.85 - 0.30
        const fl::u32 briBase = 24u; // gentle glow floor
        const fl::u32 briSlope = hdGainRaw(0.55f + 0.40f * s.mid + 0.20f * s.bloom); // Q8
        const fl::u16 palOff = turnsToU16(t * 0.008f);
        const CRGBPalette16 &pal = auroraPal();

        for (int i = 0; i < n; ++i) {
            const fl::u16 ang = static_cast<fl::u16>(angQ32 >> 16);
            const fl::u32 n1 = ringNoiseInt(ang, r1Q16, z1Q16);
            const fl::u32 n2 = ringNoiseInt(ang, r2Q16, z2Q16);
            const fl::i32 mix = static_cast<fl::i32>((n1 * 7u + n2 * 3u) / 10u);
            const fl::u32 curtain = smoothU8(mix, kEdge0, kInvSpanQ16); // [0..256]
            const fl::u16 bri = static_cast<fl::u16>(briBase + ((curtain * briSlope) >> 8));
            const fl::u16 palIdx = static_cast<fl::u16>(palOff + ((n1 * 39322u) >> 16));
            out[i] = hdPalRaw(pal, palIdx, bri);
            angQ32 += stepQ32;
        }
    }
};

// ------------------------------------------------------ 3/4/5 Animartrix

class AnimartrixConcept : public Concept {
  public:
    AnimartrixConcept(const char *label, fl::AnimartrixAnim anim, int n,
                      float pace, int gridSize = 12)
        : mLabel(label), mPace(pace), mRing(n, 1.0f, gridSize) {
        mFx = fl::make_shared<fl::Animartrix>(mRing.xy(), anim);
    }
    const char *name() const override { return mLabel; }

  protected:
    float pace() const override { return mPace; }
    void draw(const FrameInfo &f, float, fl::u32 tMs, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        mRing.render(*mFx, tMs, out);
        // Lift dark Animartrix baselines so low-end WS2812B stays luminous (~18-35% MeanL)
        scaleAll(out, 1.85f + 0.30f * s.level + 0.25f * s.bloom);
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
        : mLabel(label), mSwirl(swirl), mRing(n, 0.72f, 8) {
        fl::FluidSimConfig cfg;
        cfg.colorMode = mode;
        cfg.dissipation = 0.985f;
        cfg.jetSpeed = 0.36f;
        cfg.splatRadius = 1.4f;
        cfg.iterations = 3;
        mFluid = fl::make_shared<fl::FluidSim>(mRing.xy(), cfg);
    }
    const char *name() const override { return mLabel; }

  protected:
    float pace() const override { return 1.20f; }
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
            const float a = t * 0.11f + k * kTau / 3.0f;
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
    explicit HeartbeatRipples(int n) : mRing(n, 0.62f, 20) {
        fl::WaveFx::Args args;
        args.factor = fl::SuperSample::SUPER_SAMPLE_NONE;
        args.half_duplex = true;
        args.speed = 0.08f;
        args.dampening = 1.8f;
        args.crgbMap = fl::make_shared<fl::WaveCrgbGradientMap>(ripplePal());
        mWave = fl::make_shared<fl::WaveFx>(mRing.xy(), args);
    }
    const char *name() const override { return "Heartbeat Ripples"; }

  protected:
    float pace() const override { return 1.0f; }
    void injectDrop(float turns, float amp) {
        const float c = mRing.centre();
        const float r = mRing.radius();
        const int x = static_cast<int>(c + fl::cos(turns * kTau) * r);
        const int y = static_cast<int>(c + fl::sin(turns * kTau) * r);
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const float w = (dx == 0 && dy == 0) ? 1.0f
                                : (dx == 0 || dy == 0) ? 0.60f
                                                       : 0.35f;
                mWave->addf(x + dx, y + dy, amp * w);
            }
        }
    }
    void draw(const FrameInfo &f, float t, fl::u32 tMs, fl::span<CRGB16> out) override {
        const SwellState &s = *f.sound;
        constexpr float kDropDuration = 0.55f;
        // Beats trigger smooth rising ripples; silence still lets one swell
        // gently now and then, without single-frame white step impulses.
        const bool idleDrop = (t - mLastDropT) > 2.6f;
        if (!mDropActive && (s.beat || idleDrop)) {
            mLastDropT = t;
            mDropStartT = t;
            mDropActive = true;
            mDropTurn = fract(mDropTurn + 0.381966f);
            mDropPeak = s.beat ? 0.42f + 0.14f * s.level : 0.42f;
        }
        if (mDropActive) {
            const float u = (t - mDropStartT) / kDropDuration;
            if (u >= 1.0f) {
                mDropActive = false;
            } else if (u >= 0.0f) {
                const float env = fl::sin(u * 3.14159265f);
                injectDrop(mDropTurn, env * mDropPeak * 0.07f);
            }
        }
        mRing.render(*mWave, tMs, out);
        // A warm rose undertow so the ring glows softly between ripples.
        const int n = static_cast<int>(out.size());
        if (n <= 0)
            return;
        const fl::u32 underRaw = hdGainRaw(0.45f + 0.14f * s.level + 0.12f * s.bloom);
        const fl::u32 step2 = ringStepQ32(n) * 2u;
        fl::u32 angQ32 = static_cast<fl::u32>(radToAngle16(t * 0.30f)) << 16;
        const CRGBPalette16 &rPal = rosePal();
        for (int i = 0; i < n; ++i) {
            hdScaleRaw(out[i], 512u); // 2.0x lift in 8.8 so ripples stay calm and smooth
            const fl::u16 ang = static_cast<fl::u16>(angQ32 >> 16);
            const fl::u16 idx = static_cast<fl::u16>(26214 + ((static_cast<fl::i32>(sin16(ang)) * 16384) >> 15));
            hdAddRaw(out[i], hdPalRaw(rPal, idx, 256u), underRaw);
            angQ32 += step2;
        }
    }

  private:
    float mLastDropT = -10.0f;
    float mDropStartT = -10.0f;
    float mDropTurn = 0.0f;
    float mDropPeak = 0.42f;
    bool mDropActive = false;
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
        if (n <= 0)
            return;
        const float balance = 0.6f * (s.bass - s.treble) +
                              0.8f * (s.warmth - 0.5f);
        const fl::i32 balShift = static_cast<fl::i32>(0.25f * balance * 65535.0f);
        const fl::u16 briRaw = static_cast<fl::u16>(hdGainRaw(0.50f + 0.35f * s.level));
        const fl::u32 seamScale = hdGainRaw(0.12f + 0.5f * s.bloom);
        const CRGB16 seamColor = hdRgb(255, 225, 190);
        const CRGBPalette16 &wPal = warmPal();
        const CRGBPalette16 &cPal = coolPal();

        const fl::u32 step1 = ringStepQ32(n);
        const fl::u32 step2 = step1 * 2u;
        const fl::u32 step3 = step1 * 3u;
        fl::u32 uQ32 = 0u;
        fl::u32 p2 = static_cast<fl::u32>(radToAngle16(t * 0.28f)) << 16;
        fl::u32 p3 = static_cast<fl::u32>(radToAngle16(-t * 0.14f)) << 16;
        const fl::u16 warmOff = turnsToU16(-t * 0.036f);
        const fl::u16 coolOff = turnsToU16(t * 0.032f);
        constexpr fl::i32 kEdge0 = 13107; // 0.2 * 65535
        constexpr fl::i32 kInvSpanQ16 = (256 * 65536) / (52428 - 13107); // 0.8 - 0.2

        for (int i = 0; i < n; ++i) {
            const fl::u16 u16 = static_cast<fl::u16>(uQ32 >> 16);
            // 0.8 rad in angle16 = 0.8 / 6.2831853 * 65536 = 8344; sin16 in [-32767..32767]
            const fl::i32 mod = (static_cast<fl::i32>(sin16(static_cast<fl::u16>(p3 >> 16))) * 8344) >> 15;
            const fl::i32 rawW = 32768 + static_cast<fl::i32>(sin16(static_cast<fl::u16>((p2 >> 16) + mod)));
            const fl::u32 w = smoothU8(rawW + balShift, kEdge0, kInvSpanQ16); // [0..256]
            const CRGB16 warm = hdPalRaw(wPal, static_cast<fl::u16>(u16 + warmOff), briRaw);
            const CRGB16 cool = hdPalRaw(cPal, static_cast<fl::u16>(u16 + coolOff), briRaw);
            CRGB16 c = hdLerpRaw(cool, warm, w);
            // seam = (1 - |w - 128| / 128)^4 in Q8
            const fl::i32 diff = static_cast<fl::i32>(w) - 128;
            const fl::u32 adiff = static_cast<fl::u32>(diff < 0 ? -diff : diff);
            const fl::u32 s1 = adiff >= 128u ? 0u : (256u - (adiff << 1));
            const fl::u32 s2 = (s1 * s1) >> 8;
            const fl::u32 s4 = (s2 * s2) >> 8;
            if (s4 > 0u) {
                hdAddRaw(c, seamColor, (s4 * seamScale) >> 8);
            }
            out[i] = c;
            uQ32 += step1;
            p2 += step2;
            p3 += step3;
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
        if (n <= 0)
            return;
        const float bands[3] = {s.bass, s.mid, s.treble};
        const CRGB16 tint[3] = {hdRgb(255, 30, 90), hdRgb(255, 170, 30),
                                hdRgb(90, 210, 255)};
        fl::u16 centreU16[3];
        fl::u32 invWidthQ12[3];
        fl::u32 lobeGain[3];
        for (int k = 0; k < 3; ++k) {
            const float dir = (k == 1) ? -1.0f : 1.0f;
            centreU16[k] = turnsToU16(k / 3.0f + dir * t * 0.032f);
            const float width = 0.035f + 0.11f * bands[k];
            // We want d = (dist_u16 / 65536) / width -> d_Q8 = (dist_u16 * invWidthQ12) >> 20
            invWidthQ12[k] = static_cast<fl::u32>(4096.0f / width);
            lobeGain[k] = hdGainRaw(0.20f + 0.80f * bands[k]);
        }
        const fl::u16 briRaw = static_cast<fl::u16>(hdGainRaw((95.0f + 55.0f * s.level) * (1.0f / 255.0f)));
        const fl::u16 palOff = turnsToU16(t * 0.018f);
        const fl::u32 stepQ32 = ringStepQ32(n);
        const CRGBPalette16 &rPal = rainbowPal();
        fl::u32 uQ32 = 0u;

        for (int i = 0; i < n; ++i) {
            const fl::u16 u16 = static_cast<fl::u16>(uQ32 >> 16);
            CRGB16 c = hdPalRaw(rPal, static_cast<fl::u16>(u16 + palOff), briRaw);
            const fl::u32 luma =
                (c.r.raw() * 54u + c.g.raw() * 183u + c.b.raw() * 19u) >> 8;
            const fl::u16 l16 = hdSat(luma);
            const CRGB16 grey(u8x8::from_raw(l16), u8x8::from_raw(l16), u8x8::from_raw(l16));
            c = hdLerpRaw(c, grey, 64u); // 0.25 in Q8
            for (int k = 0; k < 3; ++k) {
                fl::u16 dist = static_cast<fl::u16>(u16 - centreU16[k]);
                if (dist > 32768u) dist = static_cast<fl::u16>(65536u - dist);
                const fl::u32 dQ8 = (static_cast<fl::u32>(dist) * invWidthQ12[k]) >> 20;
                if (dQ8 < 650u) { // d < 2.54 => d^2 < 6.45
                    const fl::u32 d2Q8 = (dQ8 * dQ8) >> 8;
                    const fl::u32 g = expNegQ8(d2Q8);
                    if (g > 0u) {
                        hdAddRaw(c, tint[k], (g * lobeGain[k]) >> 8);
                    }
                }
            }
            out[i] = c;
            uQ32 += stepQ32;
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
        "Molten Glass", fl::AnimartrixAnim::LAVA1, n, 0.72f, 12));
    r.push_back(fl::make_shared<AnimartrixConcept>(
        "Polar Drift", fl::AnimartrixAnim::POLAR_WAVES, n, 0.20f, 12));
    r.push_back(fl::make_shared<AnimartrixConcept>(
        "Moonlit Water", fl::AnimartrixAnim::WATER, n, 0.20f, 8));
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
