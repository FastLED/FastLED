#pragma once

// JSON implementation types and helpers
// Internal header - do not include directly, use fl/stl/json.h instead

#include "fl/stl/int.h"
#include "fl/stl/string.h"
#include "fl/stl/vector.h"
#include "fl/stl/flat_map.h"
#include "fl/stl/variant.h"
#include "fl/stl/optional.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/cctype.h"
#include "fl/stl/charconv.h"
#include "fl/stl/limits.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/move.h"
#include "fl/stl/strstream.h"
#include "fl/stl/span.h"
#include "fl/stl/type_traits.h"
#include "fl/log/log.h"
#include "fl/task/promise.h" // For fl::task::Error type
#include "fl/stl/string_view.h"
#include "fl/stl/bit_cast.h"

#include "fl/system/sketch_macros.h"
#include "fl/stl/noexcept.h"

#ifndef FL_JSON_FLOAT_ENABLED
#define FL_JSON_FLOAT_ENABLED FL_PLATFORM_HAS_LARGE_MEMORY
#endif

#include "fl/stl/json/types_impl.h"

namespace fl {

namespace detail {

inline u32 json_round_shift_right_u64(u64 value, int shift) FL_NO_EXCEPT;
inline int json_floor_log2_u64(u64 value) FL_NO_EXCEPT;
inline u32 json_ieee754_float_bits_from_scaled_u64(
    u32 sign, u64 magnitude, int binary_exp) FL_NO_EXCEPT;
inline u32 json_ieee754_float_bits_from_double_bits(u64 bits) FL_NO_EXCEPT;
inline u64 json_ieee754_double_bits_from_float_bits(u32 bits) FL_NO_EXCEPT;
inline float json_double_to_float(double value) FL_NO_EXCEPT;
inline double json_float_to_double(float value) FL_NO_EXCEPT;
template <typename To, typename From>
inline To json_bit_copy(const From& value) FL_NO_EXCEPT;

// Nearest float to an i64, with integer operations only. A direct cast would link
// libgcc-nofp's `_floatdisf.o` and with it ~5 KB of soft-double helpers on no-FPU
// targets (FastLED #3076).
inline float json_i64_to_float(i64 value) FL_NO_EXCEPT {
    if (value >= -2147483647LL - 1 && value <= 2147483647LL) {
        return static_cast<float>(static_cast<fl::i32>(value));
    }
    u64 magnitude = value < 0 ? 0u - static_cast<u64>(value) : static_cast<u64>(value);
    u32 halvings = 0;
    while (magnitude > 0x7FFFFFFFu) {
        // The lowest bit stays set once a set bit is shifted out, so the
        // conversion below rounds as it would for the whole number.
        magnitude = (magnitude >> 1) | (magnitude & 1u);
        ++halvings;
    }
    // Undo the halvings in the exponent, which starts at bit 23.
    u32 bits = json_bit_copy<u32>(static_cast<float>(static_cast<fl::i32>(magnitude)));
    bits += halvings << 23;
    return json_bit_copy<float>(value < 0 ? bits | 0x80000000u : bits);
}

// Nearest double to an i64, with integer operations only, for the same reason.
inline double json_i64_to_double(i64 value) FL_NO_EXCEPT {
    if (sizeof(double) == sizeof(float)) {
        return json_float_to_double(json_i64_to_float(value));
    }
    if (value == 0) {
        return 0;
    }
    u64 magnitude = value < 0 ? 0u - static_cast<u64>(value) : static_cast<u64>(value);
    const u64 hidden_bit = static_cast<u64>(1) << 52;
    u32 exponent = 1023 + 52;
    for (; magnitude < hidden_bit; magnitude <<= 1) {
        --exponent;
    }
    int shift = 0;
    while ((magnitude >> shift) >= 2 * hidden_bit) {
        ++shift;
    }
    if (shift > 0) {
        const u64 half = static_cast<u64>(1) << (shift - 1);
        const u64 rest = magnitude & (2 * half - 1);
        magnitude >>= shift;
        if (rest > half || (rest == half && (magnitude & 1u))) {
            ++magnitude;
        }
        exponent += shift;
    }
    // Adding, not or-ing: a mantissa that was rounded up to 2^53 carries into
    // the exponent.
    u64 bits = (static_cast<u64>(exponent) << 52) + (magnitude - hidden_bit);
    if (value < 0) {
        bits |= static_cast<u64>(1) << 63;
    }
    return json_bit_copy<double>(bits);
}

inline void json_i64_convert(i64 value, float* out) FL_NO_EXCEPT {
    *out = json_i64_to_float(value);
}
inline void json_i64_convert(i64 value, double* out) FL_NO_EXCEPT {
    *out = json_i64_to_double(value);
}
template <typename T>
inline void json_i64_convert(i64 value, T* out) FL_NO_EXCEPT {
    *out = static_cast<T>(value);
}

} // namespace detail

struct json_value;

// Define Array and Object as pointers to avoid incomplete type issues
// We'll use heap-allocated containers for these to avoid alignment issues
using json_array = fl::vector<fl::shared_ptr<json_value>>;
using json_object = fl::flat_map<fl::string, fl::shared_ptr<json_value>, fl::StringFastLess>;

// parse_result struct to replace variant<T, task::Error>
template<typename T>
struct parse_result {
    T value;
    task::Error error;
    
    parse_result(const T& val) FL_NO_EXCEPT : value(val), error() {}
    parse_result(const task::Error& err) FL_NO_EXCEPT : value(), error(err) {}
    
    bool has_error() const FL_NO_EXCEPT { return !error.is_empty(); }
    const T& get_value() const FL_NO_EXCEPT { return value; }
    const task::Error& get_error() const FL_NO_EXCEPT { return error; }
    
    // Implicit conversion operator to allow using parse_result as T directly
    operator const T&() const FL_NO_EXCEPT {
        if (has_error()) {
            // This should ideally trigger some kind of error handling
            // For now, we'll just return the value (which might be default-initialized)
        }
        return value; 
    }
};

// Function to get a reference to a static null json_value
json_value& get_null_json_value() FL_NO_EXCEPT;

// Function to get a reference to a static empty json_object
json_object& get_empty_json_obj() FL_NO_EXCEPT;

// AI - pay attention to this - implementing visitor pattern
template<typename T>
struct default_value_visitor {
    const T& fallback;
    const T* result = nullptr;
    T storage; // Use instance storage instead of static

    default_value_visitor(const T& fb) FL_NO_EXCEPT : fallback(fb) {}

    // This is the method that fl::variant expects
    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT {
        // Dispatch to the correct operator() overload
        (*this)(value);
    }

    // Specific overload for the type T
    void operator()(const T& value) FL_NO_EXCEPT {
        result = &value;
    }
    
    // Special handling for integer conversions
    template<typename U>
    typename fl::enable_if<fl::is_integral<T>::value && fl::is_integral<U>::value, void>::type
    operator()(const U& value) FL_NO_EXCEPT {
        // Convert between integer types
        storage = static_cast<T>(value);
        result = &storage;
    }
    
    // Special handling for floating point to integer conversion
    template<typename U>
    typename fl::enable_if<fl::is_integral<T>::value && fl::is_floating_point<U>::value, void>::type
    operator()(const U& value) FL_NO_EXCEPT {
        // Convert float to integer
        storage = static_cast<T>(value);
        result = &storage;
    }
    
    // Special handling for integer to floating point conversion
    template<typename U>
    typename fl::enable_if<fl::is_floating_point<T>::value && fl::is_integral<U>::value, void>::type
    operator()(const U& value) FL_NO_EXCEPT {
        // Convert integer to float
        storage = static_cast<T>(value);
        result = &storage;
    }
    
    // Special handling for floating point to floating point conversion
    template<typename U>
    typename fl::enable_if<fl::is_floating_point<T>::value && fl::is_floating_point<U>::value && !fl::is_same<T, U>::value, void>::type
    operator()(const U& value) FL_NO_EXCEPT {
        // Convert between floating point types (e.g., double to float)
        storage = static_cast<T>(value);
        result = &storage;
    }
    
