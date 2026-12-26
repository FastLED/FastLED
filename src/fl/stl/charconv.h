#pragma once

///////////////////////////////////////////////////////////////////////////////
// FastLED Character Conversion Functions (charconv.h equivalents)
//
// Provides character/string conversion utilities similar to C++17 <charconv>
// but adapted for embedded platforms and FastLED's needs.
//
// All functions are in the fl:: namespace.
///////////////////////////////////////////////////////////////////////////////

#include "fl/stl/stdint.h"  // For u64, uint8_t
#include "fl/stl/cstddef.h" // For fl::size_t
#include "fl/stl/noexcept.h"
#include "fl/stl/static_assert.h"

namespace fl {

// Forward declaration to avoid circular dependency
class string;

/// @brief Convert an integer value to hexadecimal string representation
/// @tparam T Integral type
/// @param value The integer value to convert
/// @param uppercase If true, use uppercase hex digits (A-F), otherwise lowercase (a-f)
/// @param pad_to_width If true, pad with leading zeros to full type width (default: false for minimal representation)
/// @return Hexadecimal string representation of the value
///
/// Example usage:
/// @code
/// fl::string hex = fl::to_hex(255, false);              // "ff" (minimal)
/// fl::string hex_upper = fl::to_hex(255, true);         // "FF" (minimal uppercase)
/// fl::string hex_padded = fl::to_hex(255, false, true); // "000000ff" (padded to int width)
/// fl::string hex_neg = fl::to_hex(-16, false);          // "-10"
/// @endcode
template<typename T>
fl::string to_hex(T value, bool uppercase = false, bool pad_to_width = false) FL_NO_EXCEPT;

namespace detail {

/// @brief Integer width classification for hex conversion
enum class HexIntWidth : u8 {
    Width8 = 8,
    Width16 = 16,
    Width32 = 32,
    Width64 = 64
};

/// @brief Internal hex conversion function (implementation in charconv.cpp)
/// @param value The unsigned 64-bit value to convert
/// @param width The bit width classification of the original type
/// @param is_negative Whether the original value was negative (for signed types)
/// @param uppercase If true, use uppercase hex digits (A-F), otherwise lowercase (a-f)
/// @param pad_to_width If true, pad with leading zeros to full type width
/// @return Hexadecimal string representation
fl::string hex(u64 value, HexIntWidth width, bool is_negative, bool uppercase, bool pad_to_width) FL_NO_EXCEPT;

/// @brief Compile-time integer width determination (default - triggers error)
template<size_t Size>
constexpr HexIntWidth get_hex_int_width() FL_NO_EXCEPT {
    FL_STATIC_ASSERT(Size == 0, "Unsupported type size for hex conversion");
    return HexIntWidth::Width8; // Unreachable, but needed for compilation
}

/// @brief Specialization for 1-byte types (int8_t, uint8_t, char, etc.)
template<>
constexpr HexIntWidth get_hex_int_width<1>() FL_NO_EXCEPT {
    return HexIntWidth::Width8;
}

/// @brief Specialization for 2-byte types (int16_t, uint16_t, short, etc.)
template<>
constexpr HexIntWidth get_hex_int_width<2>() FL_NO_EXCEPT {
    return HexIntWidth::Width16;
}

/// @brief Specialization for 4-byte types (int32_t, uint32_t, int, etc.)
template<>
constexpr HexIntWidth get_hex_int_width<4>() FL_NO_EXCEPT {
    return HexIntWidth::Width32;
}

/// @brief Specialization for 8-byte types (i64, u64, long long, etc.)
template<>
constexpr HexIntWidth get_hex_int_width<8>() FL_NO_EXCEPT {
    return HexIntWidth::Width64;
}

} // namespace detail

// Low-level integer to string conversion functions
// These provide the foundational conversion logic for fl::string and fl::sstream

/// @brief Convert signed 32-bit integer to string buffer in given radix
/// @param value The integer value to convert
/// @param buffer Output buffer (must be at least 34 bytes for base 2, 12 for base 10, 12 for base 16)
/// @param radix Number base (2-36, typically 10 for decimal, 16 for hex, 8 for octal)
/// @return Number of characters written (excluding null terminator)
int itoa(i32 value, char *buffer, int radix) FL_NO_EXCEPT;

/// @brief Convert signed 64-bit integer to string buffer in given radix
/// @param value The signed 64-bit integer value to convert
/// @param buffer Output buffer (must be at least 66 bytes for base 2 with sign, 21 for base 10)
/// @param radix Number base (2-36, typically 10 for decimal, 16 for hex, 8 for octal)
/// @return Number of characters written (excluding null terminator)
int itoa64(i64 value, char *buffer, int radix) FL_NO_EXCEPT;

/// @brief Convert unsigned 32-bit integer to string buffer in given radix
/// @param value The unsigned integer value to convert
/// @param buffer Output buffer (must be at least 33 bytes for base 2, 11 for base 10, 9 for base 16)
/// @param radix Number base (2-36, typically 10 for decimal, 16 for hex, 8 for octal)
/// @return Number of characters written (excluding null terminator)
int utoa32(u32 value, char *buffer, int radix) FL_NO_EXCEPT;

/// @brief Convert unsigned 64-bit integer to string buffer in given radix
/// @param value The unsigned 64-bit integer value to convert
/// @param buffer Output buffer (must be at least 65 bytes for base 2, 21 for base 10, 17 for base 16)
/// @param radix Number base (2-36, typically 10 for decimal, 16 for hex, 8 for octal)
/// @return Number of characters written (excluding null terminator)
int utoa64(u64 value, char *buffer, int radix) FL_NO_EXCEPT;

/// @brief Convert floating point number to string buffer
/// @param value The float value to convert
/// @param buffer Output buffer (must be at least 64 bytes)
/// @param precision Number of decimal places (default: 2)
void ftoa(float value, char *buffer, int precision = 2) FL_NO_EXCEPT;

/// @brief Parse a floating point number from a character buffer
/// @param str The character buffer to parse
/// @param len The length of the buffer
/// @return The parsed float value (0.0f if parsing fails)
float parseFloat(const char *str, fl::size len) FL_NO_EXCEPT;

/// @brief Parse an integer from a character buffer
/// @param str The character buffer to parse
/// @param len The length of the buffer
/// @return The parsed integer value (0 if parsing fails)
int parseInt(const char *str, fl::size len) FL_NO_EXCEPT;

/// @brief Parse a 64-bit integer from a character buffer
/// @param str The character buffer to parse
/// @param len The length of the buffer
/// @return The parsed integer value (0 if parsing fails). A value that does
///         not fit is clamped to the smallest or largest i64.
/// @param clamped Set to true when the value did not fit; otherwise left alone
i64 parseInt64(const char *str, fl::size len, bool *clamped = nullptr) FL_NO_EXCEPT;

/// @brief Parse an integer from a null-terminated string
/// @param str The null-terminated string to parse
/// @return The parsed integer value (0 if parsing fails)
int parseInt(const char *str) FL_NO_EXCEPT;

} // namespace fl

///////////////////////////////////////////////////////////////////////////////
// Template Implementation Section
//
// NOTE: The template implementation for to_hex<T>() is defined at the END of
// fl/stl/string.h (after the fl::string class definition is complete).
// This avoids circular dependency issues where charconv.h is included by
// string.h before the string class is fully defined.
///////////////////////////////////////////////////////////////////////////////
