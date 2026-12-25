/// @file    fluid_sim.h
/// @brief   2D incompressible Navier-Stokes (Stable Fluids) Fx2d effect
///
/// Implements Jos Stam's "Stable Fluids" (SIGGRAPH 1999) solver — semi-Lagrangian
/// advection, implicit Gauss-Seidel diffusion, and divergence-free pressure
/// projection — packaged as a reusable fl::Fx2d effect.

#pragma once

#include "fl/fx/2d/fluid_solver.h"
#include "fl/fx/fx2d.h"
#include "fl/math/xymap.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/stdint.h"
#include "fl/stl/string.h"

namespace fl {

namespace detail {
// RISC-V without the F extension (ESP32-C2/C3/C6/H2) calls a library routine
// for every float operation, so the solver runs on integer cells there.
#if defined(__riscv) && !defined(__riscv_flen)
using FluidOps = FluidFixedOps;
#else
using FluidOps = FluidFloatOps;
#endif
} // namespace detail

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
/// Uses a padded (W+2)x(H+2) scalar grid with 8 four-byte fields: s12.20 fixed
/// point on RISC-V parts without an FPU, where velocity and density saturate
/// at +/-512, and float everywhere else. Supports both autonomous multi-jet
/// injection via Fx2d::draw() and direct manual splatting via addForce() /
/// addDensity() / step().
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
    bool valid() const FL_NO_EXCEPT { return mSolver.valid(); }

    FluidSimConfig &config() FL_NO_EXCEPT { return mConfig; }
    const FluidSimConfig &config() const FL_NO_EXCEPT { return mConfig; }

  private:
    void injectDefaultJets(float tSeconds, float dt) FL_NO_EXCEPT;

    FluidSimConfig mConfig;
    u32 mLastTimeMs = 0;
    bool mHasLastTime = false;
    detail::FluidSolver<detail::FluidOps> mSolver;
};

} // namespace fl
