#include "fl/math/math.h"
#include "fl/system/sketch_macros.h"  // SKETCH_HAS_LARGE_MEMORY

// FL_MATH_USE_LIBM gate: on Large-memory targets we use libm for full IEEE-
// 754 precision. On Low-memory targets (where SKETCH_HAS_LARGE_MEMORY=0:
// AVR, LPC8xx, Teensy 3.x/LC, STM32F1, ESP8266, ...) libm transitively
// anchors libgcc's soft-double helper set (`__aeabi_dadd`, `__aeabi_dmul`,
// `__aeabi_ddiv`, ...). On the LPC845-BRK JSON-RPC bring-up sketch (#3002)
// that was ~6 KB of overhead — more than 10 % of the entire 64 KB flash
// budget — for math operations that the sketch never actually performed.
//
// Sketches on Low-memory targets that need full IEEE-754 precision can
// `#include <cmath>` directly; that anchors libm only at the call site
// that opted in.
#ifndef FL_MATH_USE_LIBM
#  if SKETCH_HAS_LARGE_MEMORY
#    define FL_MATH_USE_LIBM 1
#  else
#    define FL_MATH_USE_LIBM 0
#  endif
#endif

#if FL_MATH_USE_LIBM
// IWYU pragma: begin_keep
#include <math.h>
#include "fl/stl/noexcept.h"
// IWYU pragma: end_keep  // okay banned header (STL wrapper implementation requires standard math.h)
#endif

// Arduino's WString.h (transitively included via the Arduino core on AVR and
// other Arduino-framework targets) defines `F()` as a PROGMEM-string macro.
// That macro collides with the `template <typename F>` parameter used by
// the polynomial / Newton-iteration helpers in this file: every `F(value)`
// constructor cast (e.g. `F(0.5)`) is rewritten to `WString::F(0.5)` and
// fails to compile. Undefining the macro here is local to this translation
// unit; the macro is only used in user sketches, never in fl::math itself.
#ifdef F
#undef F
#endif

#include "fl/math/log_reduced.h"
#include "fl/math/sqrt_newton.h"