    // Generic overload for all other types
    template<typename U>
    typename fl::enable_if<
        !(fl::is_integral<T>::value && fl::is_integral<U>::value) &&
        !(fl::is_integral<T>::value && fl::is_floating_point<U>::value) &&
        !(fl::is_floating_point<T>::value && fl::is_integral<U>::value) &&
        !(fl::is_floating_point<T>::value && fl::is_floating_point<U>::value && !fl::is_same<T, U>::value),
        void>::type
    operator()(const U&) FL_NO_EXCEPT {
        // Do nothing for other types
    }
    
    // Special handling for nullptr_t
    void operator()(const fl::nullptr_t&) FL_NO_EXCEPT {
        // Do nothing - will return fallback
    }
};

// Visitor for converting values to int
template<typename IntType = i64>
struct int_conversion_visitor {
    fl::optional<IntType> result;

    template<typename Target>
    typename fl::enable_if<fl::is_signed<Target>::value, bool>::type
    is_i64_out_of_range(const i64& value) FL_NO_EXCEPT {
        const i64 min_val = static_cast<i64>((fl::numeric_limits<Target>::min)());
        const i64 max_val = static_cast<i64>((fl::numeric_limits<Target>::max)());
        if (value < min_val || value > max_val) {
            FL_WARN("JSON integer overflow: value " << value << " does not fit in target type (range: " << min_val << " to " << max_val << "), truncating");
            return true;
        }
        return false;
    }

    template<typename Target>
    typename fl::enable_if<!fl::is_signed<Target>::value, bool>::type
    is_i64_out_of_range(const i64& value) FL_NO_EXCEPT {
        const u64 max_val = static_cast<u64>((fl::numeric_limits<Target>::max)());
        if (value < 0 || static_cast<u64>(value) > max_val) {
            FL_WARN("JSON integer overflow: value " << value << " does not fit in target type (range: 0 to " << max_val << "), truncating");
            return true;
        }
        return false;
    }
    
    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT {
        // Dispatch to the correct operator() overload
        (*this)(value);
    }
    
    // Special handling to avoid conflict when IntType is i64
    template<typename T = IntType>
    typename fl::enable_if<!fl::is_same<T, i64>::value && !fl::is_same<T, double>::value, void>::type
    operator()(const IntType& value) FL_NO_EXCEPT {
        result = value;
    }
    
    // Special handling for i64 case
    template<typename T = IntType>
    typename fl::enable_if<fl::is_same<T, i64>::value, void>::type
    operator()(const i64& value) FL_NO_EXCEPT {
        result = value;
    }
    
    // Special handling for double case (when IntType is double)
    template<typename T = IntType>
    typename fl::enable_if<fl::is_same<T, double>::value, void>::type
    operator()(const double& value) FL_NO_EXCEPT {
        result = value;
    }
    
    // Special handling to avoid conflict when IntType is i64
    // With overflow detection and logging
    template<typename T = IntType>
    typename fl::enable_if<!fl::is_same<T, i64>::value, void>::type
    operator()(const i64& value) FL_NO_EXCEPT {
        is_i64_out_of_range<IntType>(value);
        result = static_cast<IntType>(value);
    }
    
    void operator()(const bool& value) FL_NO_EXCEPT {
        result = static_cast<IntType>(value ? 1 : 0);
    }

    // Special handling for float to int conversion
    void operator()(const float& value) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT FLOAT TO INT
        result = static_cast<IntType>(value);
    }

    // Special handling for double to int conversion
    template<typename T = IntType>
    typename fl::enable_if<!fl::is_same<T, double>::value, void>::type
    operator()(const double& value) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT FLOAT TO INT
        result = static_cast<IntType>(value);
    }

    void operator()(const fl::string& str) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT STRING TO INT
        // Try to parse the string as an integer using FastLED's StringFormatter
        // Validate by checking if string contains only digits (and optional +/- sign)
        bool isValidInt = true;
        fl::size startPos = 0;
        
        // Check for sign
        if (str.length() > 0 && (str[0] == '+' || str[0] == '-')) {
            startPos = 1;
        }
        
        // Check that all remaining characters are digits
        for (fl::size i = startPos; i < str.length(); i++) {
            if (!fl::isdigit(str[i])) {
                isValidInt = false;
                break;
            }
        }
        
        // If it looks like a valid integer, try to parse it
        if (isValidInt && str.length() > 0) {
            (*this)(fl::parseInt64(str.c_str(), str.length()));
        }
    }
    
    template<typename T>
    void operator()(const T&) FL_NO_EXCEPT {
        // Do nothing for other types
    }
};

// Specialization for i64 to avoid template conflicts
template<>
struct int_conversion_visitor<i64> {
    fl::optional<i64> result;
    
    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT {
        // Dispatch to the correct operator() overload
        (*this)(value);
    }
    
    void operator()(const i64& value) FL_NO_EXCEPT {
        result = value;
    }
    
    void operator()(const bool& value) FL_NO_EXCEPT {
        result = value ? 1 : 0;
    }

    void operator()(const float& value) FL_NO_EXCEPT {
        // AUTO CONVERT FLOAT TO INT. Route through int32 first to avoid the
        // direct (i64)float cast — libgcc's `__aeabi_f2lz` helper internally
        // chains through `_fixunssfdi.o` which anchors `__aeabi_dmul/dsub`
        // (soft-double helpers, ~6 KB on no-FPU targets). See FastLED #3002.
        // The variant only ever holds float (not double — see line 652), so
        // JSON numbers fitting in int32 cover every value the parser
        // currently emits; larger magnitudes saturate.
        if (value > static_cast<float>(2147483647)) {
            result = static_cast<i64>(2147483647);
        } else if (value < static_cast<float>(-2147483648.0f)) {
            result = static_cast<i64>(-2147483648LL);
        } else {
            result = static_cast<i64>(static_cast<fl::i32>(value));
        }
    }

    void operator()(const double& value) FL_NO_EXCEPT {
        // Same #3002 reasoning — but the variant never holds `double`, so
        // this overload is dead code in practice. Keep the direct cast for
        // semantic completeness; LTO will remove it.
        result = static_cast<i64>(value);
    }

    void operator()(const fl::string& str) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT STRING TO INT
        // Try to parse the string as an integer using FastLED's StringFormatter
        // Validate by checking if string contains only digits (and optional +/- sign)
        bool isValidInt = true;
        fl::size startPos = 0;
        
        // Check for sign
        if (str.length() > 0 && (str[0] == '+' || str[0] == '-')) {
            startPos = 1;
        }
        
        // Check that all remaining characters are digits
        for (fl::size i = startPos; i < str.length(); i++) {
            if (!fl::isdigit(str[i])) {
                isValidInt = false;
                break;
            }
        }
        
        // If it looks like a valid integer, try to parse it
        if (isValidInt && str.length() > 0) {
            result = fl::parseInt64(str.c_str(), str.length());
        }
    }
    
    template<typename T>
    void operator()(const T&) FL_NO_EXCEPT {
        // Do nothing for other types
    }
};

// Visitor for converting values to bool
struct BoolConversionVisitor {
    fl::optional<bool> result;

    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT {
        // Dispatch to the correct operator() overload
        (*this)(value);
    }

    void operator()(const bool& value) FL_NO_EXCEPT {
        result = value;
    }

