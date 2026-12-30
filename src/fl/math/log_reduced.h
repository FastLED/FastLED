// IWYU pragma: private, include "fl/math/math.h"

/// @file log_reduced.h
/// @brief Natural logarithm without libm, for fl::log, fl::log10 and fl::pow
/// on low-memory targets

#pragma once

#include "fl/stl/bit_cast.h"
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/static_assert.h"
#include "fl/stl/type_traits.h"

namespace fl {
namespace detail {

/// Constants per width, not per type: double has 4 bytes on AVR.
/// The coefficients are those of fdlibm's e_logf and e_log.
template <int Bytes> struct LogReduced;

template <> struct LogReduced<4> {
    using Bits = u32;
    static constexpr int kMantissaBits = 23;
    static constexpr i16 kBias = 127;
    static constexpr Bits kMinNormal = 0x00800000UL;
    static constexpr Bits kInfinity = 0x7f800000UL;
    static constexpr Bits kOne = 0x3f800000UL;
    static constexpr Bits kSqrtHalf = 0x3f3504f3UL;
    static constexpr i16 kScaleBits = 24;
    static constexpr float kScaleUp = 16777216.0f; // 2^24
    static constexpr float kLn2Hi = 6.9313812256e-01f;
    static constexpr float kLn2Lo = 9.0580006145e-06f;

    template <typename T> static T series(T z) FL_NO_EXCEPT {
        return z * (T(0.66666662693f) +
                    z * (T(0.40000972152f) +
                         z * (T(0.28498786688f) + z * T(0.24279078841f))));
    }
};

template <> struct LogReduced<8> {
    using Bits = u64;
    static constexpr int kMantissaBits = 52;
    static constexpr i16 kBias = 1023;
    static constexpr Bits kMinNormal = 0x0010000000000000ULL;
    static constexpr Bits kInfinity = 0x7ff0000000000000ULL;
    static constexpr Bits kOne = 0x3ff0000000000000ULL;
    static constexpr Bits kSqrtHalf = 0x3fe6a09e667f3bcdULL;
    static constexpr i16 kScaleBits = 54;
    static constexpr double kScaleUp = 18014398509481984.0; // 2^54
    static constexpr double kLn2Hi = 6.93147180369123816490e-01;
    static constexpr double kLn2Lo = 1.90821492927058770002e-10;

    template <typename T> static T series(T z) FL_NO_EXCEPT {
        return z *
               (T(6.666666666666735130e-01) +
                z * (T(3.999999999940941908e-01) +
                     z * (T(2.857142874366239149e-01) +
                          z * (T(2.222219843214978396e-01) +
                               z * (T(1.818357216161805012e-01) +
                                    z * (T(1.531383769920937332e-01) +
                                         z * T(1.479819860511658591e-01)))))));
    }
};

/// Accurate to rounding over the whole range. 0 and negative values give
/// -1e30, which stands for minus infinity.
template <typename T> inline T log_natural_(T value) FL_NO_EXCEPT {
    FL_STATIC_ASSERT(is_floating_point<T>::value,
                     "log_natural_ works on the bits of a floating point value");
    using Traits = LogReduced<sizeof(T)>;
    using Bits = typename Traits::Bits;
    if (value <= T(0)) return T(-1e30);
    i16 e = -Traits::kBias;
    Bits bits = fl::bit_cast<Bits>(value);
    if (bits >= Traits::kInfinity) return value; // infinity or NaN
    if (bits < Traits::kMinNormal) {
        bits = fl::bit_cast<Bits>(static_cast<T>(value * T(Traits::kScaleUp)));
        e -= Traits::kScaleBits;
    }
    // value = m * 2^e with m in [sqrt(1/2), sqrt(2)), so that a value close
    // to 1 keeps e = 0 and its small logarithm stays accurate.
    bits += Traits::kOne - Traits::kSqrtHalf;
    e += static_cast<i16>(bits >> Traits::kMantissaBits);
    bits = (bits & (Traits::kMinNormal - 1u)) + Traits::kSqrtHalf;
    const T f = fl::bit_cast<T>(bits) - T(1);
    // log(1 + f) = f - f^2/2 + s (f^2/2 + series(s^2)), s = f / (2 + f)
    const T s = f / (T(2) + f);
    const T half = T(0.5) * f * f;
    const T tail = s * (half + Traits::series(s * s)) + T(e) * T(Traits::kLn2Lo);
    return T(e) * T(Traits::kLn2Hi) - ((half - tail) - f);
}

} // namespace detail
} // namespace fl
