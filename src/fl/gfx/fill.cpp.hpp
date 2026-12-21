

#include "fl/stl/stdint.h"

#include "fl/gfx/fill.h"
#include "fl/stl/noexcept.h"

namespace fl {

void fill_solid(CRGB *targetArray, int numToFill,
                const CRGB &color) FL_NO_EXCEPT {
    for (int i = 0; i < numToFill; ++i) {
        targetArray[i] = color;
    }
}

void fill_solid(CHSV *targetArray, int numToFill,
                const CHSV &color) FL_NO_EXCEPT {
    for (int i = 0; i < numToFill; ++i) {
        targetArray[i] = color;
    }
}

// void fill_solid( CRGB* targetArray, int numToFill,
// 				 const CHSV& hsvColor)
// {
// 	fill_solid<CRGB>( targetArray, numToFill, (CRGB) hsvColor);
// }

void fill_rainbow(CRGB *targetArray, int numToFill, u8 initialhue,
                  u8 deltahue) FL_NO_EXCEPT {
    CHSV hsv;
    hsv.hue = initialhue;
    hsv.val = 255;
    hsv.sat = 240;
    for (int i = 0; i < numToFill; ++i) {
        targetArray[i] = hsv;
        hsv.hue += deltahue;
    }
}

void fill_rainbow(CHSV *targetArray, int numToFill, u8 initialhue,
                  u8 deltahue) FL_NO_EXCEPT {
    CHSV hsv;
    hsv.hue = initialhue;
    hsv.val = 255;
    hsv.sat = 240;
    for (int i = 0; i < numToFill; ++i) {
        targetArray[i] = hsv;
        hsv.hue += deltahue;
    }
}

template <typename Pixel>
static void fill_rainbow_circular_impl(Pixel *targetArray, int numToFill,
                                       u8 initialhue, bool reversed) FL_NO_EXCEPT {
    if (numToFill <= 0)
        return;

    CHSV hsv(initialhue, 240, 255);
    u16 hueOffset = 0;
    const u32 count = static_cast<u32>(numToFill);
    if (count >= 65536u) {
        // floor(i * 65536 / count) advances by at most one tick per LED.
        // Carry the remainder instead of dividing at each pixel.
        u32 remainder = 0;
        for (int i = 0; i < numToFill; ++i) {
            targetArray[i] = hsv;
            remainder += 65536u;
            if (remainder >= count) {
                remainder -= count;
                hueOffset += reversed ? -1 : 1;
                hsv.hue = initialhue + (hueOffset >> 8);
            }
        }
        return;
    }

    // Preserve the original 8.8 fixed-point rounding for shorter strips.
    const u16 hueChange = 65535u / static_cast<u16>(numToFill);
    for (int i = 0; i < numToFill; ++i) {
        targetArray[i] = hsv;
        hueOffset += reversed ? -hueChange : hueChange;
        hsv.hue = initialhue + (hueOffset >> 8);
    }
}

void fill_rainbow_circular(CRGB *targetArray, int numToFill,
                           u8 initialhue, bool reversed) FL_NO_EXCEPT {
    fill_rainbow_circular_impl(targetArray, numToFill, initialhue, reversed);
}

void fill_rainbow_circular(CHSV *targetArray, int numToFill,
                           u8 initialhue, bool reversed) FL_NO_EXCEPT {
    fill_rainbow_circular_impl(targetArray, numToFill, initialhue, reversed);
}

void fill_gradient_RGB(CRGB *leds, u16 startpos, CRGB startcolor,
                       u16 endpos, CRGB endcolor) FL_NO_EXCEPT {
    // if the points are in the wrong order, straighten them
    if (endpos < startpos) {
        u16 t = endpos;
        CRGB tc = endcolor;
        endcolor = startcolor;
        endpos = startpos;
        startpos = t;
        startcolor = tc;
    }

    saccum87 rdistance87;
    saccum87 gdistance87;
    saccum87 bdistance87;

    // Each difference is in [-255, 255], so scaling fits signed Q8.7.
    rdistance87 = (endcolor.r - startcolor.r) * 128;
    gdistance87 = (endcolor.g - startcolor.g) * 128;
    bdistance87 = (endcolor.b - startcolor.b) * 128;

    u16 pixeldistance = endpos - startpos;
    // Q8.7 distances have magnitude <= 32640. Any larger divisor gives
    // the same zero step, so keep signed division 16-bit on AVR.
    const i16 divisor = pixeldistance > 32767 ? 32767 :
                        (pixeldistance ? static_cast<i16>(pixeldistance) : 1);

    // Divide signed, then double modulo 65536 to avoid signed overflow on AVR.
    u16 rdelta87 = static_cast<u16>(rdistance87 / divisor);
    u16 gdelta87 = static_cast<u16>(gdistance87 / divisor);
    u16 bdelta87 = static_cast<u16>(bdistance87 / divisor);

    rdelta87 *= 2;
    gdelta87 *= 2;
    bdelta87 *= 2;

    accum88 r88 = startcolor.r << 8;
    accum88 g88 = startcolor.g << 8;
    accum88 b88 = startcolor.b << 8;
    for (u16 i = startpos;; ++i) {
        leds[i] = CRGB(r88 >> 8, g88 >> 8, b88 >> 8);
        if (i == endpos)
            break; // Stop before incrementing the maximum u16 index.
        r88 += rdelta87;
        g88 += gdelta87;
        b88 += bdelta87;
    }
}

void fill_gradient_RGB(CRGB *leds, u16 numLeds, const CRGB &c1,
                       const CRGB &c2) FL_NO_EXCEPT {
    if (numLeds == 0)
        return;
    u16 last = numLeds - 1;
    fill_gradient_RGB(leds, 0, c1, last, c2);
}

void fill_gradient_RGB(CRGB *leds, u16 numLeds, const CRGB &c1,
                       const CRGB &c2, const CRGB &c3) FL_NO_EXCEPT {
    if (numLeds == 0)
        return;
    u16 half = numLeds / 2;
    u16 last = numLeds - 1;
    fill_gradient_RGB(leds, 0, c1, half, c2);
    fill_gradient_RGB(leds, half, c2, last, c3);
}

void fill_gradient_RGB(CRGB *leds, u16 numLeds, const CRGB &c1,
                       const CRGB &c2, const CRGB &c3, const CRGB &c4) FL_NO_EXCEPT {
    if (numLeds == 0)
        return;
    u16 onethird = numLeds / 3;
    // floor(2*n/3) without doubling n or widening the division on AVR.
    u16 twothirds = onethird * 2 + (numLeds % 3 == 2);
    u16 last = numLeds - 1;
    fill_gradient_RGB(leds, 0, c1, onethird, c2);
    fill_gradient_RGB(leds, onethird, c2, twothirds, c3);
    fill_gradient_RGB(leds, twothirds, c3, last, c4);
}

} // namespace fl
