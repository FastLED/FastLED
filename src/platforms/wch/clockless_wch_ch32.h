// IWYU pragma: private

#ifndef __INC_CLOCKLESS_WCH_CH32_H
#define __INC_CLOCKLESS_WCH_CH32_H

#include "fl/gfx/eorder.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/type_traits.h"

namespace fl {

// FastLED.h needs a ClocklessController to exist, but CH32V003 has no driver
// whose waveform has been measured (#3755 Phase 2). Refuse at compile time, when
// a sketch asks for one, instead of emitting unverified WS2812 timing.
#define FL_CLOCKLESS_CONTROLLER_DEFINED 1
template <int DATA_PIN, typename TIMING, EOrder RGB_ORDER = RGB, int XTRA0 = 0,
          bool FLIP = false, int WAIT_TIME = 280>
class ClocklessController {
    FL_STATIC_ASSERT((!fl::is_same<TIMING, TIMING>::value),
                     "FastLED has no clockless (WS2812-family) driver for CH32V003 yet. "
                     "See https://github.com/FastLED/FastLED/issues/3755");
};

}  // namespace fl

#endif  // __INC_CLOCKLESS_WCH_CH32_H