    void operator()(const i64& value) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT INT TO BOOL
        // 0 → false, non-zero → true
        result = (value != 0);
    }

    void operator()(const float& value) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT FLOAT TO BOOL
        // 0.0 → false, non-zero → true
        result = (value != 0.0f);
    }

    void operator()(const double& value) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT DOUBLE TO BOOL
        // 0.0 → false, non-zero → true
        result = (value != 0.0);
    }

    void operator()(const fl::string& str) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT STRING TO BOOL
        // "true", "1", "yes", "on" (case insensitive) → true
        // "false", "0", "no", "off" (case insensitive) → false
        // Empty string → false
        // Invalid string → nullopt

        if (str.empty()) {
            result = false;
            return;
        }

        // Convert to lowercase for case-insensitive comparison
        fl::string lower = str;
        for (fl::size i = 0; i < lower.length(); i++) {
            lower[i] = fl::tolower(lower[i]);
        }

        // Check for true values
        if (lower == "true" || lower == "1" || lower == "yes" || lower == "on") {
            result = true;
            return;
        }

        // Check for false values
        if (lower == "false" || lower == "0" || lower == "no" || lower == "off") {
            result = false;
            return;
        }

        // Invalid string - don't set result (leave as nullopt)
    }

    template<typename T>
    void operator()(const T&) FL_NO_EXCEPT {
        // Do nothing for other types (arrays, objects, null)
    }
};

// Visitor for converting values to float
template<typename FloatType = double>
struct float_conversion_visitor {
    fl::optional<FloatType> result;
    
    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT {
        // Dispatch to the correct operator() overload
        (*this)(value);
    }
    
    void operator()(const FloatType& value) FL_NO_EXCEPT {
        result = value;
    }
    
    // Special handling to avoid conflict when FloatType is double.
    // Narrowing path: double -> float (FloatType resolves to float here).
    // Use the integer IEEE-754 bit-codec from #3038 so this never anchors
    // `__aeabi_d2f` on no-FPU targets. See FastLED #3022 / #3002.
    template<typename T = FloatType>
    typename fl::enable_if<!fl::is_same<T, double>::value, void>::type
    operator()(const double& value) FL_NO_EXCEPT {
        result = static_cast<FloatType>(detail::json_double_to_float(value));
    }

    // Special handling to avoid conflict when FloatType is float.
    // Widening path: float -> double (FloatType resolves to double here).
    // Use the integer IEEE-754 bit-codec companion so this never anchors
    // `__aeabi_f2d` on no-FPU targets. See FastLED #3022 / #3002.
    template<typename T = FloatType>
    typename fl::enable_if<!fl::is_same<T, float>::value, void>::type
    operator()(const float& value) FL_NO_EXCEPT {
        result = static_cast<FloatType>(detail::json_float_to_double(value));
    }
    
    void operator()(const i64& value) FL_NO_EXCEPT {
        // AUTO CONVERT INT TO FLOAT
        FloatType converted;
        detail::json_i64_convert(value, &converted);
        result = converted;
    }

    void operator()(const bool& value) FL_NO_EXCEPT {
        // Use float literals (1.0f / 0.0f), not double (1.0 / 0.0), to avoid
        // pulling the soft-double helpers. See FastLED #3076.
        result = static_cast<FloatType>(value ? 1.0f : 0.0f);
    }

    void operator()(const fl::string& str) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT STRING TO FLOAT
        // Try to parse the string as a float using FastLED's StringFormatter
        // Validate by checking if string contains valid float characters
        bool isValidFloat = true;
        bool hasDecimal = false;
        fl::size startPos = 0;

        // Check for sign
        if (str.length() > 0 && (str[0] == '+' || str[0] == '-')) {
            startPos = 1;
        }

        // Check that all remaining characters are valid for a float
        for (fl::size i = startPos; i < str.length(); i++) {
            char c = str[i];
            if (c == '.') {
                if (hasDecimal) {
                    // Multiple decimal points
                    isValidFloat = false;
                    break;
                }
                hasDecimal = true;
            } else if (!fl::isdigit(c) && c != 'e' && c != 'E') {
                isValidFloat = false;
                break;
            }
        }

        // If it looks like a valid float, try to parse it
        if (isValidFloat && str.length() > 0) {
            // For simple cases, we can use a more precise approach
            // Check if it's a simple decimal number
            bool isSimpleDecimal = true;
            for (fl::size i = startPos; i < str.length(); i++) {
                char c = str[i];
                if (c != '.' && !fl::isdigit(c)) {
                    isSimpleDecimal = false;
                    break;
                }
            }

#if FL_PLATFORM_HAS_LARGE_MEMORY
            if (isSimpleDecimal) {
                // For simple decimals, we can do a more direct conversion
                float parsed = fl::parseFloat(str.c_str(), str.length());
                result = static_cast<FloatType>(parsed);
            } else {
                // For complex floats (with exponents), use the standard approach
                float parsed = fl::parseFloat(str.c_str(), str.length());
                result = static_cast<FloatType>(parsed);
            }
#else
            // Low-memory gate per FastLED #3224 Tier 1A: drop the string -> float
            // path. `fl::parseFloat` uses float arithmetic (mul/add/div) which
            // anchors `__aeabi_fmul / fadd / fsub / fdiv` (~4.5 KB of single-prec
            // soft-FP on no-FPU targets). The integer-only LPC8xx RPC contract
            // never receives JSON float strings, so saturate to zero.
            (void)isSimpleDecimal;
            result = static_cast<FloatType>(0);
#endif
        }
    }

    template<typename T>
    void operator()(const T&) FL_NO_EXCEPT {
        // Do nothing for other types
    }
};

// Specialization for double to avoid template conflicts
template<>
struct float_conversion_visitor<double> {
    fl::optional<double> result;
    
    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT {
        // Dispatch to the correct operator() overload
        (*this)(value);
    }
    
    void operator()(const double& value) FL_NO_EXCEPT {
        result = value;
    }

    void operator()(const float& value) FL_NO_EXCEPT {
        // Widening float -> double via the integer IEEE-754 bit-codec
        // companion to `json_double_to_float`. Even though `as_double()`
        // is DCE'd from LowMemory builds today (per line 564 below),
        // routing through the bit-codec means a future caller that keeps
        // `as_double()` alive on a no-FPU target won't drag in
        // `__aeabi_f2d`. See FastLED #3022 / #3002.
        result = detail::json_float_to_double(value);
    }
    
    void operator()(const i64& value) FL_NO_EXCEPT {
        // AUTO CONVERT INT TO FLOAT
        result = detail::json_i64_to_double(value);
    }
    
    void operator()(const bool& value) FL_NO_EXCEPT {
        result = value ? 1.0 : 0.0;
    }
    
    void operator()(const fl::string& str) FL_NO_EXCEPT {
        // NEW INSTRUCTIONS: AUTO CONVERT STRING TO FLOAT
        // Try to parse the string as a float using FastLED's StringFormatter
        // Validate by checking if string contains valid float characters
        bool isValidFloat = true;
        bool hasDecimal = false;
        fl::size startPos = 0;
        
        // Check for sign
        if (str.length() > 0 && (str[0] == '+' || str[0] == '-')) {
            startPos = 1;
        }
        
        // Check that all remaining characters are valid for a float
        for (fl::size i = startPos; i < str.length(); i++) {
            char c = str[i];
            if (c == '.') {
                if (hasDecimal) {
                    // Multiple decimal points
                    isValidFloat = false;
                    break;
                }
                hasDecimal = true;
            } else if (!fl::isdigit(c) && c != 'e' && c != 'E') {
                isValidFloat = false;
                break;
            }
        }
        
        // If it looks like a valid float, try to parse it
        if (isValidFloat && str.length() > 0) {
            // For simple cases, we can use a more precise approach
            // Check if it's a simple decimal number
            bool isSimpleDecimal = true;
            for (fl::size i = startPos; i < str.length(); i++) {
                char c = str[i];
                if (c != '.' && !fl::isdigit(c)) {
                    isSimpleDecimal = false;
                    break;
                }
            }
            
#if FL_PLATFORM_HAS_LARGE_MEMORY
            if (isSimpleDecimal) {
                // For simple decimals, we can do a more direct conversion
                float parsed = fl::parseFloat(str.c_str(), str.length());
                result = static_cast<double>(parsed);
            } else {
                // For complex floats (with exponents), use the standard approach
                float parsed = fl::parseFloat(str.c_str(), str.length());
                result = static_cast<double>(parsed);
            }
#else
            // Low-memory gate per FastLED #3224 Tier 1A; see scalar specialization.
            (void)isSimpleDecimal;
            result = 0.0;
#endif
        }
    }

