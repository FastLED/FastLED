#pragma once

#include "fl/stl/type_traits.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/move.h"
#include "fl/stl/noexcept.h"

namespace fl {
template <typename T, fl::size Extent> class span;
namespace detail {

// Copies are safe for non-owning views and trivial data. Passing scalars by
// value also avoids odr-using class constants in C++11.
template <typename T> struct map_by_value : fl::integral_constant<bool,
    fl::is_arithmetic<T>::value || fl::is_pointer<T>::value ||
    fl::is_enum<T>::value || fl::is_trivially_copyable<T>::value> {};
template <typename T, fl::size N> struct map_by_value<fl::span<T, N>> : fl::true_type {};

// Delay the traits until the write is instantiated (recursive mapped types).
// Keep the input alive only for this call. Reject implicit conversion and
// operator=(const T&) fallback when an owning type has no move assignment.
template <typename T> struct map_input {
    template <typename U, typename = fl::enable_if_t<fl::is_same<T, U>::value>,
              typename = decltype(static_cast<U &(U::*)(U &&)>(&U::operator=))>
    map_input(U &&src) FL_NO_EXCEPT : value(src) {}
    T &value;
};

template <typename T>
struct write_argument {
    using type = typename fl::conditional<map_by_value<T>::value, T, map_input<T>>::type;
    static T &get(T &value) FL_NO_EXCEPT { return value; }
    static T &get(map_input<T> &input) FL_NO_EXCEPT { return input.value; }
};

template <typename T>
void assign_mapped(T &dst, T &&src) FL_NO_EXCEPT {
    if (&dst != &src) dst = fl::move(src);
}

} // namespace detail
} // namespace fl
