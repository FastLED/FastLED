// Arduino.h emulation for the WebAssembly platform.
// This allows us to compile sketches as is for the WebAssembly platform.
// ok no namespace fl

#pragma once

// IWYU pragma: private

// Standard Arduino define - indicates Arduino environment and version
// Using a modern Arduino IDE version number (1.8.19 = 10819)
#ifndef ARDUINO
#define ARDUINO 1
#endif

// Real Arduino cores include the C library from Arduino.h, and sketches call
// memset/memcpy/malloc/free without including anything else. This shim
// mirrors that so unmodified sketches build on host and WASM (FastLED#4827).
// These are the only stdlib headers here (allowlisted in the C++ linter).
// IWYU pragma: begin_keep
#include <stdlib.h>
#include <string.h>
// IWYU pragma: end_keep

// Everything else: FastLED headers only
#include "fl/stl/string.h"
#include "fl/stl/stddef.h"
#include "fl/stl/stdint.h"
#include "fl/stl/ostream.h"
#include "fl/stl/stdio.h"
#include "fl/stl/type_traits.h"
#include "fl/stl/singleton.h"
#include "platforms/stub/time_stub.h"
#include "fl/math/math.h"
#include "fl/stl/noexcept.h"

// Math functions from fl:: namespace
// On stub platform, min/max/abs/radians/degrees are provided by
// FastLED.h (from fl/math/math.h) which undefs Arduino macros and brings fl:: functions
// into global namespace via using declarations.
// Note: fl::map refers to the map container (red-black tree), not the Arduino map function
// Note: fl/math/math.h is NOT included here - it's included by FastLED.h after macro undefs
// Note: fl/map_range.h provides fl::map_range() which the global map() function delegates to

#ifndef FASTLED_NO_ARDUINO_STUBS
// Arduino stub functions - excluded when FASTLED_NO_ARDUINO_STUBS is defined

// Arduino map() function - defined in global namespace (NOT in fl::)
// fl::map refers to the map container
// This delegates to fl::map_range() for consistent behavior and overflow protection
long map(long x, long in_min, long in_max, long out_min, long out_max) FL_NO_EXCEPT;

long random(long min, long max) FL_NO_EXCEPT;
long random(long max) FL_NO_EXCEPT;
int analogRead(int) FL_NO_EXCEPT;
void init() FL_NO_EXCEPT;  // Arduino hardware initialization (stub: does nothing)

// Test helper functions for analog value injection (stub platform only)
bool setAnalogValue(int pin, int value) FL_NO_EXCEPT;  // Set analog value for specific pin; false if out of memory
int getAnalogValue(int pin) FL_NO_EXCEPT;              // Get current analog value for pin
void clearAnalogValues() FL_NO_EXCEPT;                 // Reset all analog values to default (random)
#endif // FASTLED_NO_ARDUINO_STUBS



#ifndef FASTLED_NO_ARDUINO_STUBS
// Analog pin definitions - excluded when FASTLED_NO_ARDUINO_STUBS is defined
#ifndef A0
#define A0 0
#endif

#ifndef A1
#define A1 1
#endif

#ifndef A2
#define A2 2
#endif

#ifndef A3
#define A3 3
#endif

#ifndef A4
#define A4 4
#endif

#ifndef A5
#define A5 5
#endif

#ifndef A6
#define A6 6
#endif

#ifndef A7
#define A7 7
#endif

#ifndef A8
#define A8 8
#endif

#ifndef A9
#define A9 9
#endif

#ifndef A10
#define A10 10
#endif

#ifndef A11
#define A11 11
#endif
#endif // FASTLED_NO_ARDUINO_STUBS



#ifndef FASTLED_NO_ARDUINO_STUBS
// Serial emulation and digital I/O - excluded when FASTLED_NO_ARDUINO_STUBS is defined
struct SerialEmulation {
    void begin(int) FL_NO_EXCEPT;

    // Single-argument print/println
    template <typename T> void print(T val) FL_NO_EXCEPT {
        fl::cout << val;
    }
    template <typename T> void println(T val) FL_NO_EXCEPT {
        fl::cout << val << fl::endl;
    }

    // Two-argument floating point: print(float/double, digits)
    template <typename T>
    typename fl::enable_if<fl::is_floating_point<T>::value>::type
    print(T val, int digits) FL_NO_EXCEPT {
        digits = digits < 0 ? 0 : (digits > 9 ? 9 : digits);
        double d = static_cast<double>(val);
        switch(digits) {
            case 0: fl::printf("%.0f", d); break;
            case 1: fl::printf("%.1f", d); break;
            case 2: fl::printf("%.2f", d); break;
            case 3: fl::printf("%.3f", d); break;
            case 4: fl::printf("%.4f", d); break;
            case 5: fl::printf("%.5f", d); break;
            case 6: fl::printf("%.6f", d); break;
            case 7: fl::printf("%.7f", d); break;
            case 8: fl::printf("%.8f", d); break;
            case 9: fl::printf("%.9f", d); break;
        }
    }

