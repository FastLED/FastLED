// IWYU pragma: private

#include "fl/fx/2d/fluid_sim.h"
#include "colorutils.h"
#include "fl/math/math.h"
#include "fl/stl/algorithm.h"

namespace fl {

namespace {

bool isFiniteFloat(float v) FL_NO_EXCEPT {
    return (v == v) && ((v - v) == 0.0f);
}

bool computeSplatBounds(float x, float y, float radius, u16 w, u16 h,
                        float &invR2Out, i32 &i0Out, i32 &i1Out,
                        i32 &j0Out, i32 &j1Out) FL_NO_EXCEPT {
    if (!isFiniteFloat(x) || !isFiniteFloat(y) || !isFiniteFloat(radius) ||
        radius <= 0.0f) {
        return false;
    }
    const float r2 = radius * radius;
    if (!(r2 > 0.0f)) {
        return false;
    }
    const float invR2 = 1.0f / r2;
    if (!isFiniteFloat(invR2)) {
        return false;
    }
    const float span = 3.0f * radius;
    const float maxW = static_cast<float>(w);
    const float maxH = static_cast<float>(h);
    const float minXf = fl::max(1.0f, x - span);
    const float maxXf = fl::min(maxW, x + span + 1.0f);
    const float minYf = fl::max(1.0f, y - span);
    const float maxYf = fl::min(maxH, y + span + 1.0f);
    if (!isFiniteFloat(minXf) || !isFiniteFloat(maxXf) ||
        !isFiniteFloat(minYf) || !isFiniteFloat(maxYf) ||
        minXf > maxXf || minYf > maxYf) {
        return false;
    }
    invR2Out = invR2;
    i0Out = static_cast<i32>(minXf);
    i1Out = static_cast<i32>(maxXf);
    j0Out = static_cast<i32>(minYf);
    j1Out = static_cast<i32>(maxYf);
    return true;
}

} // namespace

FluidSim::FluidSim(const XYMap &xyMap, const FluidSimConfig &config) FL_NO_EXCEPT
    : Fx2d(xyMap),
      mConfig(config) {
    initGrid(xyMap.getWidth(), xyMap.getHeight());
}

void FluidSim::releaseFields() FL_NO_EXCEPT {
    mU.clear();
    mV.clear();
    mU0.clear();
    mV0.clear();
    mD.clear();
    mD0.clear();
    mP.clear();
    mDiv.clear();
    mW = 0;
    mH = 0;
    mStride = 0;
    mCells = 0;
    mHasLastTime = false;
    mLastTimeMs = 0;
    mValid = false;
}

void FluidSim::initGrid(u16 w, u16 h) FL_NO_EXCEPT {
    releaseFields();
    // Guard against padded u16 loop bounds (i <= mW, j <= mH, +2 ghost border).
    if (w == 0 || h == 0 || w > 65533u || h > 65533u) {
        return;
    }
    const size_t paddedW = static_cast<size_t>(w) + 2u;
    const size_t paddedH = static_cast<size_t>(h) + 2u;
    if (paddedH > static_cast<size_t>(-1) / paddedW) {
        return;
    }
    const size_t cells = paddedW * paddedH;

    mU.resize(cells, 0.0f);
    mV.resize(cells, 0.0f);
    mU0.resize(cells, 0.0f);
    mV0.resize(cells, 0.0f);
    mD.resize(cells, 0.0f);
    mD0.resize(cells, 0.0f);
    mP.resize(cells, 0.0f);
    mDiv.resize(cells, 0.0f);

    if (mU.size() != cells || mV.size() != cells ||
        mU0.size() != cells || mV0.size() != cells ||
        mD.size() != cells || mD0.size() != cells ||
        mP.size() != cells || mDiv.size() != cells) {
        releaseFields();
        return;
    }

    mW = w;
    mH = h;
    mStride = static_cast<u32>(paddedW);
    mCells = cells;
    mValid = true;
}

void FluidSim::clear() FL_NO_EXCEPT {
    if (!mValid) {
        return;
    }
    for (size_t i = 0; i < mCells; ++i) {
        mU[i] = 0.0f;
        mV[i] = 0.0f;
        mU0[i] = 0.0f;
        mV0[i] = 0.0f;
        mD[i] = 0.0f;
        mD0[i] = 0.0f;
        mP[i] = 0.0f;
        mDiv[i] = 0.0f;
    }
    mHasLastTime = false;
    mLastTimeMs = 0;
}

void FluidSim::addForce(float dt, float x, float y, float fx, float fy,
                        float radius) FL_NO_EXCEPT {
    if (!mValid || !isFiniteFloat(dt) || dt <= 0.0f ||
        !isFiniteFloat(fx) || !isFiniteFloat(fy)) {
        return;
    }
    float invR2 = 0.0f;
    i32 i0 = 0, i1 = 0, j0 = 0, j1 = 0;
    if (!computeSplatBounds(x, y, radius, mW, mH, invR2, i0, i1, j0, j1)) {
        return;
    }
    for (i32 j = j0; j <= j1; ++j) {
        const float dy = static_cast<float>(j) - y;
        for (i32 i = i0; i <= i1; ++i) {
            const float dx = static_cast<float>(i) - x;
            const float w = fl::expf(-(dx * dx + dy * dy) * invR2);
            if (w < 0.001f) {
                continue;
            }
            const size_t idx = ix(static_cast<u16>(i), static_cast<u16>(j));
            mU[idx] += dt * fx * w;
            mV[idx] += dt * fy * w;
        }
    }
}

void FluidSim::addDensity(float dt, float x, float y, float amount,
                          float radius) FL_NO_EXCEPT {
    if (!mValid || !isFiniteFloat(dt) || dt <= 0.0f || !isFiniteFloat(amount)) {
        return;
    }
    float invR2 = 0.0f;
    i32 i0 = 0, i1 = 0, j0 = 0, j1 = 0;
    if (!computeSplatBounds(x, y, radius, mW, mH, invR2, i0, i1, j0, j1)) {
        return;
    }
    for (i32 j = j0; j <= j1; ++j) {
        const float dy = static_cast<float>(j) - y;
        for (i32 i = i0; i <= i1; ++i) {
            const float dx = static_cast<float>(i) - x;
            const float w = fl::expf(-(dx * dx + dy * dy) * invR2);
            if (w < 0.001f) {
                continue;
            }
            const size_t idx = ix(static_cast<u16>(i), static_cast<u16>(j));
            mD[idx] += dt * amount * w;
        }
    }
}

float FluidSim::density(u16 x, u16 y) const FL_NO_EXCEPT {
    if (!mValid || x >= mW || y >= mH) {
        return 0.0f;
    }
    return mD[ix(static_cast<u16>(x + 1u), static_cast<u16>(y + 1u))];
}

float FluidSim::peakDensity() const FL_NO_EXCEPT {
    if (!mValid) {
        return 0.0f;
    }
    float peak = 0.0f;
    for (u16 y = 1; y <= mH; ++y) {
        for (u16 x = 1; x <= mW; ++x) {
            const float d = mD[ix(x, y)];
            if (d > peak) {
                peak = d;
            }
        }
    }
    return peak;
}

void FluidSim::step(float dt) FL_NO_EXCEPT {
    if (!mValid || dt <= 0.0f) {
        return;
    }
    const u16 iter = mConfig.iterations > 0 ? mConfig.iterations : 1u;
    velStep(dt, mConfig.viscosity, iter);
    densStep(dt, mConfig.diffusion, mConfig.dissipation, iter);
}

void FluidSim::injectDefaultJets(float tSeconds, float dt) FL_NO_EXCEPT {
    const float jet = mConfig.jetSpeed;
    const float mag = mConfig.forceStrength;
    const float radius = mConfig.splatRadius;
    const float dyeRate = mConfig.dyeEnergy;
    for (u8 k = 0; k < 3; ++k) {
        const float phase = tSeconds * jet + static_cast<float>(k) * 2.094f;
        const float angle = fl::sinf(phase) * 1.7f + fl::cosf(phase * 0.7f);
        const float cx = (0.5f + 0.35f * fl::sinf(phase * 0.83f)) *
                         static_cast<float>(mW);
        const float cy = (0.5f + 0.35f * fl::cosf(phase * 0.61f)) *
                         static_cast<float>(mH);
        addForce(dt, cx, cy, fl::cosf(angle) * mag, fl::sinf(angle) * mag, radius);
        addDensity(dt, cx, cy, dyeRate, radius);
    }
}

void FluidSim::draw(DrawContext context) FL_NO_EXCEPT {
    if (mXyMap.getWidth() != mW || mXyMap.getHeight() != mH) {
        initGrid(mXyMap.getWidth(), mXyMap.getHeight());
    }
    if (!mValid || context.leds.empty()) {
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
        const float h = (remaining > kMaxStep) ? kMaxStep : remaining;
        remaining -= h;
        if (mConfig.autoInject) {
            injectDefaultJets(tSeconds, h);
        }
        step(h);
    }

    for (u16 y = 0; y < mH; ++y) {
        for (u16 x = 0; x < mW; ++x) {
            const float d = mD[ix(static_cast<u16>(x + 1u), static_cast<u16>(y + 1u))];
            const size_t ledIdx = mXyMap.mapToIndex(x, y);
            if (ledIdx < context.leds.size()) {
                context.leds[ledIdx] = mapDensityToColor(d);
            }
        }
    }
}

CRGB FluidSim::mapDensityToColor(float d) const FL_NO_EXCEPT {
    const float dBlack = mConfig.blackLevel;
    const float dRange = mConfig.densityRange > 1e-6f ? mConfig.densityRange : 0.300f;
    float v01 = (d > dBlack) ? (d - dBlack) / dRange : 0.0f;
    if (v01 > 1.0f) {
        v01 = 1.0f;
    }
    const u8 v = static_cast<u8>(v01 * 255.0f);
    if (mConfig.colorMode == FluidColorMode::Heat) {
        return HeatColor(v);
    }
    if (mConfig.colorMode == FluidColorMode::Ink) {
        return CRGB(v, static_cast<u8>(v / 3u),
                    static_cast<u8>((255.0f - static_cast<float>(v)) * v01));
    }
    return CRGB(static_cast<u8>(v / 2u), v,
                static_cast<u8>(static_cast<float>(v / 4u) + 40.0f * v01));
}

void FluidSim::velStep(float dt, float visc, u16 iter) FL_NO_EXCEPT {
    diffuse(1, mU0, mU, visc, dt, iter);
    diffuse(2, mV0, mV, visc, dt, iter);
    project(mU0, mV0, mP, mDiv, iter);
    advect(1, mU, mU0, mU0, mV0, dt);
    advect(2, mV, mV0, mU0, mV0, dt);
    project(mU, mV, mP, mDiv, iter);
}

void FluidSim::densStep(float dt, float diff, float dissipate, u16 iter) FL_NO_EXCEPT {
    diffuse(0, mD0, mD, diff, dt, iter);
    advect(0, mD, mD0, mU, mV, dt);
    const float clampedDiss = fl::clamp(dissipate, 0.0f, 1.0f);
    const float diss = fl::powf(clampedDiss, dt * 60.0f);
    for (size_t i = 0; i < mCells; ++i) {
        mD[i] *= diss;
    }
}

void FluidSim::linSolve(u8 b, fl::vector<float> &x, const fl::vector<float> &x0,
                        float a, float c, u16 iter) FL_NO_EXCEPT {
    const float cRecip = 1.0f / c;
    for (u16 k = 0; k < iter; ++k) {
        for (u16 j = 1; j <= mH; ++j) {
            for (u16 i = 1; i <= mW; ++i) {
                const size_t idx = ix(i, j);
                x[idx] = (x0[idx] + a * (x[idx - 1u] + x[idx + 1u] +
                                         x[idx - mStride] +
                                         x[idx + mStride])) *
                         cRecip;
            }
        }
        setBnd(b, x);
    }
}

void FluidSim::diffuse(u8 b, fl::vector<float> &x, const fl::vector<float> &x0,
                       float diff, float dt, u16 iter) FL_NO_EXCEPT {
    const float a = dt * diff * static_cast<float>(mW) * static_cast<float>(mW);
    linSolve(b, x, x0, a, 1.0f + 4.0f * a, iter);
}

void FluidSim::project(fl::vector<float> &u, fl::vector<float> &v,
                       fl::vector<float> &p, fl::vector<float> &div,
                       u16 iter) FL_NO_EXCEPT {
    const float h = 1.0f / static_cast<float>(mW);
    for (u16 j = 1; j <= mH; ++j) {
        for (u16 i = 1; i <= mW; ++i) {
            const size_t idx = ix(i, j);
            div[idx] = -0.5f * h *
                       (u[idx + 1u] - u[idx - 1u] + v[idx + mStride] -
                        v[idx - mStride]);
            p[idx] = 0.0f;
        }
    }
    setBnd(0, div);
    setBnd(0, p);
    linSolve(0, p, div, 1.0f, 4.0f, iter);
    for (u16 j = 1; j <= mH; ++j) {
        for (u16 i = 1; i <= mW; ++i) {
            const size_t idx = ix(i, j);
            u[idx] -= 0.5f * (p[idx + 1u] - p[idx - 1u]) / h;
            v[idx] -= 0.5f * (p[idx + mStride] - p[idx - mStride]) / h;
        }
    }
    setBnd(1, u);
    setBnd(2, v);
}

void FluidSim::advect(u8 b, fl::vector<float> &d, const fl::vector<float> &d0,
                      const fl::vector<float> &u, const fl::vector<float> &v,
                      float dt) FL_NO_EXCEPT {
    const float dt0x = dt * static_cast<float>(mW);
    const float dt0y = dt * static_cast<float>(mH);
    for (u16 j = 1; j <= mH; ++j) {
        for (u16 i = 1; i <= mW; ++i) {
            const size_t idx = ix(i, j);
            float x = static_cast<float>(i) - dt0x * u[idx];
            float y = static_cast<float>(j) - dt0y * v[idx];
            x = fl::clamp(x, 0.5f, static_cast<float>(mW) + 0.5f);
            y = fl::clamp(y, 0.5f, static_cast<float>(mH) + 0.5f);
            const u16 i0 = static_cast<u16>(x);
            const u16 j0 = static_cast<u16>(y);
            const u16 i1 = static_cast<u16>(i0 + 1u);
            const u16 j1 = static_cast<u16>(j0 + 1u);
            const float s1 = x - static_cast<float>(i0);
            const float s0 = 1.0f - s1;
            const float t1 = y - static_cast<float>(j0);
            const float t0 = 1.0f - t1;
            d[idx] = s0 * (t0 * d0[ix(i0, j0)] + t1 * d0[ix(i0, j1)]) +
                     s1 * (t0 * d0[ix(i1, j0)] + t1 * d0[ix(i1, j1)]);
        }
    }
    setBnd(b, d);
}

void FluidSim::setBnd(u8 b, fl::vector<float> &x) FL_NO_EXCEPT {
    for (u16 i = 1; i <= mW; ++i) {
        x[ix(i, 0)] = (b == 2) ? -x[ix(i, 1)] : x[ix(i, 1)];
        x[ix(i, static_cast<u16>(mH + 1u))] = (b == 2) ? -x[ix(i, mH)] : x[ix(i, mH)];
    }
    for (u16 j = 1; j <= mH; ++j) {
        x[ix(0, j)] = (b == 1) ? -x[ix(1, j)] : x[ix(1, j)];
        x[ix(static_cast<u16>(mW + 1u), j)] = (b == 1) ? -x[ix(mW, j)] : x[ix(mW, j)];
    }
    x[ix(0, 0)] = 0.5f * (x[ix(1, 0)] + x[ix(0, 1)]);
    x[ix(0, static_cast<u16>(mH + 1u))] =
        0.5f * (x[ix(1, static_cast<u16>(mH + 1u))] + x[ix(0, mH)]);
    x[ix(static_cast<u16>(mW + 1u), 0)] =
        0.5f * (x[ix(mW, 0)] + x[ix(static_cast<u16>(mW + 1u), 1)]);
    x[ix(static_cast<u16>(mW + 1u), static_cast<u16>(mH + 1u))] =
        0.5f * (x[ix(mW, static_cast<u16>(mH + 1u))] +
                x[ix(static_cast<u16>(mW + 1u), mH)]);
}

} // namespace fl