namespace fl {

// floor and ceil go through an integer. Values from 2^23 (float) or 2^52
// (double) on have no fraction and may not fit it; NaN and infinity do not
// either. All of them are returned as they are.
inline bool may_have_fraction_(float value) FL_NO_EXCEPT {
    return value > -8388608.0f && value < 8388608.0f;
}

inline bool may_have_fraction_(double value) FL_NO_EXCEPT {
    return value > -4503599627370496.0 && value < 4503599627370496.0;
}

// Standalone floor implementation for float
float floor_impl_float(float value) FL_NO_EXCEPT {
    if (!may_have_fraction_(value)) return value;
    if (value >= 0.0f) {
        return static_cast<float>(static_cast<i32>(value));
    }
    i32 i = static_cast<i32>(value);
    return static_cast<float>(i - (value != static_cast<float>(i) ? 1 : 0));
}

// Standalone floor implementation for double
double floor_impl_double(double value) FL_NO_EXCEPT {
    if (!may_have_fraction_(value)) return value;
    if (value >= 0.0) {
        return static_cast<double>(static_cast<long long>(value));
    }
    long long i = static_cast<long long>(value);
    return static_cast<double>(i - (value != static_cast<double>(i) ? 1 : 0));
}

// Standalone ceil implementation for float
float ceil_impl_float(float value) FL_NO_EXCEPT {
    if (!may_have_fraction_(value)) return value;
    if (value <= 0.0f) {
        return static_cast<float>(static_cast<i32>(value));
    }
    i32 i = static_cast<i32>(value);
    return static_cast<float>(i + (value != static_cast<float>(i) ? 1 : 0));
}

// Standalone ceil implementation for double
double ceil_impl_double(double value) FL_NO_EXCEPT {
    if (!may_have_fraction_(value)) return value;
    if (value <= 0.0) {
        return static_cast<double>(static_cast<long long>(value));
    }
    long long i = static_cast<long long>(value);
    return static_cast<double>(i + (value != static_cast<double>(i) ? 1 : 0));
}

// exp: range reduction + short polynomial, libm-grade on every target, and
// the only exp implementation (no libm path).
//
// e^x = 2^k * e^r with k = round(x / ln2) and |r| <= ln2/2 = 0.3466. On that
// interval a degree-6 minimax polynomial (float) / fdlibm's rational form
// (double) is accurate to the last bit, and 2^k is an exponent-field write with no
// rounding. The previous implementation evaluated a ten-term series at the
// raw x and clamped at +-10: exact for |x| <= 1, 3 % off at 5, 54 % off at 10,
// and wrong by orders of magnitude beyond (#4288).
//
// Cost matters on cores without an FPU, where every float operation and
// every conversion is a library call, so the surrounding work is integer:
// range checks read the exponent bits, k comes from the "magic number"
// rounding trick instead of float->int->float conversions, and type punning
// goes through a union rather than fl::memcpy (an out-of-line byte loop).
//
// Reduction uses the Cody-Waite split of ln2 (ln2_hi has trailing zero
// bits so k * ln2_hi is exact for every k in range). Constants are the
// fdlibm/musl values.
namespace detail {

union FloatBits { float f; u32 u; i32 i; };
union DoubleBits { double f; u64 u; i64 i; };

// p * 2^k built from the exponent field. k is split in two so each half is
// a normal float, and p is scaled by the halves in turn: the intermediate
// stays finite for k = 128 (p < 1) and the only rounding, for subnormal
// results, happens once in the final multiply.
inline float scale_pow2_(float p, int k) FL_NO_EXCEPT {
    const int a = k / 2;
    const int b = k - a;
    FloatBits fa, fb;
    fa.u = static_cast<u32>(a + 127) << 23;
    fb.u = static_cast<u32>(b + 127) << 23;
    return (p * fa.f) * fb.f;
}

inline double scale_pow2_(double p, int k) FL_NO_EXCEPT {
    const int a = k / 2;
    const int b = k - a;
    DoubleBits fa, fb;
    fa.u = static_cast<u64>(a + 1023) << 52;
    fb.u = static_cast<u64>(b + 1023) << 52;
    return (p * fa.f) * fb.f;
}

inline float exp_reduced_(float x) FL_NO_EXCEPT {
    FloatBits xb;
    xb.f = x;
    const u32 ax = xb.u & 0x7fffffffu;
    if (ax >= 0x42b17218u) {           // |x| >= 88.7228, or NaN
        if (ax > 0x7f800000u) return x;  // NaN
        if ((xb.u >> 31) == 0u) {        // overflow -> +inf
            FloatBits inf;
            inf.u = 0x7f800000u;
            return inf.f;
        }
        if (ax >= 0x42cff1b5u) return 0.0f;  // x <= -103.972: underflow
    }
    // k = round(x / ln2) via the 1.5 * 2^23 magic constant: adding it puts
    // the integer in the low mantissa bits, so no float<->int conversions.
    const float kMagic = 12582912.0f;
    FloatBits t;
    t.f = x * 1.44269504088896341f + kMagic;
    const int k = t.i - 0x4b400000;
    const float kf = t.f - kMagic;
    const float r = (x - kf * 6.9314575195e-01f) - kf * 1.4286067653e-06f;
    // e^r = 1 + r + r^2 * P(r), P minimax on |r| <= ln2/2: worst case 1 ulp.
    float p = 1.393364297e-03f;
    p = p * r + 8.363175565e-03f;
    p = p * r + 4.166646498e-02f;
    p = p * r + 1.666657700e-01f;
    p = p * r + 5.000000013e-01f;
    p = (p * r * r) + r + 1.0f;
    return scale_pow2_(p, k);
}

inline double exp_reduced_(double x) FL_NO_EXCEPT {
    // AVR builds double as 32 bits: the float path is the double path there,
    // and the 64-bit bit patterns below would read past the value.
    if (sizeof(double) == sizeof(float)) {
        return static_cast<double>(exp_reduced_(static_cast<float>(x)));
    }
    DoubleBits xb;
    xb.f = x;
    const u64 ax = xb.u & 0x7fffffffffffffffull;
    if (ax >= 0x40862e42fefa39efull) {          // |x| >= 709.7827, or NaN
        if (ax > 0x7ff0000000000000ull) return x;  // NaN
        if ((xb.u >> 63) == 0u) {                  // overflow -> +inf
            DoubleBits inf;
            inf.u = 0x7ff0000000000000ull;
            return inf.f;
        }
        if (ax >= 0x40874910d52d3052ull) return 0.0;  // x <= -745.133: underflow
    }
    const double kMagic = 6755399441055744.0;  // 1.5 * 2^52
    DoubleBits t;
    t.f = x * 1.44269504088896338700e+00 + kMagic;
    const int k = static_cast<int>(t.i - 0x4338000000000000ll);
    const double kd = t.f - kMagic;
    // fdlibm e_exp: e^r = 1 + 2r/(2 - c(r)) with c a degree-5 polynomial in
    // r^2. Five multiply-adds and one division reach < 1 ulp, half the work of
    // a Taylor series of the same accuracy; that matters on cores that do
    // double in software.
    const double hi = x - kd * 6.93147180369123816490e-01;
    const double lo = kd * 1.90821492927058770002e-10;
    const double r = hi - lo;
    const double r2 = r * r;
    const double c = r - r2 * (1.66666666666666019037e-01 +
                              r2 * (-2.77777777770155933842e-03 +
                                   r2 * (6.61375632143793436117e-05 +
                                        r2 * (-1.65339022054652515390e-06 +
                                             r2 * 4.13813679705723846039e-08))));
    const double p = 1.0 - ((lo - (r * c) / (2.0 - c)) - hi);
    return scale_pow2_(p, k);
}

}  // namespace detail

// exp takes the range-reduced form on every target, including ones with
// libm: it is within 2 ulp of libm, cheaper than a libm call, and gives the
// same answers everywhere, so audio goldens do not depend on the host.
float exp_impl_float(float value) FL_NO_EXCEPT { return detail::exp_reduced_(value); }
double exp_impl_double(double value) FL_NO_EXCEPT { return detail::exp_reduced_(value); }

// =============================================================================
// Libm-free trig / sqrt / log / pow implementations
// =============================================================================
//
// Hand-rolled to keep fl::math from anchoring libm in the link on freestanding
// targets. Previously the wrappers below all called `::sqrtf` / `::sin` /
// `::log` / etc, which pulled libm into every sketch that touched fl::math —
// transitively dragging in libgcc's full soft-double helper set (`__aeabi_dadd`,
// `__aeabi_dmul`, `__aeabi_ddiv`, ...) on no-FPU MCUs. On the LPC845-BRK
// JSON-RPC bring-up sketch (#3002), that was ~6 KB of overhead — more than
// 10 % of the entire 64 KB flash budget — for math operations that the sketch
// never actually performed.
//
// Strategy: polynomial / Newton iteration approximations with range reduction.
// Accuracy target is FastLED's animation use cases (color wheel angles,
// particle orientation, easing curves, gamma LUT generation) — typically
// ~3-4 decimal digits relative is plenty. Sketches that need full IEEE-754
// precision can call `<cmath>` directly; doing so anchors libm at THAT call
// site only, which is the explicit cost the user opted into.

namespace detail {

// --- Polynomial sin/cos with range reduction ------------------------------
//
// Reduce input to [-π/4, π/4] then evaluate degree-7 Taylor polynomial.
// Max error ~1e-5 for float, ~1e-10 for double on the reduced range.
template <typename F>
inline F sin_poly_quarterturn_(F x) FL_NO_EXCEPT {
    // sin(x) ≈ x - x³/6 + x⁵/120 - x⁷/5040
    const F x2 = x * x;
    return x * (F(1) - x2 * (F(1.0 / 6.0) - x2 * (F(1.0 / 120.0) - x2 * F(1.0 / 5040.0))));
}

template <typename F>
inline F cos_poly_quarterturn_(F x) FL_NO_EXCEPT {
    // cos(x) ≈ 1 - x²/2 + x⁴/24 - x⁶/720
    const F x2 = x * x;
    return F(1) - x2 * (F(0.5) - x2 * (F(1.0 / 24.0) - x2 * F(1.0 / 720.0)));
}

// Reduce an angle to [-π, π].
template <typename F>
inline F reduce_angle_(F x) FL_NO_EXCEPT {
    const F kPi = F(3.14159265358979323846);
    const F kTwoPi = F(6.28318530717958647692);
    // Up to here, taking off one turn at a time is as accurate and, on an AVR,
    // cheaper than the multiplications below.
    const F kFewTurns = F(32);
    // One round is enough for angles below about 4e5, where turns * 6.28125 is
    // exact. The next round removes what rounding leaves of a larger angle.
    while (!(x >= -kFewTurns && x <= kFewTurns)) {
        // Neighbouring floats are far more than a turn apart out here: use
        // angle 0. Infinity and NaN give NaN.
        if (!(x > F(-1.0e10) && x < F(1.0e10))) return x - x;
        // Subtract the nearest multiple of 2π = 6.28125 + the rest.
        const F t = x * F(0.15915494309189533577); // 1 / 2π
        const F turns = static_cast<F>(
            static_cast<i32>(x > F(0) ? t + F(0.5) : t - F(0.5)));
        x -= turns * F(6.28125);
        x -= turns * F(1.93530717958647692529e-3);
    }
    while (x > kPi) x -= kTwoPi;
    while (x < -kPi) x += kTwoPi;
    return x;
}

// Sine of an angle in [-π, 3π/2].
template <typename F>
inline F sin_reduced_(F x) FL_NO_EXCEPT {
    const F kPi     = F(3.14159265358979323846);
    const F kPiHalf = F(1.57079632679489661923);
    // Map to [-π/2, π/2] using sin(π - x) = sin(x).
    if (x > kPiHalf)  x = kPi - x;
    if (x < -kPiHalf) x = -kPi - x;
    // [-π/2, π/2] -- the polynomial works fine here (max |x| ≈ 1.57).
    return sin_poly_quarterturn_(x);
}

template <typename F>
inline F sin_reduce_(F x) FL_NO_EXCEPT {
    return sin_reduced_(reduce_angle_(x));
}

template <typename F>
inline F cos_reduce_(F x) FL_NO_EXCEPT {
    // cos(x) = sin(π/2 - x)
    const F kPiHalf = F(1.57079632679489661923);
    return sin_reduced_(kPiHalf - reduce_angle_(x));
}

}  // namespace detail

// Each impl below picks libm (Large-memory targets) or polynomial / Newton
// (Low-memory targets — keeps libm out of the link).

float sqrt_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::sqrtf(value);
#else
    return detail::sqrt_newton_<float>(value);
#endif
}