    template<typename T>
    void operator()(const T&) FL_NO_EXCEPT {
        // Do nothing for other types
    }
};

// Visitor for converting values to string
struct StringConversionVisitor {
    fl::optional<fl::string> result;

    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT {
        // Dispatch to the correct operator() overload
        (*this)(value);
    }

    void operator()(const fl::string& value) FL_NO_EXCEPT {
        result = value;
    }

    void operator()(const i64& value) FL_NO_EXCEPT {
        // Convert integer to string
        result = fl::to_string(value);
    }

    void operator()(const double& value) FL_NO_EXCEPT {
#if FL_PLATFORM_HAS_LARGE_MEMORY
        // Convert double to string with higher precision for JSON representation
        result = fl::to_string(static_cast<float>(value), 6);
#else
        // Low-memory gate per FastLED #3224 Tier 1A: drop the float -> string
        // path. `fl::to_string(float, prec)` calls `basic_string::append(float,
        // int)` which calls `ftoa` -> `printf_detail::format_float` -- that
        // anchors `__aeabi_fadd/fsub/fmul/f2iz/fcmp*` (~3 KB single-prec
        // soft-FP on no-FPU). LPC8xx integer-only RPC contract never emits
        // floats so this path is unreachable; saturate to "0".
        (void)value;
        result = "0";
#endif
    }

    void operator()(const float& value) FL_NO_EXCEPT {
#if FL_PLATFORM_HAS_LARGE_MEMORY
        // Convert float to string with higher precision for JSON representation
        result = fl::to_string(value, 6);
#else
        // Low-memory gate per FastLED #3224 Tier 1A; see double overload.
        (void)value;
        result = "0";
#endif
    }

    void operator()(const bool& value) FL_NO_EXCEPT {
        // Convert bool to string
        result = value ? "true" : "false";
    }

    void operator()(const fl::nullptr_t&) FL_NO_EXCEPT {
        // Convert null to string
        result = "null";
    }

    template<typename T>
    void operator()(const T&) FL_NO_EXCEPT {
        // Do nothing for other types (arrays, objects)
    }
};

// SizeVisitor was removed in FastLED #3235 Tier 2E Phase 1; `json::size()`
// now uses direct `data.ptr<T>()` tag checks (see below). Keeping a stub
// for any external code that referenced the type by name.
//
// NOTE: removing this struct also removes the per-(T × SizeVisitor)
// `visit_fn` thunk instantiations the variant would otherwise emit for
// each of the 10 alternatives.

// Forward declarations for visitors (defined after json_value)
template<typename T> struct NumericExtractVisitor;
template<typename T> struct CopyToVisitor;
template<typename T, typename OutputIt> struct CopyToOutputIteratorVisitor;

// The JSON node
struct json_value {
    // Forward declarations for nested iterator classes
    class iterator;
    class const_iterator;
    
    // Friend declarations
    friend class json;
    
    // The variant holds exactly one of these alternatives
    using variant_t = fl::variant<
        fl::nullptr_t,   // null
        bool,            // true/false
        i64,         // integer
        float,           // floating-point (changed from double to float)
        fl::string,      // string
        json_array,           // array
        json_object,          // object
        fl::vector<i16>, // audio data (specialized array of int16_t)
        fl::vector<u8>, // byte data (specialized array of uint8_t)
        fl::vector<float>    // float data (specialized array of float)
    >;

    typedef json_value::iterator iterator;
    typedef json_value::const_iterator const_iterator;

    variant_t data;

    // Constructors
    json_value() FL_NO_EXCEPT : data(nullptr) {}
    json_value(fl::nullptr_t) FL_NO_EXCEPT : data(nullptr) {}
    json_value(bool b) FL_NO_EXCEPT : data(b) {}
    json_value(i64 i) FL_NO_EXCEPT : data(i) {}
    // Explicit int/unsigned constructors to prevent ambiguity on platforms where
    // int != i64 (e.g., 32-bit ARM with GCC). Without these, int is equally
    // convertible to bool, i64, and float.
    json_value(int i) FL_NO_EXCEPT : data(static_cast<i64>(i)) {}
    json_value(unsigned int i) FL_NO_EXCEPT : data(static_cast<i64>(i)) {}
    json_value(float f) FL_NO_EXCEPT : data(f) {}  // Changed from double to float
    json_value(const fl::string& s) FL_NO_EXCEPT : data(s) {
    }
    json_value(const json_array& a) FL_NO_EXCEPT : data(a) {
        //FL_WARN("Created json_value with array");
    }
    json_value(const json_object& o) FL_NO_EXCEPT : data(o) {
        //FL_WARN("Created json_value with object");
    }
    json_value(const fl::vector<i16>& audio) FL_NO_EXCEPT : data(audio) {
        //FL_WARN("Created json_value with audio data");
    }
    
    json_value(fl::vector<i16>&& audio) FL_NO_EXCEPT : data(fl::move(audio)) {
        //FL_WARN("Created json_value with moved audio data");
    }
    
    json_value(const fl::vector<u8>& bytes) FL_NO_EXCEPT : data(bytes) {
        //FL_WARN("Created json_value with byte data");
    }
    
    json_value(fl::vector<u8>&& bytes) FL_NO_EXCEPT : data(fl::move(bytes)) {
        //FL_WARN("Created json_value with moved byte data");
    }
    
    json_value(const fl::vector<float>& floats) FL_NO_EXCEPT : data(floats) {
        //FL_WARN("Created json_value with float data");
    }
    
    json_value(fl::vector<float>&& floats) FL_NO_EXCEPT : data(fl::move(floats)) {
        //FL_WARN("Created json_value with moved float data");
    }

    // Copy constructor
    json_value(const json_value& other) FL_NO_EXCEPT : data(other.data) {}

    json_value& operator=(const json_value& other) FL_NO_EXCEPT {
        data = other.data;
        return *this;
    }

    json_value& operator=(json_value&& other) FL_NO_EXCEPT {
        data = fl::move(other.data);
        return *this;
    }

    template<typename T>
    typename fl::enable_if<!fl::is_same<typename fl::remove_cv<typename fl::remove_reference<T>::type>::type, json_value>::value, json_value&>::type
    operator=(T&& value) FL_NO_EXCEPT {
        data = fl::forward<T>(value);
        return *this;
    }

    json_value& operator=(fl::nullptr_t) FL_NO_EXCEPT {
        data = nullptr;
        return *this;
    }

    json_value& operator=(bool b) FL_NO_EXCEPT {
        data = b;
        return *this;
    }

    json_value& operator=(i64 i) FL_NO_EXCEPT {
        data = i;
        return *this;
    }

    json_value& operator=(double d) FL_NO_EXCEPT {
        data = detail::json_double_to_float(d);
        return *this;
    }
    
    json_value& operator=(float f) FL_NO_EXCEPT {
        data = f;
        return *this;
    }

    json_value& operator=(fl::string s) FL_NO_EXCEPT {
        data = fl::move(s);
        return *this;
    }

    json_value& operator=(json_array a) FL_NO_EXCEPT {
        data = fl::move(a);
        return *this;
    }
    
    json_value& operator=(fl::vector<i16> audio) FL_NO_EXCEPT {
        data = fl::move(audio);
        return *this;
    }
    
    json_value& operator=(fl::vector<u8> bytes) FL_NO_EXCEPT {
        data = fl::move(bytes);
        return *this;
    }
    
    json_value& operator=(fl::vector<float> floats) FL_NO_EXCEPT {
        data = fl::move(floats);
        return *this;
    }

