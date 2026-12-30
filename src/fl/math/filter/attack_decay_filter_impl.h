#pragma once

#include "fl/math/math.h"

namespace fl {
namespace detail {

template <typename T>
class AttackDecayFilterImpl {
  public:
    AttackDecayFilterImpl(T attack_tau, T decay_tau, T initial = T(0))
        : mAttackTau(attack_tau), mDecayTau(decay_tau), mY(initial) {}

    T update(T input, T dt_seconds) {
        T abs_input = (input < T(0)) ? -input : input;
        T abs_y     = (mY < T(0))    ? -mY    : mY;
        T tau = (abs_input > abs_y) ? mAttackTau : mDecayTau;
        if (tau <= T(0)) {
            mY = input;  // No smoothing when tau <= 0
            return mY;
        }
        // The time step rarely changes and exp() is slow without a double FPU.
        if (!(dt_seconds == mFactorDt && tau == mFactorTau)) {
            mFactorDt = dt_seconds;
            mFactorTau = tau;
            mFactor = fl::exp(-(dt_seconds / tau));
        }
        mY = input + (mY - input) * mFactor;
        return mY;
    }

    void setAttackTau(T tau_seconds) { mAttackTau = tau_seconds; }
    void setDecayTau(T tau_seconds) { mDecayTau = tau_seconds; }
    T value() const { return mY; }
    void reset(T initial = T(0)) { mY = initial; }

  private:
    T mAttackTau;
    T mDecayTau;
    T mY;
    // exp(-mFactorDt / mFactorTau); a tau of 0 never gets here, so it marks "none".
    T mFactorDt = T(0);
    T mFactorTau = T(0);
    T mFactor = T(0);
};

} // namespace detail
} // namespace fl
