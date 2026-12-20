// ATtiny regression for #5598. From the repository root, compile with:
// avr-g++ -std=gnu++11 -Os -mmcu=attiny85 -DF_CPU=8000000UL -Isrc -c tools/scale16by8_attiny.cpp -o /dev/null
// Repeat with -DFORCE_OFF. Host int promotion hides the 16-bit product wrap.
#include "fastled_config.h"
#ifdef FORCE_OFF
#undef FASTLED_SCALE8_FIXED
#define FASTLED_SCALE8_FIXED 0
#endif
#include "platforms/scale8.h"

#ifndef FL_IS_AVR_ATTINY
#error Expected the ATtiny backend
#endif

// scale16by8 is not constexpr. GCC must fold these calls at -Os and
// eliminate the error branch when the result matches the wide oracle.
extern void wrong_scale16by8() __attribute__((error("incorrect ATtiny scale16by8")));

void check_scale16by8() {
    using namespace fl;
    if (scale16by8(32768, 2) != 32768UL * (2 + FASTLED_SCALE8_FIXED) / 256 ||
        scale16by8(65535, 255) != 65535UL * (255 + FASTLED_SCALE8_FIXED) / 256) {
        wrong_scale16by8();
    }
}