    template <typename T>
    typename fl::enable_if<fl::is_floating_point<T>::value>::type
    println(T val, int digits) FL_NO_EXCEPT {
        print(val, digits);
        fl::printf("\n");
    }

    // Two-argument integer: print(integer, base)
    // Covers all signed/unsigned integer types including char/u8
    // (char/u8 are printed as numeric values, not characters)
    template <typename T>
    typename fl::enable_if<fl::is_integral<T>::value &&
                           !fl::is_same<typename fl::remove_cv<T>::type, bool>::value>::type
    print(T val, int base) FL_NO_EXCEPT {
        if (fl::is_signed<T>::value) {
            long long v = static_cast<long long>(val);
            if (base == 16) fl::printf("%llx", v);
            else if (base == 8) fl::printf("%llo", v);
            else if (base == 2) {
                int bits = static_cast<int>(sizeof(T) * 8);
                for (int i = bits - 1; i >= 0; i--)
                    fl::printf("%d", (int)((v >> i) & 1));
            }
            else fl::printf("%lld", v);
        } else {
            unsigned long long v = static_cast<unsigned long long>(val);
            if (base == 16) fl::printf("%llx", v);
            else if (base == 8) fl::printf("%llo", v);
            else if (base == 2) {
                int bits = static_cast<int>(sizeof(T) * 8);
                for (int i = bits - 1; i >= 0; i--)
                    fl::printf("%d", (int)((v >> i) & 1));
            }
            else fl::printf("%llu", v);
        }
    }

    template <typename T>
    typename fl::enable_if<fl::is_integral<T>::value &&
                           !fl::is_same<typename fl::remove_cv<T>::type, bool>::value>::type
    println(T val, int base) FL_NO_EXCEPT {
        print(val, base);
        fl::printf("\n");
    }

    void println() FL_NO_EXCEPT;

    // Printf-style formatted output (variadic template implementation)
    template<typename... Args>
    void printf(const char* format, Args... args) FL_NO_EXCEPT {  // ok snprintf — method routes through fl::printf
        fl::printf(format, args...);
    }

    int available() FL_NO_EXCEPT;
    int read() FL_NO_EXCEPT;
    fl::string readStringUntil(char terminator) FL_NO_EXCEPT;
    void write(fl::u8) FL_NO_EXCEPT;
    void write(const char *s) FL_NO_EXCEPT;
    void write(const fl::u8 *s, size_t n) FL_NO_EXCEPT;
    void write(const char *s, size_t n) FL_NO_EXCEPT;
    void flush() FL_NO_EXCEPT;
    void end() FL_NO_EXCEPT;
    fl::u8 peek() FL_NO_EXCEPT;

    // Support for Serial boolean checks (always returns true for stub platform)
    explicit operator bool() const FL_NO_EXCEPT { return true; }
    bool operator!() const FL_NO_EXCEPT { return false; }
};

#define LED_BUILTIN 13
#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2

// Bit manipulation macros
#define bit(b) (1UL << (b))
#define bitRead(value, bit) (((value) >> (bit)) & 0x01)
#define bitSet(value, bit) ((value) |= (1UL << (bit)))
#define bitClear(value, bit) ((value) &= ~(1UL << (bit)))
#define bitWrite(value, bit, bitvalue) ((bitvalue) ? bitSet(value, bit) : bitClear(value, bit))
#define lowByte(w) ((fl::u8) ((w) & 0xff))
#define highByte(w) ((fl::u8) ((w) >> 8))

// Arduino math macro
#define constrain(amt,low,high) ((amt)<(low)?(low):((amt)>(high)?(high):(amt)))

void digitalWrite(int, int) FL_NO_EXCEPT;
void analogWrite(int, int) FL_NO_EXCEPT;
void analogReference(int) FL_NO_EXCEPT;
int digitalRead(int) FL_NO_EXCEPT;
void pinMode(int, int) FL_NO_EXCEPT;
#endif // FASTLED_NO_ARDUINO_STUBS



// avr flash memory macro is disabled.
#ifdef F
#undef F
#endif

#define F(x) x

// Found in the wild for scintillating example
#ifdef FL_PGM_READ_PTR_NEAR
#undef FL_PGM_READ_PTR_NEAR
#endif

#define FL_PGM_READ_PTR_NEAR(addr) (*(addr))
typedef unsigned char byte;
typedef bool boolean;
typedef unsigned int word;

// Arduino String class compatibility - use fl::string as String
typedef fl::string String;

#ifndef FASTLED_NO_ARDUINO_STUBS
// Define Serial instances for stub compilation
extern SerialEmulation Serial;
extern SerialEmulation Serial1;
extern SerialEmulation Serial2;
extern SerialEmulation Serial3;

typedef SerialEmulation HardwareSerial;
typedef SerialEmulation SoftwareSerial;
#endif // FASTLED_NO_ARDUINO_STUBS
