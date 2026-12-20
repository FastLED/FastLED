#pragma once

#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"

namespace fl {

// Logic to control the progression of a transition over time.
class Transition {
  public:
    Transition() FL_NO_EXCEPT : mStart(0), mDuration(0), mNotStarted(true) {}
    ~Transition() FL_NO_EXCEPT {}

    u8 getProgress(fl::u32 now) FL_NO_EXCEPT {
        if (mNotStarted || beforeStart(now)) {
            return 0;
        }
        const u32 elapsed = now - mStart;
        if (elapsed >= mDuration) {
            return 255;
        }
        // Keep ordinary FxEngine fades (u16 duration) on the 32-bit path.
        if (elapsed <= 0xffffffffu / 255u) {
            return static_cast<u8>((elapsed * 255u) / mDuration);
        }
        return static_cast<u8>((static_cast<u64>(elapsed) * 255u) / mDuration);
    }

    void start(fl::u32 now, fl::u32 duration) FL_NO_EXCEPT {
        mNotStarted = false;
        mStart = now;
        mDuration = duration;
    }

    void end() FL_NO_EXCEPT { mNotStarted = true; }

    bool isTransitioning(fl::u32 now) FL_NO_EXCEPT {
        return !mNotStarted && now - mStart < mDuration;
    }

  private:
    bool beforeStart(u32 now) const FL_NO_EXCEPT {
        // Outside the fade, a modular timestamp can be before the start
        // or after the end. Use the closer endpoint, preferring completion
        // on ties. Sample completion within half the unused clock period
        // (at the exact end for a UINT32_MAX-duration fade).
        const u32 elapsed = now - mStart;
        return elapsed > mDuration && mStart - now < elapsed - mDuration;
    }

    fl::u32 mStart;
    fl::u32 mDuration;
    bool mNotStarted;
};

} // namespace fl
