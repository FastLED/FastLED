// IWYU pragma: private, include "fl/math/math.h"

/// @file sqrt_newton.h
/// @brief Square root without libm, for fl::sqrt on low-memory targets

#pragma once

#include "fl/stl/bit_cast.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/type_traits.h"

namespace fl {
namespace detail {

/// Constants per width, not per type: double has 4 bytes on AVR.
template <int Bytes> struct SqrtNewton;

template <> struct SqrtNewton<4> {
    using Bits = u32;
    static constexpr Bits kMinNormal = 0x00800000UL;
    static constexpr Bits kInfinity = 0x7f800000UL;
    static constexpr Bits kMagic = 0x1fbd1df5UL;
    static constexpr int kSteps = 3;
    static constexpr float kScaleUp = 16777216.0f;           // 2^24
    static constexpr float kScaleRootDown = 0.000244140625f; // 2^-12
};

template <> struct SqrtNewton<8> {
    using Bits = u64;
    static constexpr Bits kMinNormal = 0x0010000000000000ULL;
    static constexpr Bits kInfinity = 0x7ff0000000000000ULL;
    static constexpr Bits kMagic = 0x1ff7a3bea91d9b1bULL;
    static constexpr int kSteps = 4;
    static constexpr double kScaleUp = 18014398509481984.0;         // 2^54
    static constexpr double kScaleRootDown = 7.450580596923828e-09; // 2^-27
};

/// Accurate to rounding over the whole range. Negative values give 0.
template <typename T> inline T sqrt_newton_(T value) FL_NO_EXCEPT {
    FL_STATIC_ASSERT(is_floating_point<T>::value,
                     "sqrt_newton_ works on the bits of a floating point value");
    using Traits = SqrtNewton<sizeof(T)>;
    using Bits = typename Traits::Bits;
    if (value <= T(0)) return T(0);
    const Bits bits = fl::bit_cast<Bits>(value);
    if (bits >= Traits::kInfinity) return value; // infinity or NaN
    if (bits < Traits::kMinNormal) {
        // Halving the exponent below does not work for subnormal values.
        return sqrt_newton_<T>(value * T(Traits::kScaleUp)) *
               T(Traits::kScaleRootDown);
    }
    // Halving the exponent gives a guess within 3.5 %. Each Newton step
    // about squares that error.
    T x = fl::bit_cast<T>(static_cast<Bits>(Traits::kMagic + (bits >> 1)));
    for (int i = 0; i < Traits::kSteps; ++i) {
        x = T(0.5) * (x + value / x);
    }
    return x;
}

} // namespace detail
} // namespace fl