    // Special constructor for char values
    static fl::shared_ptr<json_value> from_char(char c) FL_NO_EXCEPT {
        return fl::make_shared<json_value>(fl::string(1, c));
    }
    
    // Visitor pattern implementation
    template<typename Visitor>
    auto visit(Visitor&& visitor) FL_NO_EXCEPT -> decltype(visitor(fl::nullptr_t{})) {
        return data.visit(fl::forward<Visitor>(visitor));
    }
    
    template<typename Visitor>
    auto visit(Visitor&& visitor) const FL_NO_EXCEPT -> decltype(visitor(fl::nullptr_t{})) {
        return data.visit(fl::forward<Visitor>(visitor));
    }

    // Type queries - using is<T>() instead of index() for fl::variant
    bool is_null() const FL_NO_EXCEPT { 
        //FL_WARN("is_null called, tag=" << data.tag());
        return data.is<fl::nullptr_t>(); 
    }
    bool is_bool() const FL_NO_EXCEPT { 
        //FL_WARN("is_bool called, tag=" << data.tag());
        return data.is<bool>(); 
    }
    bool is_int() const FL_NO_EXCEPT {
        //FL_WARN("is_int called, tag=" << data.tag());
        return data.is<i64>();
    }
    bool is_double() const FL_NO_EXCEPT { 
        //FL_WARN("is_double called, tag=" << data.tag());
        return data.is<float>(); 
    }
    bool is_float() const FL_NO_EXCEPT {
        return data.is<float>();
    }
    // is_number() returns true if the value is any numeric type (int or float)
    bool is_number() const FL_NO_EXCEPT {
        return is_int() || is_float();
    }
    bool is_string() const FL_NO_EXCEPT { 
        //FL_WARN("is_string called, tag=" << data.tag());
        return data.is<fl::string>(); 
    }
    bool is_array() const FL_NO_EXCEPT {
        // FastLED #3235 Tier 2E Phase 1: replace `IsArrayVisitor` +
        // `data.visit(visitor)` (which would emit 10 per-alternative
        // `visit_fn<T, IsArrayVisitor>` thunks) with direct tag checks
        // via `data.is<T>()`. Same behavior; no visitor instantiation.
        return data.is<json_array>() ||
               data.is<fl::vector<i16>>() ||
               data.is<fl::vector<u8>>() ||
               data.is<fl::vector<float>>();
    }
    
    // Returns true only for json_array (not specialized array types)
    bool is_generic_array() const FL_NO_EXCEPT {
        return data.is<json_array>();
    }
    
    bool is_object() const FL_NO_EXCEPT { 
        //FL_WARN("is_object called, tag=" << data.tag());
        return data.is<json_object>(); 
    }
    bool is_audio() const FL_NO_EXCEPT {
        //FL_WARN("is_audio called, tag=" << data.tag());
        return data.is<fl::vector<i16>>();
    }
    bool is_bytes() const FL_NO_EXCEPT {
        //FL_WARN("is_bytes called, tag=" << data.tag());
        return data.is<fl::vector<u8>>();
    }
    bool is_floats() const FL_NO_EXCEPT {
        //FL_WARN("is_floats called, tag=" << data.tag());
        return data.is<fl::vector<float>>();
    }

