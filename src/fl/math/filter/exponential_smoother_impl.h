#pragma once

#include "fl/math/math.h"

namespace fl {
namespace detail {

template <typename T>
class ExponentialSmootherImpl {
  public:
    explicit ExponentialSmootherImpl(T tau_seconds, T initial = T(0))
        : mTau(tau_seconds), mY(initial) {}

    T update(T input, T dt_seconds) {
        if (mTau <= T(0)) {
            mY = input;  // No smoothing when tau <= 0
            return mY;
        }
        // The time step rarely changes and exp() is slow without a double FPU.
        if (!(dt_seconds == mDecayDt && mTau == mDecayTau)) {
            mDecayDt = dt_seconds;
            mDecayTau = mTau;
            mDecay = fl::exp(-(dt_seconds / mTau));
        }
        mY = input + (mY - input) * mDecay;
        return mY;
    }

    void setTau(T tau_seconds) { mTau = tau_seconds; }
    T value() const { return mY; }
    void reset(T initial = T(0)) { mY = initial; }

  private:
    T mTau;
    T mY;
    // exp(-mDecayDt / mDecayTau); a tau of 0 never gets here, so it marks "none".
    T mDecayDt = T(0);
    T mDecayTau = T(0);
    T mDecay = T(0);
};

} // namespace detail
} // namespace fl
