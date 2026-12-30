// Arduino-compatible Serial API implementation

#pragma once

#include "fl/system/serial.h"
#include "fastled_progmem.h"
#include "fl/stl/cstdio.h"
#include "fl/stl/charconv.h"
#include "fl/stl/cstring.h"
#include "fl/stl/limits.h"
#include "fl/stl/stdio.h"
#include "fl/stl/string.h"
#include "fl/stl/chrono.h"
#include "fl/stl/noexcept.h"

namespace fl {

// ============================================================================
// SerialPort Implementation
// ============================================================================

void SerialPort::end() FL_NO_EXCEPT {
    // Most platforms don't need explicit end() call
    // Serial is always available for debugging
}

int SerialPort::available() FL_NO_EXCEPT {
    return fl::available();
}

int SerialPort::read() FL_NO_EXCEPT {
    return fl::read();
}

int SerialPort::peek() FL_NO_EXCEPT {
    return fl::peek();
}

size_t SerialPort::write(u8 byte) FL_NO_EXCEPT {
    char str[2] = {static_cast<char>(byte), '\0'};
    fl::print(str);
    return 1;
}

size_t SerialPort::write(const u8* buffer, size_t size) FL_NO_EXCEPT {
    return fl::write_bytes(buffer, size);
}

size_t SerialPort::print(const char* str) FL_NO_EXCEPT {
    if (!str) {
        return 0;
    }

    fl::print(str);
    return fl::strlen(str);
}

size_t SerialPort::printf(const char* format) FL_NO_EXCEPT {  // ok snprintf - streams via print_no_args()
    if (!format) {
        return 0;
    }
    return printf_detail::print_no_args(format, kPrintfMaxLen);
}

size_t SerialPort::printFormatted(const sstream& stream) FL_NO_EXCEPT {
    // Same output as the former 256-byte snprintf() buffer: the text up to
    // the first NUL, clipped to kPrintfMaxLen characters.
    const char* text = stream.c_str();
    if (fl::strlen(text) <= kPrintfMaxLen) {
        return print(text);
    }
    fl::string clipped(text, kPrintfMaxLen);
    return print(clipped.c_str());
}

size_t SerialPort::print(int value) FL_NO_EXCEPT {
    char buffer[12];  // Enough for "-2147483648" + null
    fl::itoa(value, buffer, 10);  // Base 10
    return print(buffer);
}

size_t SerialPort::print(long value) FL_NO_EXCEPT {
    char buffer[21];  // Enough for 64-bit values
    fl::itoa64(value, buffer, 10);  // Base 10
    return print(buffer);
}

// Template implementation for unsigned multi-byte integers
// Handles both u32 and unsigned long, avoiding duplicate overloads on platforms where they're the same type
template<typename T>
inline typename fl::enable_if<fl::is_multi_byte_integer<T>::value &&
                          !fl::is_signed<T>::value,
                          size_t>::type
SerialPort::print(T value) FL_NO_EXCEPT {
    char buffer[21];  // Enough for 64-bit values

    // Use utoa64 for all types - it handles both 32-bit and 64-bit values
    // This avoids needing C++17 constexpr if
    fl::utoa64(static_cast<fl::u64>(value), buffer, 10);

    return print(buffer);
}

size_t SerialPort::println(const char* str) FL_NO_EXCEPT {
    if (!str) {
        return println();
    }

    fl::println(str);
    return fl::strlen(str) + 1;  // +1 for newline
}

size_t SerialPort::println() FL_NO_EXCEPT {
    fl::println("");
    return 1;  // Just the newline
}

size_t SerialPort::println(int value) FL_NO_EXCEPT {
    char buffer[12];
    fl::itoa(value, buffer, 10);
    return println(buffer);
}

size_t SerialPort::println(long value) FL_NO_EXCEPT {
    char buffer[21];
    fl::itoa64(value, buffer, 10);
    return println(buffer);
}

// Template implementation for unsigned multi-byte integers
// Handles both u32 and unsigned long, avoiding duplicate overloads on platforms where they're the same type
template<typename T>
inline typename fl::enable_if<fl::is_multi_byte_integer<T>::value &&
                          !fl::is_signed<T>::value,
                          size_t>::type
SerialPort::println(T value) FL_NO_EXCEPT {
    char buffer[21];  // Enough for 64-bit values

    // Use utoa64 for all types - it handles both 32-bit and 64-bit values
    // This avoids needing C++17 constexpr if
    fl::utoa64(static_cast<fl::u64>(value), buffer, 10);

    return println(buffer);
}

// Note: printf() is now implemented as an inline template in serial.h

bool SerialPort::flush(u32 timeoutMs) FL_NO_EXCEPT {
    return fl::flush(timeoutMs);
}

SerialPort::operator bool() const FL_NO_EXCEPT {
    return fl::serial_ready();
}

void SerialPort::setTimeout(u32 timeoutMs) FL_NO_EXCEPT {
    mTimeoutMs = timeoutMs;
}

fl::string SerialPort::readString() FL_NO_EXCEPT {
    fl::string result;
    u32 startTime = fl::millis();

    while (fl::millis() - startTime < mTimeoutMs) {
        if (available() > 0) {
            int c = read();
            if (c != -1) {
                result += static_cast<char>(c);
                startTime = fl::millis();  // Reset timeout on successful read
            }
        }
    }

    return result;
}

fl::string SerialPort::readStringUntil(char delimiter) FL_NO_EXCEPT {
    fl::string result;
    u32 startTime = fl::millis();

    while (fl::millis() - startTime < mTimeoutMs) {
        if (available() > 0) {
            int c = read();
            if (c == -1) {
                continue;  // No data
            }
            if (c == delimiter) {
                break;  // Found delimiter, stop reading
            }
            result += static_cast<char>(c);
            startTime = fl::millis();  // Reset timeout on successful read
        }
    }

    return result;
}

size_t SerialPort::readBytes(u8* buffer, size_t length) FL_NO_EXCEPT {
    if (!buffer || length == 0) {
        return 0;
    }

    size_t count = 0;
    u32 startTime = fl::millis();

    while (count < length && (fl::millis() - startTime < mTimeoutMs)) {
        if (available() > 0) {
            int c = read();
            if (c != -1) {
                buffer[count++] = static_cast<u8>(c);
                startTime = fl::millis();  // Reset timeout on successful read
            }
        }
    }

    return count;
}

size_t SerialPort::readBytesUntil(char delimiter, u8* buffer, size_t length) FL_NO_EXCEPT {
    if (!buffer || length == 0) {
        return 0;
    }

    size_t count = 0;
    u32 startTime = fl::millis();

    while (count < length && (fl::millis() - startTime < mTimeoutMs)) {
        if (available() > 0) {
            int c = read();
            if (c == -1) {
                continue;  // No data
            }
            if (c == delimiter) {
                break;  // Found delimiter, stop reading
            }
            buffer[count++] = static_cast<u8>(c);
            startTime = fl::millis();  // Reset timeout on successful read
        }
    }

    return count;
}

long SerialPort::parseInt() FL_NO_EXCEPT {
    bool negative = false;
    unsigned long value = 0;
    bool foundDigit = false;
    const unsigned long maxPos = static_cast<unsigned long>((fl::numeric_limits<long>::max)());
    const unsigned long maxNeg = 0UL - static_cast<unsigned long>((fl::numeric_limits<long>::min)());
    u32 startTime = fl::millis();

    // Skip non-numeric characters
    while (fl::millis() - startTime < mTimeoutMs) {
        if (available() > 0) {
            int c = peek();
            if (c == -1) {
                continue;
            }

            // Check for sign
            if (c == '-') {
                negative = true;
                read();  // Consume the sign
                break;
            } else if (c == '+') {
                read();  // Consume the sign
                break;
            } else if (c >= '0' && c <= '9') {
                break;  // Found a digit
            } else {
                read();  // Skip non-numeric character
                startTime = fl::millis();  // Reset timeout
            }
        }
    }

    // Parse digits using unsigned magnitude and clamp to [LONG_MIN, LONG_MAX]
    startTime = fl::millis();
    while (fl::millis() - startTime < mTimeoutMs) {
        if (available() > 0) {
            int c = peek();
            if (c == -1) {
                continue;
            }

            if (c >= '0' && c <= '9') {
                const unsigned long limit = negative ? maxNeg : maxPos;
                const unsigned long digit = static_cast<unsigned long>(c - '0');
                if (value > (limit - digit) / 10UL) {
                    value = limit;
                } else {
                    value = value * 10UL + digit;
                }
                read();  // Consume the digit
                foundDigit = true;
                startTime = fl::millis();  // Reset timeout
            } else {
                break;  // Non-digit, stop parsing
            }
        }
    }

    if (!foundDigit) {
        return 0;
    }
    if (negative) {
        if (value == maxNeg) {
            return (fl::numeric_limits<long>::min)();
        }
        return -static_cast<long>(value);
    }
    return static_cast<long>(value);
}

float SerialPort::parseFloat() FL_NO_EXCEPT {
    // Compare before rounding. Even a 64-bit double cannot distinguish
    // the largest binary32 integer from that integer plus one.
    static const char maxDigits[] FL_PROGMEM =
        "340282346638528859811704183484516925440";
    constexpr u8 maxPlaces = sizeof(maxDigits) - 1;
    const float maxFloat = (fl::numeric_limits<float>::max)();
    u8 intPlaces = 0;
    int order = 0;
    bool negative = false;
    double value = 0.0;
    unsigned long fracInt = 0;
    u8 fracPlaces = 0;
    bool fracAccum = true;
    bool foundDigit = false;
    bool inFraction = false;
    u32 startTime = fl::millis();

    // Skip non-numeric characters
    while (fl::millis() - startTime < mTimeoutMs) {
        if (available() > 0) {
            int c = peek();
            if (c == -1) {
                continue;
            }

            // Check for sign
            if (c == '-') {
                negative = true;
                read();  // Consume the sign
                break;
            } else if (c == '+') {
                read();  // Consume the sign
                break;
            } else if (c >= '0' && c <= '9') {
                break;  // Found a digit
            } else if (c == '.') {
                break;  // Found decimal point
            } else {
                read();  // Skip non-numeric character
                startTime = fl::millis();  // Reset timeout
            }
        }
    }

    // Parse digits (integer and fractional parts) without overflowing long
    startTime = fl::millis();
    while (fl::millis() - startTime < mTimeoutMs) {
        if (available() > 0) {
            int c = peek();
            if (c == -1) {
                continue;
            }

            if (c == '.' && !inFraction) {
                inFraction = true;
                read();  // Consume decimal point
                foundDigit = true;  // Decimal point counts as finding a number
                startTime = fl::millis();  // Reset timeout
            } else if (c >= '0' && c <= '9') {
                const unsigned long digit = static_cast<unsigned long>(c - '0');
                if (inFraction) {
                    if (intPlaces == maxPlaces && order == 0 && digit != 0) {
                        order = 1;
                    }
                    if (fracAccum) {
                        // Even a 20-digit numerator / 10^66 rounds to zero.
                        if (fracPlaces < 66 &&
                            fracInt <= ((fl::numeric_limits<unsigned long>::max)() - digit) / 10UL) {
                            fracInt = fracInt * 10UL + digit;
                            ++fracPlaces;
                        } else {
                            fracAccum = false;
                        }
                    }
                } else if (intPlaces != 0 || digit != 0) {
                    if (intPlaces < maxPlaces) {
                        if (order == 0) {
                            order = c - FL_PGM_READ_BYTE_NEAR(&maxDigits[intPlaces]);
                        }
                        ++intPlaces;
                        // On AVR, even the multiply can overflow before the
                        // decimal comparison decides between max and infinity.
                        if (intPlaces == maxPlaces &&
                            (order >= 0 || value >= maxFloat / 10.0)) {
                            value = maxFloat;
                        } else {
                            value = value * 10.0 + static_cast<double>(digit);
                        }
                    } else {
                        // Consume the remaining digits without growing the counter.
                        order = 1;
                    }
                }
                read();  // Consume the digit
                foundDigit = true;
                startTime = fl::millis();  // Reset timeout
            } else {
                break;  // Non-digit, stop parsing
            }
        }
    }

    if (!foundDigit) {
        return 0.0f;
    }

    if (intPlaces == maxPlaces && order > 0) {
        const float inf = (fl::numeric_limits<float>::infinity)();
        return negative ? -inf : inf;
    }
    if (fracInt > 0) {
        // Keep each divisor finite even on boards with binary32 double.
        double fraction = static_cast<double>(fracInt);
        if (fracPlaces > 30) {
            fraction /= 1e30;
            fracPlaces -= 30;
        }
        double divisor = 1.0;
        for (u8 i = 0; i < fracPlaces; ++i) {
            divisor *= 10.0;
        }
        value += fraction / divisor;
    }
    const float result = static_cast<float>(value);
    return negative ? -result : result;
}

// ============================================================================
// Global Serial object
// ============================================================================

// Note: FL_MAYBE_UNUSED on extern declaration (in header) is enough
// Don't use it on definition or linker won't export the symbol
// FL_LINT_ALLOW_GLOBAL(public API surface — `fl::fl_serial` is the FastLED-side serial-port global, referenced by name from user code and from the platform serial glue. Same source-compat rationale as `fl::cout` / `fl::cin`.)
SerialPort fl_serial;

} // namespace fl