    // Safe extractors (return optional values, not references)
    fl::optional<bool> as_bool() FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }

        BoolConversionVisitor visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    fl::optional<i64> as_int() FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        int_conversion_visitor<i64> visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    template<typename IntType>
    fl::optional<IntType> as_int() FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        int_conversion_visitor<IntType> visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    fl::optional<double> as_double() const FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        float_conversion_visitor<double> visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    fl::optional<float> as_float() FL_NO_EXCEPT {
        return as_float<float>();
    }
    
    template<typename FloatType>
    fl::optional<FloatType> as_float() FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        float_conversion_visitor<FloatType> visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    fl::optional<fl::string> as_string() FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        StringConversionVisitor visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    // Zero-copy pointer accessors (non-const)
    json_array*           as_array() FL_NO_EXCEPT { return data.ptr<json_array>(); }
    json_object*          as_object() FL_NO_EXCEPT { return data.ptr<json_object>(); }

    // Const overloads
    fl::optional<bool> as_bool() const FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }

        BoolConversionVisitor visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    fl::optional<i64> as_int() const FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        int_conversion_visitor<i64> visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    template<typename IntType>
    fl::optional<IntType> as_int() const FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        int_conversion_visitor<IntType> visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    fl::optional<float> as_float() const FL_NO_EXCEPT {
        return as_float<float>();
    }
    
    template<typename FloatType>
    fl::optional<FloatType> as_float() const FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        float_conversion_visitor<FloatType> visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    fl::optional<fl::string> as_string() const FL_NO_EXCEPT {
        // Check if we have a valid value first
        if (data.empty()) {
            return fl::nullopt;
        }
        
        StringConversionVisitor visitor;
        data.visit(visitor);
        return visitor.result;
    }
    
    // Zero-copy pointer accessors (const)
    const json_array*           as_array()   const FL_NO_EXCEPT { return data.ptr<json_array>(); }
    const json_object*          as_object()  const FL_NO_EXCEPT { return data.ptr<json_object>(); }

    // Explicit copy methods - use when you need an owned copy or packed-array conversion
  private:
    // Appends `element`. False if it is empty or the array could not grow.
    static bool push_element(json_array& out,
                             fl::shared_ptr<json_value> element) FL_NO_EXCEPT;

  public:
    fl::optional<json_array> clone_array() const FL_NO_EXCEPT {
        auto ptr = data.ptr<json_array>();
        if (ptr) return fl::optional<json_array>(*ptr);
        // Handle specialized array types by converting them to regular json_array
        if (data.is<fl::vector<i16>>()) {
            auto audioPtr = data.ptr<fl::vector<i16>>();
            json_array result;
            for (const auto& item : *audioPtr) {
                if (!push_element(result, fl::make_shared<json_value>(static_cast<i64>(item)))) {
                    return fl::nullopt;  // never hand out an empty element
                }
            }
            return fl::optional<json_array>(result);
        }
        if (data.is<fl::vector<u8>>()) {
            auto bytePtr = data.ptr<fl::vector<u8>>();
            json_array result;
            for (const auto& item : *bytePtr) {
                if (!push_element(result, fl::make_shared<json_value>(static_cast<i64>(item)))) {
                    return fl::nullopt;  // never hand out an empty element
                }
            }
            return fl::optional<json_array>(result);
        }
        if (data.is<fl::vector<float>>()) {
            auto floatPtr = data.ptr<fl::vector<float>>();
            json_array result;
            for (const auto& item : *floatPtr) {
                if (!push_element(result, fl::make_shared<json_value>(item))) {
                    return fl::nullopt;  // never hand out an empty element
                }
            }
            return fl::optional<json_array>(result);
        }
        return fl::nullopt;
    }
    fl::optional<json_object> clone_object() const FL_NO_EXCEPT {
        auto ptr = data.ptr<json_object>();
        return ptr ? fl::optional<json_object>(*ptr) : fl::nullopt;
    }

    // Copy packed-array elements into a caller-owned span with type conversion.
    // Returns number of elements copied (min of array size and span size).
    // Returns 0 if this value is not a numeric array.
    template<typename T>
    size_t copy_to(fl::span<T> out) const FL_NO_EXCEPT {
        CopyToVisitor<T> visitor(out);
        data.visit(visitor);
        return visitor.result;
    }

    // Stream packed-array elements into an output iterator with type conversion.
    // Use with fl::back_inserter(container) to append to any container.
    // Returns number of elements written. Returns 0 if not a numeric array.
    template<typename T, typename OutputIt>
    size_t copy_to_output_iterator(OutputIt out) const FL_NO_EXCEPT {
        CopyToOutputIteratorVisitor<T, OutputIt> visitor(out);
        data.visit(visitor);
        return visitor.result;
    }

    // Overload for back_insert_iterator: T deduced from container's value_type
    template<typename Container>
    size_t copy_to_output_iterator(fl::back_insert_iterator<Container> out) const FL_NO_EXCEPT {
        using T = typename Container::value_type;
        CopyToOutputIteratorVisitor<T, fl::back_insert_iterator<Container>> visitor(out);
        data.visit(visitor);
        return visitor.result;
    }

    // Generic getter template method
    template<typename T>
    fl::optional<T> get() const FL_NO_EXCEPT {
        auto ptr = data.ptr<T>();
        return ptr ? fl::optional<T>(*ptr) : fl::nullopt;
    }
    
    template<typename T>
    fl::optional<T> get() FL_NO_EXCEPT {
        auto ptr = data.ptr<T>();
        return ptr ? fl::optional<T>(*ptr) : fl::nullopt;
    }

    // Iterator support for objects and arrays
    iterator begin() FL_NO_EXCEPT {
        if (is_object()) {
            auto ptr = data.ptr<json_object>();
            return iterator(ptr->begin());
        }
        // Use temporary empty object to avoid static initialization conflicts with Teensy
        return iterator(json_object().begin());
    }
    
    iterator end() FL_NO_EXCEPT {
        if (is_object()) {
            auto ptr = data.ptr<json_object>();
            return iterator(ptr->end());
        }
        // Use temporary empty object to avoid static initialization conflicts with Teensy
        return iterator(json_object().end());
    }
    
    const_iterator begin() const FL_NO_EXCEPT {
        if (is_object()) {
            auto ptr = data.ptr<const json_object>();
            if (!ptr) return const_iterator::from_iterator(json_object().begin());
            return const_iterator::from_iterator(ptr->begin());
        }
        // Use temporary empty object to avoid static initialization conflicts with Teensy
        return const_iterator::from_iterator(json_object().begin());
    }
    
    const_iterator end() const FL_NO_EXCEPT {
        if (is_object()) {
            auto ptr = data.ptr<const json_object>();
            if (!ptr) return const_iterator::from_iterator(json_object().end());
            return const_iterator::from_iterator(ptr->end());
        }
        // Use temporary empty object to avoid static initialization conflicts with Teensy
        return const_iterator::from_iterator(json_object().end());
    }
    
    // Iterator support for packed arrays
    template<typename T>
    class array_iterator {
    private:
        using variant_t = typename json_value::variant_t;
        variant_t* mVariant;
        size_t mIndex;
        
        // Helper to get the size of the array regardless of its type
        size_t get_size() const FL_NO_EXCEPT {
            if (!mVariant) return 0;
            
            if (mVariant->is<json_array>()) {
                auto ptr = mVariant->ptr<json_array>();
                return ptr ? ptr->size() : 0;
            }
            
            if (mVariant->is<fl::vector<i16>>()) {
                auto ptr = mVariant->ptr<fl::vector<i16>>();
                return ptr ? ptr->size() : 0;
            }
            
            if (mVariant->is<fl::vector<u8>>()) {
                auto ptr = mVariant->ptr<fl::vector<u8>>();
                return ptr ? ptr->size() : 0;
            }
            
            if (mVariant->is<fl::vector<float>>()) {
                auto ptr = mVariant->ptr<fl::vector<float>>();
                return ptr ? ptr->size() : 0;
            }
            
            return 0;
        }
        
        // Helper to convert current element to target type T
        parse_result<T> get_value() const FL_NO_EXCEPT {
            if (!mVariant || mIndex >= get_size()) {
                return parse_result<T>(task::Error("Index out of bounds"));
            }
            
            if (mVariant->is<json_array>()) {
                auto ptr = mVariant->ptr<json_array>();
                if (ptr && mIndex < ptr->size() && (*ptr)[mIndex]) {
                    auto& val = *((*ptr)[mIndex]);
                    
                    // Try to convert to T using the json_value conversion methods
                    // Using FastLED type traits instead of std:: ones
                    if (fl::is_same<T, bool>::value) {
                        auto opt = val.as_bool();
                        if (opt) {
                            return parse_result<T>(*opt);
                        } else {
                            return parse_result<T>(task::Error("Cannot convert to bool"));
                        }
                    } else if (fl::is_integral<T>::value && fl::is_signed<T>::value) {
                        auto opt = val.template as_int<T>();
                        if (opt) {
                            return parse_result<T>(*opt);
                        } else {
                            return parse_result<T>(task::Error("Cannot convert to signed integer"));
                        }
                    } else if (fl::is_integral<T>::value && !fl::is_signed<T>::value) {
                        // For unsigned types, we check that it's integral but not signed
                        auto opt = val.template as_int<T>();
                        if (opt) {
                            return parse_result<T>(*opt);
                        } else {
                            return parse_result<T>(task::Error("Cannot convert to unsigned integer"));
                        }
                    } else if (fl::is_floating_point<T>::value) {
                        auto opt = val.template as_float<T>();
                        if (opt) {
                            return parse_result<T>(*opt);
                        } else {
                            return parse_result<T>(task::Error("Cannot convert to floating point"));
                        }
                    }
                } else {
                    return parse_result<T>(task::Error("Invalid array access"));
                }
            }
            
            if (mVariant->is<fl::vector<i16>>()) {
                auto ptr = mVariant->ptr<fl::vector<i16>>();
                if (ptr && mIndex < ptr->size()) {
                    return parse_result<T>(static_cast<T>((*ptr)[mIndex]));
                } else {
                    return parse_result<T>(task::Error("Index out of bounds in i16 array"));
                }
            }
            
            if (mVariant->is<fl::vector<u8>>()) {
                auto ptr = mVariant->ptr<fl::vector<u8>>();
                if (ptr && mIndex < ptr->size()) {
                    return parse_result<T>(static_cast<T>((*ptr)[mIndex]));
                } else {
                    return parse_result<T>(task::Error("Index out of bounds in u8 array"));
                }
            }
            
            if (mVariant->is<fl::vector<float>>()) {
                auto ptr = mVariant->ptr<fl::vector<float>>();
                if (ptr && mIndex < ptr->size()) {
                    return parse_result<T>(static_cast<T>((*ptr)[mIndex]));
                } else {
                    return parse_result<T>(task::Error("Index out of bounds in float array"));
                }
            }
            
            return parse_result<T>(task::Error("Unknown array type"));
        }
        
    public:
        array_iterator() FL_NO_EXCEPT : mVariant(nullptr), mIndex(0) {}
        array_iterator(variant_t* variant, size_t index) FL_NO_EXCEPT : mVariant(variant), mIndex(index) {}
        
        parse_result<T> operator*() const FL_NO_EXCEPT {
            return get_value();
        }
        
        array_iterator& operator++() FL_NO_EXCEPT {
            ++mIndex;
            return *this;
        }
        
        array_iterator operator++(int) FL_NO_EXCEPT {
            array_iterator tmp(*this);
            ++(*this);
            return tmp;
        }
        
        bool operator!=(const array_iterator& other) const FL_NO_EXCEPT {
            return mIndex != other.mIndex || mVariant != other.mVariant;
        }
        
        bool operator==(const array_iterator& other) const FL_NO_EXCEPT {
            return mIndex == other.mIndex && mVariant == other.mVariant;
        }
    };
    
    // Begin/end methods for array iteration
    template<typename T>
    array_iterator<T> begin_array() FL_NO_EXCEPT {
        if (is_array()) {
            return array_iterator<T>(&data, 0);
        }
        return array_iterator<T>();
    }
    
    template<typename T>
    array_iterator<T> end_array() FL_NO_EXCEPT {
        if (is_array()) {
            return array_iterator<T>(&data, size());
        }
        return array_iterator<T>();
    }
    
    template<typename T>
    array_iterator<T> begin_array() const FL_NO_EXCEPT {
        if (is_array()) {
            return array_iterator<T>(const_cast<variant_t*>(&data), 0);
        }
        return array_iterator<T>();
    }
    
    template<typename T>
    array_iterator<T> end_array() const FL_NO_EXCEPT {
        if (is_array()) {
            return array_iterator<T>(const_cast<variant_t*>(&data), size());
        }
        return array_iterator<T>();
    }
    
    // Free functions for range-based for loops
    friend iterator begin(json_value& v) FL_NO_EXCEPT { return v.begin(); }
    friend iterator end(json_value& v) FL_NO_EXCEPT { return v.end(); }
    friend const_iterator begin(const json_value& v) FL_NO_EXCEPT { return v.begin(); }
    friend const_iterator end(const json_value& v) FL_NO_EXCEPT { return v.end(); }

    // Indexing for fluid chaining.
    //
    // Both overloads create a missing element or key, and return a reference.
    // If memory for it cannot be allocated, that element or key is not stored
    // (an array may keep some of the null padding before it, and a value that
    // was not an array stays an empty array), and the returned reference is a
    // discard slot: a write to it is lost, and the shared null value that
    // readers get is not affected. All refused subscripts share that slot and
    // each one resets it, so do not keep the reference.
    //
    // These operators report no write status. size() and contains() do not
    // give one: a packed array that could not be converted still has the
    // index. When a write must not be lost, read the value back through a
    // const accessor.
  private:
    // Assignment through a refused subscript must never mutate the null
    // value shared by readers. Reset the discard slot before each use.
    static json_value& failed_write() FL_NO_EXCEPT;

  public:
    json_value& operator[](size_t idx) FL_NO_EXCEPT {
        if (!is_array()) data = json_array{};
        // Handle regular json_array
        if (data.is<json_array>()) {
            auto ptr = data.ptr<json_array>();
            if (!ptr) return failed_write(); // Handle error case
            auto &arr = *ptr;
            if (idx >= arr.size()) {
                // Resize array and fill with null values
                for (size_t i = arr.size(); i <= idx; i++) {
                    auto child = fl::make_shared<json_value>();
                    if (!child) break;  // never store an empty element
                    arr.push_back(fl::move(child));
                }
            }
            if (idx >= arr.size()) return failed_write(); // Handle error case
            return *arr[idx];
        }
        // For packed arrays, we need to convert them to regular arrays first
        // This is needed for compatibility with existing code that expects json_array
        if (data.is<fl::vector<i16>>() ||
            data.is<fl::vector<u8>>() ||
            data.is<fl::vector<float>>()) {
            // Convert to regular json_array (needs a copy/conversion)
            auto arr = clone_array();
            if (arr) {
                data = fl::move(*arr);
                auto ptr = data.ptr<json_array>();
                if (!ptr) return failed_write();
                auto &jsonArr = *ptr;
                if (idx >= jsonArr.size()) {
                    // Resize array and fill with null values
                    for (size_t i = jsonArr.size(); i <= idx; i++) {
                        auto child = fl::make_shared<json_value>();
                        if (!child) break;  // never store an empty element
                        jsonArr.push_back(fl::move(child));
                    }
                }
                if (idx >= jsonArr.size()) return failed_write();
                return *jsonArr[idx];
            }
        }
        return failed_write();
    }
    
    json_value& operator[](const fl::string &key) FL_NO_EXCEPT {
        auto *obj = data.ptr<json_object>();
        if (obj) {
            auto found = obj->find(key);
            if (found != obj->end() && found->second) return *found->second;
        }
        auto child = fl::make_shared<json_value>();
        auto *result = child.get();
        if (!result) return failed_write();
        if (obj) {
            if (!obj->try_set(key, fl::move(child))) return failed_write();
        } else {
            json_object staged;
            if (!staged.try_set(key, fl::move(child))) return failed_write();
            data = fl::move(staged);
        }
        return *result;
    }

    // Default-value operator (pipe)
    template<typename T>
    T operator|(const T& fallback) const FL_NO_EXCEPT {
        default_value_visitor<T> visitor(fallback);
        data.visit(visitor);
        return visitor.result ? *visitor.result : fallback;
    }
    
    // Explicit method for default values (alternative to operator|)
    template<typename T>
    T as_or(const T& fallback) const FL_NO_EXCEPT {
        default_value_visitor<T> visitor(fallback);
        data.visit(visitor);
        return visitor.result ? *visitor.result : fallback;
    }

    // Contains methods for checking existence
    bool contains(size_t idx) const FL_NO_EXCEPT {
        // Handle regular json_array first
        if (data.is<json_array>()) {
            auto ptr = data.ptr<json_array>();
            return ptr && idx < ptr->size();
        }
        
        // Handle specialized array types
        if (data.is<fl::vector<i16>>()) {
            auto ptr = data.ptr<fl::vector<i16>>();
            return ptr && idx < ptr->size();
        }
        if (data.is<fl::vector<u8>>()) {
            auto ptr = data.ptr<fl::vector<u8>>();
            return ptr && idx < ptr->size();
        }
        if (data.is<fl::vector<float>>()) {
            auto ptr = data.ptr<fl::vector<float>>();
            return ptr && idx < ptr->size();
        }
        return false;
    }
    
    bool contains(const fl::string &key) const FL_NO_EXCEPT {
        if (!is_object()) return false;
        auto ptr = data.ptr<json_object>();
        return ptr && ptr->find(key) != ptr->end();
    }

    // Object iteration support (needed for screenmap conversion)
    fl::vector<fl::string> keys() const FL_NO_EXCEPT {
        fl::vector<fl::string> result;
        if (is_object()) {
            for (auto it = begin(); it != end(); ++it) {
                auto keyValue = *it;
                result.push_back(keyValue.first);
            }
        }
        return result;
    }
    
    // Backward compatibility method
    fl::vector<fl::string> get_object_keys() const FL_NO_EXCEPT { return keys(); }

    // Size methods
    size_t size() const FL_NO_EXCEPT {
        // FastLED #3235 Tier 2E Phase 1: replace `SizeVisitor` +
        // `data.visit(visitor)` with direct `data.ptr<T>()` tag
        // checks. Same behavior, no per-(T × SizeVisitor) `visit_fn`
        // thunk instantiation.
        if (auto* arr = data.template ptr<json_array>()) return arr->size();
        if (auto* obj = data.template ptr<json_object>()) return obj->size();
        if (auto* v = data.template ptr<fl::vector<i16>>()) return v->size();
        if (auto* v = data.template ptr<fl::vector<u8>>()) return v->size();
        if (auto* v = data.template ptr<fl::vector<float>>()) return v->size();
        return 0;
    }

    // Serialization
    fl::string to_string() const FL_NO_EXCEPT;
    
    // Visitor-based serialization helper
    template <typename Sink> friend struct SerializerVisitor;

    // Custom two-phase JSON parser (PRODUCTION READY)
    // Features:
    //   - Two-phase: validation (zero alloc) + building
    //   - Array lookahead: Direct parsing to typed vectors (uint8, int16, float)
    //   - Zero-copy tokenization with fl::span<const char>
    //   - ~608 bytes stack overhead, recursion depth limit 32
    //   - Identical behavior to parse() (validated with A/B tests)
    static fl::shared_ptr<json_value> parse2(const fl::string &txt) FL_NO_EXCEPT;
    static fl::shared_ptr<json_value> parse2(fl::string_view txt) FL_NO_EXCEPT;  // Zero-copy version
    static bool parse2_validate_only(const fl::string &txt) FL_NO_EXCEPT;  // Phase 1 validation only (for testing)
    static bool parse2_validate_only(fl::string_view txt) FL_NO_EXCEPT;  // Zero-copy version (no allocation)

    // Iterator support for objects
    class iterator {
    private:
        json_object::iterator mIter;

    public:
        using iterator_category = fl::forward_iterator_tag;

        iterator() = default;
        iterator(json_object::iterator iter) FL_NO_EXCEPT : mIter(iter) {}
        
        // Getter for const iterator conversion
        json_object::iterator get_iter() const FL_NO_EXCEPT { return mIter; }
        
        iterator& operator++() FL_NO_EXCEPT {
            ++mIter;
            return *this;
        }
        
        iterator operator++(int) FL_NO_EXCEPT {
            iterator tmp(*this);
            ++(*this);
            return tmp;
        }
        
        bool operator!=(const iterator& other) const FL_NO_EXCEPT {
            return mIter != other.mIter;
        }
        
        bool operator==(const iterator& other) const FL_NO_EXCEPT {
            return mIter == other.mIter;
        }
        
        struct KeyValue {
            fl::string first;
            json_value& second;
            
            KeyValue(const fl::string& key, const fl::shared_ptr<json_value>& value_ptr) FL_NO_EXCEPT
                : first(key), second(value_ptr ? *value_ptr : get_null_json_value()) {}
        };
        
        KeyValue operator*() const FL_NO_EXCEPT {
            return KeyValue(mIter->first, mIter->second);
        }
        
        // Remove operator-> to avoid static variable issues
    };
    
    // Iterator for JSON objects (const version)
    class const_iterator {
    private:
        json_object::const_iterator mIter;
        
    public:
        using iterator_category = fl::forward_iterator_tag;

        const_iterator() = default;
        const_iterator(json_object::const_iterator iter) FL_NO_EXCEPT : mIter(iter) {}
        
        // Factory method for conversion from iterator
        static const_iterator from_object_iterator(const iterator& other) FL_NO_EXCEPT {
            json_object::const_iterator const_iter(other.get_iter());
            return const_iterator(const_iter);
        }
        
        // Factory method for conversion from Object::iterator
        static const_iterator from_iterator(json_object::const_iterator iter) FL_NO_EXCEPT {
            return const_iterator(iter);
        }
        
        const_iterator& operator++() FL_NO_EXCEPT {
            ++mIter;
            return *this;
        }
        
        const_iterator operator++(int) FL_NO_EXCEPT {
            const_iterator tmp(*this);
            ++(*this);
            return tmp;
        }
        
        bool operator!=(const const_iterator& other) const FL_NO_EXCEPT {
            return mIter != other.mIter;
        }
        
        bool operator==(const const_iterator& other) const FL_NO_EXCEPT {
            return mIter == other.mIter;
        }
        
        struct KeyValue {
            fl::string first;
            const json_value& second;
            
            KeyValue(const fl::string& key, const fl::shared_ptr<json_value>& value_ptr) FL_NO_EXCEPT
                : first(key), second(value_ptr ? *value_ptr : get_null_json_value()) {}
        };
        
        KeyValue operator*() const FL_NO_EXCEPT {
            return KeyValue(mIter->first, mIter->second);
        }
        
        // Remove operator-> to avoid static variable issues
    };
};

