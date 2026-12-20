#pragma once

/*
LUT - Look up table implementation for various types.
*/

#include "fl/stl/allocator.h"
#include "fl/stl/shared_ptr.h"         // For FASTLED_SHARED_PTR macros
// IWYU pragma: begin_keep
#include "fl/stl/unique_ptr.h"
// IWYU pragma: end_keep  // For fl::unique_ptr<T>

#include "fl/stl/int.h"
#include "fl/math/geometry.h"
#include "fl/stl/limits.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/type_traits.h"
namespace fl {

// LUT holds a look up table to map data from one
// value to another. This can be quite big (1/3rd of the frame buffer)
// so fl::shared_ptr is used to allow memory sharing.

template <typename T> class LUT;

typedef LUT<u16> LUT16;
typedef LUT<vec2<u16>> LUTXY16;
typedef LUT<vec2f> LUTXYFLOAT;
typedef LUT<vec3f> LUTXYZFLOAT;

FASTLED_SHARED_PTR_NO_FWD(LUT16);
FASTLED_SHARED_PTR_NO_FWD(LUTXY16);
FASTLED_SHARED_PTR_NO_FWD(LUTXYFLOAT);
FASTLED_SHARED_PTR_NO_FWD(LUTXYZFLOAT);

namespace lut_detail {
struct Position {
    u32 index;
    u32 blend;
};

// Compute divmod(alpha * maxIndex, Scale) without forming a 48-bit product.
// alpha <= Scale <= 65535, so the remainder product fits in u32 and
// the final index is at most maxIndex.
template <u32 Scale>
inline Position position(u32 alpha, u32 maxIndex) FL_NO_EXCEPT {
    const u32 whole = maxIndex / Scale;
    const u32 partial = alpha * (maxIndex % Scale);
    return {alpha * whole + partial / Scale, partial % Scale};
}
} // namespace lut_detail

// Templated lookup table.
template <typename T> class LUT {
  public:
    LUT(u32 length) FL_NO_EXCEPT : length(length) {
        T *ptr = PSRamAllocator<T>::Alloc(length);
        mDataHandle.reset(ptr);
        data = ptr;
    }
    // In this version the data is passed in but not managed by this object.
    LUT(u32 length, T *data) FL_NO_EXCEPT : length(length) { this->data = data; }
    ~LUT() FL_NO_EXCEPT {
        PSRamAllocator<T>::Free(mDataHandle.release());
        data = mDataHandle.get();
    }

    const T &operator[](u32 index) const FL_NO_EXCEPT { return data[index]; }

    const T &operator[](u16 index) const FL_NO_EXCEPT { return data[index]; }

    T *getDataMutable() FL_NO_EXCEPT { return data; }

    const T *getData() const FL_NO_EXCEPT { return data; }

    u32 size() const FL_NO_EXCEPT { return length; }

    T interp8(u8 alpha) FL_NO_EXCEPT {
        if (length == 0)
            return T();
        if (alpha == 0)
            return data[0];
        if (alpha == 255)
            return data[length - 1];

        const auto pos = lut_detail::position<255>(alpha, length - 1);
        const u32 idx0 = pos.index;
        const u32 idx1 = idx0 < length - 1 ? idx0 + 1 : idx0;
        const u8 blend = static_cast<u8>(pos.blend);

        const T &a = data[idx0];
        const T &b = data[idx1];
        return interpolate(a, b, blend, 255);
    }

    T interp16(u16 alpha) FL_NO_EXCEPT {
        if (length == 0)
            return T();
        if (alpha == 0)
            return data[0];
        if (alpha == 65535)
            return data[length - 1];

        const auto pos = lut_detail::position<65535>(alpha, length - 1);
        const u32 idx0 = pos.index;
        const u32 idx1 = idx0 < length - 1 ? idx0 + 1 : idx0;
        const u16 blend = static_cast<u16>(pos.blend);

        const T &a = data[idx0];
        const T &b = data[idx1];
        return interpolate(a, b, blend, 65535);
    }

  private:
    template <typename U, typename Blend, typename Scale>
    static U interpolate(const U &a, const U &b, Blend blend, Scale scale) FL_NO_EXCEPT {
        // Widen before subtraction: a full u32 delta times a 16-bit blend
        // needs 48 magnitude bits plus a sign. Keep vector operands by reference.
        using Operand = conditional_t<is_integral<U>::value && sizeof(U) <= sizeof(u32),
                                      i64, const U &>;
        Operand start = a;
        Operand end = b;
        return start + (end - start) * blend / scale;
    }

    template <typename Blend, typename Scale>
    static u16 interpolate(u16 a, u16 b, Blend blend, Scale scale) FL_NO_EXCEPT {
        // The magnitude fits u32, but not signed int. Apply the direction
        // after division so descending steps still truncate toward zero.
        const u32 delta = b >= a ? b - a : a - b;
        const u32 step = delta * blend / scale;
        return static_cast<u16>(b >= a ? a + step : a - step);
    }

    template <typename Blend, typename Scale>
    static u8 interpolate(u8 a, u8 b, Blend blend, Scale scale) FL_NO_EXCEPT {
        return static_cast<u8>(interpolate(u16(a), u16(b), blend, scale));
    }

    template <typename Blend, typename Scale>
    static float interpolate(float a, float b, Blend blend, Scale scale) FL_NO_EXCEPT {
        // Preserve ordinary rounding (including exact zero crossings) when
        // doubling the magnitude and multiplying by any u16 blend is safe.
        constexpr float limit = numeric_limits<float>::max() / 131072.0f;
        if (a >= -limit && a <= limit && b >= -limit && b <= limit)
            return a + (b - a) * blend / scale;

        // Normalize before multiplying. Across zero even the delta can
        // overflow, so weight the endpoints separately in that case.
        const float weight = static_cast<float>(blend) / scale;
        if ((a < 0.0f) != (b < 0.0f))
            return a * (1.0f - weight) + b * weight;
        return a + (b - a) * weight;
    }

    template <typename Blend, typename Scale>
    static vec2<u16> interpolate(const vec2<u16> &a, const vec2<u16> &b,
                                 Blend blend, Scale scale) FL_NO_EXCEPT {
        // Vector operators narrow each intermediate, so blend the axes separately.
        return {interpolate(a.x, b.x, blend, scale),
                interpolate(a.y, b.y, blend, scale)};
    }

    fl::unique_ptr<T> mDataHandle;
    T *data = nullptr;
    u32 length;
};

} // namespace fl
