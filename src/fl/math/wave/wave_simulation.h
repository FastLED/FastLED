/*
This is the WaveSimulation API. These classes allow flexible super sampling
to achieve much better visual quality. They will also run the simulator
update multiple times in order to achieve consistent speed between super
sampling factors.

A super sampling value of 2x will give the best results for the CPU consumption
as most artifacts will be averaged out at this resolution.

Based on works and code by Shawn Silverman.
*/

#pragma once

#include "fl/math/math.h" // for fl::min, fl::max
#include "fl/math/wave/wave_simulation_real.h"

#include "fl/math/grid.h"
#include "fl/stl/unique_ptr.h"  // For unique_ptr
#include "fl/math/supersample.h"
#include "fl/stl/int.h"
#include "fl/stl/span.h"
#include "fl/stl/noexcept.h"

namespace fl {

enum class U8EasingFunction { WAVE_U8_MODE_LINEAR, WAVE_U8_MODE_SQRT };

// -----------------------------------------------------------------------------
// New supersampled 1D simulation class.
//
// This class mimics the supersampling logic of WaveSimulation2D.
// The constructor accepts the desired downsampled length and a supersampling
// multiplier (via a SuperSample enum). Internally, it creates a high-resolution
// simulation of size (multiplier * length), and its accessor methods average
// over or replicate across the corresponding block of high-res cells.
class WaveSimulation1D {
  public:
    // Constructor:
    //  - length: desired downsampled grid length.
    //  - factor: supersampling multiplier (e.g., 1x, 2x, 4x, or 8x).
    //     Higher values yield better quality but are more cpu intensive.
    //  - speed and dampening are passed on to the internal simulation.
    WaveSimulation1D(u32 length,
                     SuperSample factor = SuperSample::SUPER_SAMPLE_NONE,
                     float speed = 0.16f, int dampening = 6) FL_NO_EXCEPT;

    void init(u32 length, SuperSample factor, float speed, int dampening) FL_NO_EXCEPT;

    void setSuperSample(SuperSample factor) FL_NO_EXCEPT {
        if (u32(factor) == mMultiplier) {
            return;
        }
        init(mOuterLength, factor, mSim->getSpeed(), mSim->getDampenening());
    }

    // Only applies to getu8().
    void setEasingMode(U8EasingFunction mode) FL_NO_EXCEPT { mU8Mode = mode; }

    ~WaveSimulation1D() FL_NO_EXCEPT = default;

    // Delegate methods to the internal simulation.
    void setSpeed(float speed) FL_NO_EXCEPT;
    void setDampening(int damp) FL_NO_EXCEPT;
    int getDampenening() const FL_NO_EXCEPT;
    float getSpeed() const FL_NO_EXCEPT;

    // Runs the simulator faster by updating it multiple times.
    void setExtraFrames(u8 extra) FL_NO_EXCEPT;

    // Downsampled getter for the floating point value at index x.
    // It averages over the corresponding 'multiplier'-sized block in the
    // high-res simulation.
    float getf(fl::size x) const FL_NO_EXCEPT;

    // Downsampled getter for the Q15 (fixed point) value at index x.
    // It averages the multiplier cells of Q15 values.
    i16 geti16(fl::size x) const FL_NO_EXCEPT;
    i16 geti16Previous(fl::size x) const FL_NO_EXCEPT;

    bool geti16All(fl::size x, i16 *curr, i16 *prev, i16 *diff) const FL_NO_EXCEPT;

    // Downsampled getters for the 8-bit representations.
    i8 geti8(fl::size x) const FL_NO_EXCEPT;

    u8 getu8(fl::size x) const FL_NO_EXCEPT;

    // Check if x is within the bounds of the outer (downsampled) simulation.
    bool has(fl::size x) const FL_NO_EXCEPT;

    // Upsampling setter: set the value at an outer grid cell x by replicating
    // it to the corresponding multiplier cells in the high-res simulation.
    void setf(fl::size x, float value) FL_NO_EXCEPT;

    void setHalfDuplex(bool on) FL_NO_EXCEPT { mSim->setHalfDuplex(on); }

    // Advance the simulation one time step.
    void update() FL_NO_EXCEPT;

    // Get the outer (downsampled) grid length.
    u32 getLength() const FL_NO_EXCEPT;

    WaveSimulation1D_Real &real() FL_NO_EXCEPT { return *mSim; }

  private:
    u32 mOuterLength; // Length of the downsampled simulation.
    u8 mExtraFrames = 0;
    u32 mMultiplier; // Supersampling multiplier (e.g., 2, 4, or 8).
    U8EasingFunction mU8Mode = U8EasingFunction::WAVE_U8_MODE_LINEAR;
    // Internal high-resolution simulation.
    fl::unique_ptr<WaveSimulation1D_Real> mSim;
};

class WaveSimulation2D {
  public:
    // Constructor:
    //   - W and H specify the desired inner grid size of the downsampled
    //   simulation.
    //   - 'factor' selects the supersampling mMultiplier (e.g., 2x, 4x, or 8x).
    //     Higher values yield better quality but are more cpu intensive.
    //   - Internally, the simulation is created with dimensions (factor*W x
    //   factor*H).
    //   - 'speed' and 'dampening' parameters are passed on to the internal
    //   simulation.
    WaveSimulation2D(u32 W, u32 H,
                     SuperSample factor = SuperSample::SUPER_SAMPLE_NONE,
                     float speed = 0.16f, float dampening = 6.0f) FL_NO_EXCEPT;

