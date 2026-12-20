// ATtiny85 regression probe for #5607. Repeat with MODE=1 for the control.
// avr-g++ -mmcu=attiny85 -DF_CPU=8000000UL -DMODE=0 -Os -std=gnu++11 -Isrc -ftrapv -Wl,--wrap=__mulvhi3 tools/nscale8x3_attiny.cpp -o rgb.elf
// A signed multiply would require the deliberately undefined __wrap___mulvhi3.
// In simavr, break at done and check that errors is zero.
#include "fastled_config.h"
#ifndef MODE
#error "Choose MODE=0 or MODE=1"
#endif
#undef FASTLED_SCALE8_FIXED
#define FASTLED_SCALE8_FIXED MODE
#include "platforms/scale8.h"
#if SCALE8_C != 1
#error "Probe requires the C implementation"
#endif

using fl::u8;
volatile fl::u32 errors;
extern "C" __attribute__((noinline)) void done() {
    for (;;) asm volatile("nop");
}

static u8 reference(u8 x, u8 scale) {
    return x * (scale + MODE + 0UL) / 256;
}

// Keep the compiler from folding the comparison against the oracle.
static __attribute__((noinline, noclone)) void scale_rgb(u8 &r, u8 &g, u8 &b, u8 s) {
    fl::nscale8x3(r, g, b, s);
}

int main() {
    for (unsigned x = 0; x < 256; ++x) {
        for (unsigned s = 0; s < 256; ++s) {
            u8 r = x, g = 255 - x, b = u8(x + 127);
            scale_rgb(r, g, b, s);
            if (r != reference(x, s) || g != reference(255 - x, s) ||
                b != reference(u8(x + 127), s)) ++errors;
        }
    }
    done();
}