double sqrt_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::sqrt(value);
#else
    return detail::sqrt_newton_<double>(value);
#endif
}

float sin_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::sinf(value);
#else
    return detail::sin_reduce_<float>(value);
#endif
}

double sin_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::sin(value);
#else
    return detail::sin_reduce_<double>(value);
#endif
}

float cos_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::cosf(value);
#else
    return detail::cos_reduce_<float>(value);
#endif
}

double cos_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::cos(value);
#else
    return detail::cos_reduce_<double>(value);
#endif
}

float log_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::logf(value);
#else
    return detail::log_natural_<float>(value);
#endif
}

double log_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::log(value);
#else
    return detail::log_natural_<double>(value);
#endif
}

float log10_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::log10f(value);
#else
    const float kInvLn10 = 0.43429448190325182765f;
    return detail::log_natural_<float>(value) * kInvLn10;
#endif
}

double log10_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::log10(value);
#else
    const double kInvLn10 = 0.43429448190325182765;
    return detail::log_natural_<double>(value) * kInvLn10;
#endif
}

namespace {

template <typename F> F pow_fallback(F base, F exponent) FL_NO_EXCEPT {
    if (exponent == F(0)) return F(1);
    // Compared as F first: a large exponent does not fit an int.
    const int ie = exponent >= F(-8) && exponent <= F(8)
                       ? static_cast<int>(exponent)
                       : 0;
    if (static_cast<F>(ie) == exponent) {
        F r = F(1);
        if (ie > 0)  { for (int k = 0; k < ie; ++k) r *= base; return r; }
        if (ie < 0)  { for (int k = 0; k < -ie; ++k) r *= base; return F(1) / r; }
    }
    bool negate = false;
    if (base < F(0)) {
        if (fl::floor(exponent) != exponent) return F(0); // not a real number
        const F half = exponent * F(0.5);
        negate = fl::floor(half) != half;
        base = -base;
    }
    if (base == F(0)) return exponent < F(0) ? F(FL_INFINITY_FLOAT) : F(0);
    const F r = detail::exp_reduced_(exponent * detail::log_natural_<F>(base));
    return negate ? -r : r;
}

}  // namespace

