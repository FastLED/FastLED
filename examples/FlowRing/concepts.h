// concepts.h - ten slow, flowing moods for a ring of LEDs.
//
// Every concept owns a private clock. The clock advances at the concept's
// base rate times (1 + drive), so loud music makes the ring *flow* faster,
// gradually, and silence lets it drift. Nothing is ever indexed by raw
// audio -- see swell.h for the rule.
#pragma once

#include "FastLED.h"
#include "fl/math/screenmap.h"
#include "fl/stl/span.h"

#include "hd.h"
#include "swell.h"

namespace flowring {

/// Everything a concept needs for one frame.
struct FrameInfo {
    float dtMs;            ///< real frame time, clamped
    float flowSpeed;       ///< global speed knob (1 = designed pace)
    const SwellState *sound;
};

class Concept {
  public:
    virtual ~Concept() {}
    virtual const char *name() const = 0;
    /// Render one frame into `out` (one 8.8 CRGB16 per ring LED, index 0 at 3
    /// o'clock, counter-clockwise).
    void render(const FrameInfo &f, fl::span<CRGB16> out);

  protected:
    /// Base pace of this concept, in "clock seconds" per real second.
    virtual float pace() const { return 1.0f; }
    /// How much the sound drive is allowed to speed this concept up.
    virtual float driveDepth() const { return 0.8f; }
    virtual void draw(const FrameInfo &f, float tSec, fl::u32 tMs,
                      fl::span<CRGB16> out) = 0;

  private:
    double mClockMs = 0.0;
};

/// Build all ten concepts. Grid-backed concepts (Animartrix, fluid, 2D
/// wave) build their own ring-sampling ScreenMaps.
void buildConcepts(int numLeds);
int conceptCount();
Concept *conceptAt(int index);

} // namespace flowring
