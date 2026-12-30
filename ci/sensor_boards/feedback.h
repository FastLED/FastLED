#pragma once

#include "fl/gfx/crgb.h"
#include "fl/stl/atomic.h"
#include "fl/stl/span.h"

namespace sensor_feedback {

// Paint only the assigned five pixels. Partial final groups are allowed.
inline void group(fl::span<fl::CRGB> strip, fl::size slot, bool active,
                  fl::CRGB color) FL_NO_EXCEPT {
    if (strip.empty() || slot > (strip.size() - 1) / 5) return;
    const auto first = slot * 5;
    for (fl::size i = first; i < strip.size() && i - first < 5; ++i) {
        strip[i] = active ? color : fl::CRGB(0, 0, 0);
    }
}

// One instance per display. Producers report completed application I/O.
// Only the render loop consumes events and touches the LED buffer.
class Activity {
  public:
    void onNetworkActivity(int transferred) FL_NO_EXCEPT {
        if (transferred > 0) mPending.store(true, fl::memory_order_release);
    }

    // Call after redrawing the base layer and before show().
    void overlay(fl::span<fl::CRGB> strip, fl::u32 nowMs) FL_NO_EXCEPT {
        if (mPending.exchange(false, fl::memory_order_acq_rel)) {
            mStart = nowMs;
            mLit = true;
        }
        if (nowMs - mStart >= 80) mLit = false;
        if (mLit && !strip.empty()) strip[0] = fl::CRGB(32, 32, 32);
    }

  private:
    fl::atomic<bool> mPending{false};
    fl::u32 mStart = 0;
    bool mLit = false;
};

} // namespace sensor_feedback