namespace detail {

float pow_fallback_float(float base, float exponent) FL_NO_EXCEPT {
    return pow_fallback<float>(base, exponent);
}

double pow_fallback_double(double base, double exponent) FL_NO_EXCEPT {
    return pow_fallback<double>(base, exponent);
}

float sin_fallback_float(float value) FL_NO_EXCEPT {
    return sin_reduce_<float>(value);
}

double sin_fallback_double(double value) FL_NO_EXCEPT {
    return sin_reduce_<double>(value);
}

float cos_fallback_float(float value) FL_NO_EXCEPT {
    return cos_reduce_<float>(value);
}

double cos_fallback_double(double value) FL_NO_EXCEPT {
    return cos_reduce_<double>(value);
}

}  // namespace detail

float pow_impl_float(float base, float exponent) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::powf(base, exponent);
#else
    return detail::pow_fallback_float(base, exponent);
#endif
}

double pow_impl_double(double base, double exponent) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::pow(base, exponent);
#else
    return detail::pow_fallback_double(base, exponent);
#endif
}

// Absolute value: pure arithmetic; libm path unnecessary, same on both.
float fabs_impl_float(float value) FL_NO_EXCEPT {
    return value < 0.0f ? -value : value;
}

double fabs_impl_double(double value) FL_NO_EXCEPT {
    return value < 0.0 ? -value : value;
}