// Function to get a reference to a static null json_value
json_value& get_null_json_value() FL_NO_EXCEPT;

// Visitor to extract a numeric value from a single json_value element
template<typename T>
struct NumericExtractVisitor {
    T result = T(0);

    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT { (*this)(value); }

    void operator()(const i64& v) FL_NO_EXCEPT { result = static_cast<T>(v); }
    void operator()(const float& v) FL_NO_EXCEPT { result = static_cast<T>(v); }
    void operator()(const bool& v) FL_NO_EXCEPT { result = static_cast<T>(v ? 1 : 0); }
    // Non-numeric types → zero
    void operator()(const fl::nullptr_t&) FL_NO_EXCEPT {}
    void operator()(const fl::string&) FL_NO_EXCEPT {}
    void operator()(const json_array&) FL_NO_EXCEPT {}
    void operator()(const json_object&) FL_NO_EXCEPT {}
    void operator()(const fl::vector<u8>&) FL_NO_EXCEPT {}
    void operator()(const fl::vector<i16>&) FL_NO_EXCEPT {}
    void operator()(const fl::vector<float>&) FL_NO_EXCEPT {}
};

// Visitor to copy array elements into a span<T> with type conversion
template<typename T>
struct CopyToVisitor {
    fl::span<T> dst;
    size_t result;

