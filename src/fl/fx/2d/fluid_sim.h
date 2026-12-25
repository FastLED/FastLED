/// @file    fluid_sim.h
/// @brief   2D incompressible Navier-Stokes (Stable Fluids) Fx2d effect
///
/// Implements Jos Stam's "Stable Fluids" (SIGGRAPH 1999) solver — semi-Lagrangian
/// advection, implicit Gauss-Seidel diffusion, and divergence-free pressure
/// projection — packaged as a reusable fl::Fx2d effect.

#pragma once

/// Set to 1 to compile in vorticity confinement, which keeps small vortices
/// spinning longer. Off by default; when off it adds no code and no memory.
///
/// This must be a build flag, so that the library's own .cpp files see it:
///
///     fbuild or platformio.ini:
///         build_flags = -DFL_FLUIDSIM_VORTICITY_CONFINEMENT=1
///     arduino-cli:
///         arduino-cli compile --build-property
///             "compiler.cpp.extra_flags=-DFL_FLUIDSIM_VORTICITY_CONFINEMENT=1"
///
/// A #define in the sketch does not work: the Arduino IDE compiles the library
/// separately, and the build then stops with an undefined reference that names
/// this flag. The Arduino IDE has no field for build flags. Either change the
/// 0 below to 1 in the installed library, or use one of the tools above.
///
/// With the flag on, FluidSim::setVorticityConfinement() sets the strength.
#ifndef FL_FLUIDSIM_VORTICITY_CONFINEMENT
#define FL_FLUIDSIM_VORTICITY_CONFINEMENT 0
#endif

#include "fl/fx/2d/fluid_solver.h"
#if FL_FLUIDSIM_VORTICITY_CONFINEMENT
#include "fl/fx/2d/vorticity_confinement.h"
#endif
#include "fl/fx/fx2d.h"
#include "fl/math/xymap.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/static_assert.h"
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

#if FL_FLUIDSIM_VORTICITY_CONFINEMENT
using FluidVorticity = VorticityConfinement<FluidOps>;
#else
using FluidVorticity = NoVorticity;
#endif
} // namespace detail

// Marks the class name when confinement is on, and with it every symbol that
// names the class. A sketch and a library built with different settings disagree
// about the size of FluidSim; the mark turns that into a link error instead of
// memory corruption, also for a FluidSim that was constructed elsewhere.
#if FL_FLUIDSIM_VORTICITY_CONFINEMENT &&                                       \
    (defined(__GNUC__) || defined(__clang__))
#define FL_FLUIDSIM_BUILD_TAG                                                  \
    __attribute__((                                                            \
        abi_tag("set_FL_FLUIDSIM_VORTICITY_CONFINEMENT_as_a_build_flag")))
#else
#define FL_FLUIDSIM_BUILD_TAG
#endif

class FL_FLUIDSIM_BUILD_TAG FluidSim; // clang allows the mark only here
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

#if FL_FLUIDSIM_VORTICITY_CONFINEMENT
    /// Strength of the vorticity confinement force, per second. Default 5; 0
    /// turns it off. Higher values keep small swirls alive longer. The force
    /// aims at nine tenths of the energy that advection removes at most, and
    /// never returns more than all of it, so a high value cannot make the
    /// simulation blow up; at 60 fps values above about 5 change little.
    void setVorticityConfinement(float strength) FL_NO_EXCEPT;
    float vorticityConfinement() const FL_NO_EXCEPT;
#else
    template <typename T> void setVorticityConfinement(T) FL_NO_EXCEPT {
        FL_STATIC_ASSERT(sizeof(T) == 0,
                         "FluidSim::setVorticityConfinement() needs the build "
                         "flag -DFL_FLUIDSIM_VORTICITY_CONFINEMENT=1. A #define "
                         "in the sketch is not enough; see fluid_sim.h.");
    }
#endif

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
    detail::FluidSolver<detail::FluidOps, detail::FluidVorticity> mSolver;
};

} // namespace fl