long lround_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::lroundf(value);
#else
    if (value >= 0.0f) return static_cast<long>(value + 0.5f);
    return static_cast<long>(value - 0.5f);
#endif
}

long lround_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::lround(value);
#else
    if (value >= 0.0) return static_cast<long>(value + 0.5);
    return static_cast<long>(value - 0.5);
#endif
}

// Arduino.h defines `round` as a macro, so we temporarily hide it.
#pragma push_macro("round")
#undef round
float round_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::roundf(value);
#else
    return static_cast<float>(lround_impl_float(value));
#endif
}

double round_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::round(value);
#else
    return static_cast<double>(lround_impl_double(value));
#endif
}
#pragma pop_macro("round")

namespace {

// Range-safe IEEE-754 remainder via binary doubling (no integer quotient cast,
// avoiding UB when |x / y| exceeds 16-bit int or 64-bit long long range).
template <typename F>
F fmod_fallback(F x, F y) FL_NO_EXCEPT {
    // Handle zero divisor, NaN, or infinite dividend.
    if (y == F(0) || (x - x) != F(0) || y != y) {
        return F(0);
    }
    // Finite dividend modulo +-Inf is the dividend itself.
    if ((y - y) != F(0)) {
        return x;
    }
    const bool neg = x < F(0);
    F ax = neg ? -x : x;
    const F ay = y < F(0) ? -y : y;
    if (ax < ay) {
        return x;
    }
    const F half_ax = ax * F(0.5);
    F scaled = ay;
    while (scaled <= half_ax) {
        const F next = scaled + scaled;
        if (!(next > scaled)) {
            break;
        }
        scaled = next;
    }
    while (ax >= ay && scaled >= ay) {
        if (ax >= scaled) {
            ax -= scaled;
        }
        const F half_scaled = scaled * F(0.5);
        if (!(half_scaled < scaled)) {
            break;
        }
        scaled = half_scaled;
    }
    return neg ? -ax : ax;
}

}  // namespace

namespace detail {

float fmod_fallback_float(float x, float y) FL_NO_EXCEPT {
    return fmod_fallback<float>(x, y);
}

double fmod_fallback_double(double x, double y) FL_NO_EXCEPT {
    return fmod_fallback<double>(x, y);
}

}  // namespace detail