    void init(u32 width, u32 height, SuperSample factor, float speed,
              int dampening) FL_NO_EXCEPT;

    ~WaveSimulation2D() FL_NO_EXCEPT = default;

    // Delegated simulation methods.
    void setSpeed(float speed) FL_NO_EXCEPT;

    void setExtraFrames(u8 extra) FL_NO_EXCEPT;

    void setDampening(int damp) FL_NO_EXCEPT;

    void setEasingMode(U8EasingFunction mode) FL_NO_EXCEPT { mU8Mode = mode; }

    int getDampenening() const FL_NO_EXCEPT;

    float getSpeed() const FL_NO_EXCEPT;

    void setSuperSample(SuperSample factor) FL_NO_EXCEPT {
        if (u32(factor) == mMultiplier) {
            return;
        }
        // Preserve a user-set stencil across re-init. Without this, the
        // wrapper's auto-select (NinePointIsotropic at multiplier >= 2)
        // overwrites a toggle the user made via setStencil().
        const LaplacianStencil saved_stencil = mSim->getStencil();
        const bool stencil_was_user_set = mUserSetStencil;
        init(mOuterWidth, mOuterHeight, factor, mSim->getSpeed(),
             mSim->getDampenening());
        if (stencil_was_user_set) {
            mSim->setStencil(saved_stencil);
            mUserSetStencil = true;
        }
    }

    // Override the auto-selected Laplacian stencil. Calling this marks the
    // choice as "user set" so subsequent setSuperSample() calls preserve
    // it instead of re-applying the multiplier-based default. The default
    // (no setStencil() ever called) is auto-selection: NinePointIsotropic
    // at SuperSample >= 2X, FivePoint at 1X. See WaveSimulation2D_Real::
    // setStencil() for the stencil semantics.
    void setStencil(LaplacianStencil s) FL_NO_EXCEPT {
        mSim->setStencil(s);
        mUserSetStencil = true;
    }
    LaplacianStencil getStencil() const FL_NO_EXCEPT { return mSim->getStencil(); }

    void setXCylindrical(bool on) FL_NO_EXCEPT { mSim->setXCylindrical(on); }

    // Downsampled getter for the floating point value at (x,y) in the outer
    // grid. It averages over the corresponding multiplier×multiplier block in
    // the high-res simulation.
    float getf(fl::size x, fl::size y) const FL_NO_EXCEPT;

    // Downsampled getter for the Q15 (fixed point) value at (x,y).
    // It averages the multiplier×multiplier block of Q15 values.
    i16 geti16(fl::size x, fl::size y) const FL_NO_EXCEPT;
    i16 geti16Previous(fl::size x, fl::size y) const FL_NO_EXCEPT;

    bool geti16All(fl::size x, fl::size y, i16 *curr, i16 *prev,
                   i16 *diff) const FL_NO_EXCEPT;

    // Downsampled getters for the 8-bit representations.
    i8 geti8(fl::size x, fl::size y) const FL_NO_EXCEPT;

    // Special function to get the value as a u8 for drawing / gradients.
    // Ease out functions are applied to this when in half duplex mode.
    u8 getu8(fl::size x, fl::size y) const FL_NO_EXCEPT;

    // out[i] = getu8(x + i, y) for the whole span, but much faster than one
    // call per cell.
    void getu8Row(fl::size x, fl::size y, fl::span<u8> out) const FL_NO_EXCEPT;

    // Check if (x,y) is within the bounds of the outer (downsampled) grid.
    bool has(fl::size x, fl::size y) const FL_NO_EXCEPT;

    // Upsampling setter: set the value at an outer grid cell (x,y) by
    // replicating it to all cells of the corresponding multiplier×multiplier
    // block in the high-res simulation.
    void setf(fl::size x, fl::size y, float value) FL_NO_EXCEPT;

    void seti16(fl::size x, fl::size y, i16 value) FL_NO_EXCEPT;

    void setHalfDuplex(bool on) FL_NO_EXCEPT { mSim->setHalfDuplex(on); }

    // Advance the simulation one time step.
    void update() FL_NO_EXCEPT;

    // Get the outer grid dimensions.
    u32 getWidth() const FL_NO_EXCEPT;
    u32 getHeight() const FL_NO_EXCEPT;

    // Configure whether to use the change grid tracking optimization
    void setUseChangeGrid(bool enabled) FL_NO_EXCEPT;
    bool getUseChangeGrid() const FL_NO_EXCEPT { return mUseChangeGrid; }

    WaveSimulation2D_Real &real() FL_NO_EXCEPT { return *mSim; }

  private:
    template <u32 kMultiplier>
    void averageRow(fl::size x, fl::size y, fl::span<u8> out) const FL_NO_EXCEPT;

    u32 mOuterWidth;  // Width of the downsampled (outer) grid.
    u32 mOuterHeight; // Height of the downsampled (outer) grid.
    u8 mExtraFrames = 0;
    u32 mMultiplier = 1; // Supersampling multiplier (e.g., 1, 2, 4, or 8).
    U8EasingFunction mU8Mode = U8EasingFunction::WAVE_U8_MODE_LINEAR;
    bool mUseChangeGrid = false; // Whether to use change grid tracking (default: disabled for better visuals)
    // True once setStencil() has been called from outside. Used to keep
    // the user's stencil choice sticky across setSuperSample() re-inits.
    bool mUserSetStencil = false;
    // Internal high-resolution simulation.
    fl::unique_ptr<WaveSimulation2D_Real> mSim;
    fl::Grid<i16> mChangeGrid; // Needed for multiple updates.
};

} // namespace fl
