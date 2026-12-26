// IWYU pragma: private

#include "fl/fx/2d/fluid_sim.h"
#include "colorutils.h"
#include "fl/math/math.h"

namespace fl {

namespace {

CRGB densityColor(FluidColorMode mode, const detail::FluidOps::Ramp &ramp,
                  detail::FluidOps::Cell d) FL_NO_EXCEPT {
    using Ramp = detail::FluidOps::Ramp;
    const auto v01 = ramp(d);
    const u8 v = Ramp::mix(0, 255, v01);
    if (mode == FluidColorMode::Heat) {
        return HeatColor(v);
    }
    if (mode == FluidColorMode::Ink) {
        return CRGB(v, static_cast<u8>(v / 3u),
                    Ramp::mix(0, static_cast<u8>(255u - v), v01));
    }
    return CRGB(static_cast<u8>(v / 2u), v,
                Ramp::mix(static_cast<u8>(v / 4u), 40, v01));
}

} // namespace

FluidSim::FluidSim(const XYMap &xyMap, const FluidSimConfig &config) FL_NO_EXCEPT
    : Fx2d(xyMap),
      mConfig(config) {
    mSolver.resize(xyMap.getWidth(), xyMap.getHeight());
}

void FluidSim::clear() FL_NO_EXCEPT {
    mSolver.clear();
    mHasLastTime = false;
    mLastTimeMs = 0;
}

void FluidSim::addForce(float dt, float x, float y, float fx, float fy,
                        float radius) FL_NO_EXCEPT {
    mSolver.addForce(dt, x, y, fx, fy, radius);
}

void FluidSim::addDensity(float dt, float x, float y, float amount,
                          float radius) FL_NO_EXCEPT {
    mSolver.addDensity(dt, x, y, amount, radius);
}

float FluidSim::density(u16 x, u16 y) const FL_NO_EXCEPT {
    if (x >= mSolver.width() || y >= mSolver.height()) {
        return 0.0f;
    }
    return mSolver.density(x, y);
}

float FluidSim::peakDensity() const FL_NO_EXCEPT {
    detail::FluidOps::Cell peak(0);
    for (u16 y = 0; y < mSolver.height(); ++y) {
        for (u16 x = 0; x < mSolver.width(); ++x) {
            peak = fl::max(peak, mSolver.cell(x, y));
        }
    }
    return detail::FluidOps::toFloat(peak);
}

void FluidSim::step(float dt) FL_NO_EXCEPT {
    mSolver.step(dt, mConfig.viscosity, mConfig.diffusion, mConfig.dissipation,
                 mConfig.iterations);
}

#if FL_FLUIDSIM_VORTICITY_CONFINEMENT
void FluidSim::setVorticityConfinement(float strength) FL_NO_EXCEPT {
    mSolver.setStrength(strength);
}

float FluidSim::vorticityConfinement() const FL_NO_EXCEPT {
    return mSolver.strength();
}
#endif

void FluidSim::injectDefaultJets(float tSeconds, float dt) FL_NO_EXCEPT {
    const float jet = mConfig.jetSpeed;
    const float mag = mConfig.forceStrength;
    const float radius = mConfig.splatRadius;
    const float dyeRate = mConfig.dyeEnergy;
    for (u8 k = 0; k < 3; ++k) {
        const float phase = tSeconds * jet + static_cast<float>(k) * 2.094f;
        const float angle = fl::sinf(phase) * 1.7f + fl::cosf(phase * 0.7f);
        const float cx = (0.5f + 0.35f * fl::sinf(phase * 0.83f)) *
                         static_cast<float>(mSolver.width());
        const float cy = (0.5f + 0.35f * fl::cosf(phase * 0.61f)) *
                         static_cast<float>(mSolver.height());
        addForce(dt, cx, cy, fl::cosf(angle) * mag, fl::sinf(angle) * mag, radius);
        addDensity(dt, cx, cy, dyeRate, radius);
    }
}

void FluidSim::draw(DrawContext context) FL_NO_EXCEPT {
    const u16 w = mXyMap.getWidth();
    const u16 h = mXyMap.getHeight();
    if (w != mSolver.width() || h != mSolver.height()) {
        mSolver.resize(w, h);
        mHasLastTime = false;
        mLastTimeMs = 0;
    }
    if (!mSolver.valid() || context.leds.empty()) {
        return;
    }
    const u32 now = context.now;
    float dt = 0.016f;
    if (mHasLastTime) {
        dt = static_cast<float>(now - mLastTimeMs) * 0.001f;
    }
    mLastTimeMs = now;
    mHasLastTime = true;

    const float tSeconds = static_cast<float>(now) * 0.001f;
    const float kMaxStep = 0.05f;
    const u8 kMaxSubsteps = 4;
    float remaining = dt;
    for (u8 sub = 0; sub < kMaxSubsteps && remaining > 0.0f; ++sub) {
        const float subDt = (remaining > kMaxStep) ? kMaxStep : remaining;
        remaining -= subDt;
        if (mConfig.autoInject) {
            injectDefaultJets(tSeconds, subDt);
        }
        step(subDt);
    }

    const float range =
        mConfig.densityRange > 1e-6f ? mConfig.densityRange : 0.300f;
    const detail::FluidOps::Ramp ramp(mConfig.blackLevel, range);
    for (u16 y = 0; y < h; ++y) {
        for (u16 x = 0; x < w; ++x) {
            const size_t ledIdx = mXyMap.mapToIndex(x, y);
            if (ledIdx < context.leds.size()) {
                context.leds[ledIdx] =
                    densityColor(mConfig.colorMode, ramp, mSolver.cell(x, y));
            }
        }
    }
}

} // namespace fl