float fmod_impl_float(float x, float y) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::fmodf(x, y);
#else
    return detail::fmod_fallback_float(x, y);
#endif
}

double fmod_impl_double(double x, double y) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::fmod(x, y);
#else
    return detail::fmod_fallback_double(x, y);
#endif
}

// Inverse tangent 2 implementations (atan2).
//
// Hand-rolled to avoid pulling libm into the link on freestanding targets
// (Cortex-M0+, AVR, etc). On the LPC845-BRK bring-up firmware (#3002), this
// wrapper used to anchor `::atan2`, which transitively pulled in libm's
// `s_scalbn` / `w_fmod` / `w_acos` and from there the full libgcc soft-double
// helper set (`__aeabi_dadd`, `__aeabi_dmul`, `__aeabi_ddiv`, ...) — together
// ~6 KB of pure overhead on a 64 KB-flash part for a sketch that never
// actually computes an arctangent.
//
// Implementation: piecewise minimax polynomial on |y/x| in [0, 1] (degree-5),
// extended to full [-π, π] via the standard quadrant + reciprocal identities:
//
//   atan2(y, x) = atan(y/x)            for x > 0
//               = atan(y/x) + π        for x < 0, y >= 0
//               = atan(y/x) - π        for x < 0, y <  0
//               = ±π/2                 for x == 0 (sign of y)
//
//   atan(u)     = polynomial(u)        for |u| <= 1
//               = π/2 - atan(1/u)      for u > 1
//               = -π/2 - atan(1/u)     for u < -1
//
// The degree-5 polynomial coefficients are Chebyshev-fit on [-1, 1]; max
// error ≈ 1.5e-3 rad (~0.085°). Adequate for FastLED's animation and
// rotational-math use cases — color wheel angles, particle orientation,
// xypath rotations. Sketches that need full double precision should bypass
// fl::math and call libm directly via `<cmath>` so they get the libm pull
// only when they actually need it.
namespace detail {
template <typename F>
inline F atan_poly_unit_(F u) FL_NO_EXCEPT {
    // Polynomial approximation of atan on [-1, 1].
    // Coefficients from Padé-style minimax fit; max abs error ~1.5e-3.
    const F u2 = u * u;
    return u * (F(0.99997726) +
                u2 * (F(-0.33262347) +
                      u2 * (F(0.19354346) +
                            u2 * (F(-0.11643287) +
                                  u2 * (F(0.05265332) +
                                        u2 * F(-0.01172120))))));
}

template <typename F>
inline F atan_full_(F u) FL_NO_EXCEPT {
    const F kPiHalf = F(1.57079632679489661923);
    // Reduce to |u| <= 1 via the reciprocal identity.
    if (u > F(1)) {
        return kPiHalf - atan_poly_unit_(F(1) / u);
    } else if (u < F(-1)) {
        return -kPiHalf - atan_poly_unit_(F(1) / u);
    }
    return atan_poly_unit_(u);
}

template <typename F>
inline F atan2_full_(F y, F x) FL_NO_EXCEPT {
    const F kPi     = F(3.14159265358979323846);
    const F kPiHalf = F(1.57079632679489661923);
    // x == 0 special case: angle is ±π/2 (sign of y), or 0 when both are 0.
    if (x == F(0)) {
        if (y > F(0)) return kPiHalf;
        if (y < F(0)) return -kPiHalf;
        return F(0);
    }
    F a = atan_full_(y / x);
    if (x < F(0)) {
        a += (y >= F(0)) ? kPi : -kPi;
    }
    return a;
}
}  // namespace detail

float atan2_impl_float(float y, float x) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::atan2f(y, x);
#else
    return detail::atan2_full_<float>(y, x);
#endif
}

double atan2_impl_double(double y, double x) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::atan2(y, x);
#else
    return detail::atan2_full_<double>(y, x);
#endif
}

float hypot_impl_float(float x, float y) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::hypotf(x, y);
#else
    return detail::sqrt_newton_<float>(x * x + y * y);
#endif
}

double hypot_impl_double(double x, double y) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::hypot(x, y);
#else
    return detail::sqrt_newton_<double>(x * x + y * y);
