/// @file    fluid_sim.h
/// @brief   2D incompressible Navier-Stokes (Stable Fluids) Fx2d effect
///
/// Implements Jos Stam's "Stable Fluids" (SIGGRAPH 1999) solver — semi-Lagrangian
/// advection, implicit Gauss-Seidel diffusion, and divergence-free pressure
/// projection — packaged as a reusable fl::Fx2d effect.

#pragma once

#include "fl/fx/fx2d.h"
#include "fl/math/xymap.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/stdint.h"
#include "fl/stl/string.h"
#include "fl/stl/vector.h"

namespace fl {

FASTLED_SHARED_PTR(FluidSim);

/// Color mapping modes for rendering scalar fluid density to CRGB.
enum class FluidColorMode : u8 {
    Heat = 0,
    Ink = 1,
    Aurora = 2,
};

/// Tunable simulation and rendering parameters for FluidSim.
struct FluidSimConfig {
    float viscosity = 0.0001f;
    float diffusion = 0.0001f;
    float dissipation = 0.995f;
    float forceStrength = 12.0f;
    float splatRadius = 2.5f;
    float jetSpeed = 0.35f;
    float dyeEnergy = 0.9f;
    u16 iterations = 12;
    FluidColorMode colorMode = FluidColorMode::Heat;
    bool autoInject = true;
    float blackLevel = 0.020f;
    float densityRange = 0.300f;
};

/// 2D Stable-Fluids Navier-Stokes effect (Jos Stam 1999).
///
/// Uses a padded (W+2)x(H+2) scalar grid with 8 float fields. Supports both
/// autonomous multi-jet injection via Fx2d::draw() and direct manual splatting
/// via addForce() / addDensity() / step().
class FluidSim : public Fx2d {
  public:
    FluidSim(const XYMap &xyMap,
             const FluidSimConfig &config = FluidSimConfig()) FL_NO_EXCEPT;
    FluidSim(const FluidSim &) FL_NO_EXCEPT = delete;
    FluidSim &operator=(const FluidSim &) FL_NO_EXCEPT = delete;
    FluidSim(FluidSim &&) FL_NO_EXCEPT = delete;
    FluidSim &operator=(FluidSim &&) FL_NO_EXCEPT = delete;

    void draw(DrawContext context) FL_NO_EXCEPT override;
    fl::string fxName() const FL_NO_EXCEPT override { return "FluidSim"; }

    /// Reset all velocity, density, and pressure fields to zero.
    void clear() FL_NO_EXCEPT;

    /// Advance one solver step of duration dt seconds.
    void step(float dt) FL_NO_EXCEPT;

    /// Inject a Gaussian force impulse (fx, fy) centered at 1-based grid (x, y).
    void addForce(float dt, float x, float y, float fx, float fy,
                  float radius) FL_NO_EXCEPT;

    /// Inject a Gaussian dye density rate centered at 1-based grid (x, y).
    void addDensity(float dt, float x, float y, float amount,
                    float radius) FL_NO_EXCEPT;

    /// Read interior cell density at 0-based matrix coordinates (x, y).
    float density(u16 x, u16 y) const FL_NO_EXCEPT;

    /// Maximum density across all interior cells.
    float peakDensity() const FL_NO_EXCEPT;

    /// True if all solver backing fields were allocated successfully.
    bool valid() const FL_NO_EXCEPT { return mValid; }

    FluidSimConfig &config() FL_NO_EXCEPT { return mConfig; }
    const FluidSimConfig &config() const FL_NO_EXCEPT { return mConfig; }

  private:
    size_t ix(u16 i, u16 j) const FL_NO_EXCEPT {
        return static_cast<size_t>(i) +
               static_cast<size_t>(mStride) * static_cast<size_t>(j);
    }

    void initGrid(u16 w, u16 h) FL_NO_EXCEPT;
    void releaseFields() FL_NO_EXCEPT;
    void injectDefaultJets(float tSeconds, float dt) FL_NO_EXCEPT;
    void velStep(float dt, float visc, u16 iter) FL_NO_EXCEPT;
    void densStep(float dt, float diff, float dissipate, u16 iter) FL_NO_EXCEPT;
    void linSolve(u8 b, fl::vector<float> &x, const fl::vector<float> &x0,
                  float a, float c, u16 iter) FL_NO_EXCEPT;
    void diffuse(u8 b, fl::vector<float> &x, const fl::vector<float> &x0,
                 float diff, float dt, u16 iter) FL_NO_EXCEPT;
    void project(fl::vector<float> &u, fl::vector<float> &v,
                 fl::vector<float> &p, fl::vector<float> &div,
                 u16 iter) FL_NO_EXCEPT;
    void advect(u8 b, fl::vector<float> &d, const fl::vector<float> &d0,
                const fl::vector<float> &u, const fl::vector<float> &v,
                float dt) FL_NO_EXCEPT;
    void setBnd(u8 b, fl::vector<float> &x) FL_NO_EXCEPT;
    CRGB mapDensityToColor(float d) const FL_NO_EXCEPT;

    FluidSimConfig mConfig;
    u16 mW = 0;
    u16 mH = 0;
    u32 mStride = 0;
    size_t mCells = 0;
    u32 mLastTimeMs = 0;
    bool mHasLastTime = false;
    bool mValid = false;

    fl::vector<float> mU;
    fl::vector<float> mV;
    fl::vector<float> mU0;
    fl::vector<float> mV0;
    fl::vector<float> mD;
    fl::vector<float> mD0;
    fl::vector<float> mP;
    fl::vector<float> mDiv;
};

} // namespace fl