    explicit CopyToVisitor(fl::span<T> d) FL_NO_EXCEPT : dst(d), result(0) {}

    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT { (*this)(value); }

    // Packed vectors: element-wise static_cast
    void operator()(const fl::vector<u8>& v) FL_NO_EXCEPT { copy_vec(v); }
    void operator()(const fl::vector<i16>& v) FL_NO_EXCEPT { copy_vec(v); }
    void operator()(const fl::vector<float>& v) FL_NO_EXCEPT { copy_vec(v); }

    // Generic json_array: visitor-based per-element extraction
    void operator()(const json_array& arr) FL_NO_EXCEPT {
        size_t n = (arr.size() < dst.size()) ? arr.size() : dst.size();
        for (size_t i = 0; i < n; ++i) {
            const auto& elem = arr[i];
            if (!elem) { dst[i] = T(0); continue; }
            NumericExtractVisitor<T> nv;
            elem->data.visit(nv);
            dst[i] = nv.result;
        }
        result = n;
    }

    // Non-array types: nothing to copy
    void operator()(const fl::nullptr_t&) FL_NO_EXCEPT {}
    void operator()(const bool&) FL_NO_EXCEPT {}
    void operator()(const i64&) FL_NO_EXCEPT {}
    void operator()(const float&) FL_NO_EXCEPT {}
    void operator()(const fl::string&) FL_NO_EXCEPT {}
    void operator()(const json_object&) FL_NO_EXCEPT {}

private:
    template<typename ElemT>
    void copy_vec(const fl::vector<ElemT>& vec) FL_NO_EXCEPT {
        size_t n = (vec.size() < dst.size()) ? vec.size() : dst.size();
        for (size_t i = 0; i < n; ++i) {
            dst[i] = static_cast<T>(vec[i]);
        }
        result = n;
    }
};

// Visitor to stream array elements into an output iterator with type conversion.
// Works with fl::back_inserter(container) to append to any container.
template<typename T, typename OutputIt>
struct CopyToOutputIteratorVisitor {
    OutputIt out;
    size_t result;

    explicit CopyToOutputIteratorVisitor(OutputIt o) FL_NO_EXCEPT : out(o), result(0) {}

    template<typename U>
    void accept(const U& value) FL_NO_EXCEPT { (*this)(value); }

    // Packed vectors: element-wise static_cast
    void operator()(const fl::vector<u8>& v) FL_NO_EXCEPT { write_vec(v); }
    void operator()(const fl::vector<i16>& v) FL_NO_EXCEPT { write_vec(v); }
    void operator()(const fl::vector<float>& v) FL_NO_EXCEPT { write_vec(v); }

    // Generic json_array: visitor-based per-element extraction
    void operator()(const json_array& arr) FL_NO_EXCEPT {
        for (size_t i = 0; i < arr.size(); ++i) {
            const auto& elem = arr[i];
            if (!elem) { *out = T(0); ++out; ++result; continue; }
            NumericExtractVisitor<T> nv;
            elem->data.visit(nv);
            *out = nv.result;
            ++out;
            ++result;
        }
    }

    // Non-array types: nothing to write
    void operator()(const fl::nullptr_t&) FL_NO_EXCEPT {}
    void operator()(const bool&) FL_NO_EXCEPT {}
    void operator()(const i64&) FL_NO_EXCEPT {}
    void operator()(const float&) FL_NO_EXCEPT {}
    void operator()(const fl::string&) FL_NO_EXCEPT {}
    void operator()(const json_object&) FL_NO_EXCEPT {}

private:
    template<typename ElemT>
    void write_vec(const fl::vector<ElemT>& vec) FL_NO_EXCEPT {
        for (size_t i = 0; i < vec.size(); ++i) {
            *out = static_cast<T>(vec[i]);
            ++out;
        }
        result = vec.size();
    }
};

// Main json class that provides a more fluid and user-friendly interface

} // namespace fl