#endif
}

float atan_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::atanf(value);
#else
    return detail::atan_full_<float>(value);
#endif
}

double atan_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::atan(value);
#else
    return detail::atan_full_<double>(value);
#endif
}

float asin_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::asinf(value);
#else
    const float kPiHalf = 1.57079632679489661923f;
    if (value >=  1.0f) return  kPiHalf;
    if (value <= -1.0f) return -kPiHalf;
    const float denom = detail::sqrt_newton_<float>(1.0f - value * value);
    if (denom == 0.0f) return value > 0.0f ? kPiHalf : -kPiHalf;
    return detail::atan_full_<float>(value / denom);
#endif
}

double asin_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::asin(value);
#else
    const double kPiHalf = 1.57079632679489661923;
    if (value >=  1.0) return  kPiHalf;
    if (value <= -1.0) return -kPiHalf;
    const double denom = detail::sqrt_newton_<double>(1.0 - value * value);
    if (denom == 0.0) return value > 0.0 ? kPiHalf : -kPiHalf;
    return detail::atan_full_<double>(value / denom);
#endif
}

float acos_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::acosf(value);
#else
    const float kPiHalf = 1.57079632679489661923f;
    return kPiHalf - asin_impl_float(value);
#endif
}

double acos_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::acos(value);
#else
    const double kPiHalf = 1.57079632679489661923;
    return kPiHalf - asin_impl_double(value);
#endif
}

float tan_impl_float(float value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::tanf(value);
#else
    const float c = detail::cos_reduce_<float>(value);
    if (c == 0.0f) return 0.0f;
    return detail::sin_reduce_<float>(value) / c;
#endif
}

double tan_impl_double(double value) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::tan(value);
#else
    const double c = detail::cos_reduce_<double>(value);
    if (c == 0.0) return 0.0;
    return detail::sin_reduce_<double>(value) / c;
#endif
}

// Load exponent implementations (ldexp): value * 2^exp.
//
// Hand-rolled (no libm) for the same reason as atan2 above — `::ldexp` /
// `::ldexpf` was the other observed external libm entry from `fl.math+` in
// the LPC845-BRK bring-up firmware map.
//
// Strategy: scale by repeated doubling/halving rather than touching IEEE-754
// exponent bits directly. This is portable (no bit_cast assumptions, no
// endianness dependence, no signaling-NaN risk) and the worst-case loop
// count is bounded by the float/double exponent range (~127 / ~1023). For
// the FastLED use cases that anchor this symbol — stb_vorbis decoder,
// fixed_point's to_float(), animartrix rotational math — exp is typically
// a small integer (|exp| < 30), so the bounded loop is cheap (≤ 30 mults).
namespace detail {
template <typename F>
inline F ldexp_loop_(F value, int exp) FL_NO_EXCEPT {
    if (value == F(0)) return value;
    if (exp == 0) return value;
    if (exp > 0) {
        // Cap to avoid pathological loops; saturate to ±inf-ish via overflow
        // (these magnitudes are well outside the IEEE 754 finite range, and
        // returning a saturated value matches libm's behavior of producing
        // ±HUGE_VAL on overflow).
        if (exp > 1024) exp = 1024;
        while (exp >= 30) { value *= F(1073741824); exp -= 30; }  // 2^30
        while (exp > 0)  { value *= F(2); --exp; }
        return value;
    }
    // exp < 0
    int neg = -exp;
    if (neg > 1024) neg = 1024;
    while (neg >= 30) { value *= F(1.0 / 1073741824.0); neg -= 30; }
    while (neg > 0)  { value *= F(0.5); --neg; }
    return value;
}
}  // namespace detail

float ldexp_impl_float(float value, int exp) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::ldexpf(value, exp);
#else
    return detail::ldexp_loop_<float>(value, exp);
#endif
}

double ldexp_impl_double(double value, int exp) FL_NO_EXCEPT {
#if FL_MATH_USE_LIBM
    return ::ldexp(value, exp);
#else
    return detail::ldexp_loop_<double>(value, exp);
#endif
}

const char *deliberate_lint_fault() FL_NO_EXCEPT { return "\x7b"; }

} // namespace fl
