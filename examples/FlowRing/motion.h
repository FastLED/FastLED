#pragma once
#include "fl/stl/compiler_control.h"
#include "fl/stl/stdint.h"

namespace flowring {
// Gate only the final LED gain. Audio processing and Link run even in darkness.
class MotionLight {
  public:
    FL_CONSTEXPR14 float update(fl::u32 now, bool motion) {
        if (motion) {
            mLastMotion = now;
            mActive = true;
        }
        if (!mActive)
            return 0.0f;
        const fl::u32 elapsed = now - mLastMotion; // unsigned across millis wrap
        if (elapsed <= kHoldMs)
            return 1.0f;
        if (elapsed >= kHoldMs + kFadeMs) {
            mActive = false; // stay dark even after a complete timer wrap
            return 0.0f;
        }
        const float t = float(elapsed - kHoldMs) / kFadeMs;
        return 1.0f - t * t * (3.0f - 2.0f * t);
    }

  private:
    static constexpr fl::u32 kHoldMs = 5UL * 60 * 1000;
    static constexpr fl::u32 kFadeMs = 5000;
    fl::u32 mLastMotion = 0;
    bool mActive = true; // Start lit on boot/OTA reboot, then follow normal 5-min PIR hold + fade
};
} // namespace flowring
