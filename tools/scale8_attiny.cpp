// ATtiny85 simulator probe for #5597. Build without LTO, with MODE=0 and 1:
// avr-g++ -mmcu=attiny85 -DF_CPU=8000000UL -DMODE=1 -Os -std=gnu++11 -Isrc tools/scale8_attiny.cpp -o scale8.elf
// Break at done and inspect errors: equal, independent, reused scale, carry-in.
#include "fastled_config.h"
#ifndef MODE
#error "Choose MODE=0 or MODE=1"
#endif
#undef FASTLED_SCALE8_FIXED
#define FASTLED_SCALE8_FIXED MODE
#include "platforms/scale8.h"

using fl::u8;
#define PROBE extern "C" __attribute__((noinline, noclone))
PROBE u8 same(u8 x) { return fl::dim8_raw(x); }
PROBE u8 dual(u8 x, u8 s) { return fl::scale8(x, s); }
PROBE u8 reuse(u8 x, u8 s) { return fl::scale8(x, s) + s; }
PROBE u8 carry(u8 x, u8 s) {
    asm volatile("sec" ::: "cc");
    return fl::scale8(x, s);
}

volatile fl::u32 errors[4];
PROBE void done() {
    for (;;) asm volatile("nop");
}

int main() {
    for (unsigned x = 0; x < 256; ++x) {
        if (same(x) != x * (x + MODE + 0UL) / 256) ++errors[0];
        for (unsigned s = 0; s < 256; ++s) {
            const u8 ref = x * (s + MODE + 0UL) / 256;
            if (dual(x, s) != ref) ++errors[1];
            if (reuse(x, s) != u8(ref + s)) ++errors[2];
            if (carry(x, s) != ref) ++errors[3];
        }
    }
    done();
}
