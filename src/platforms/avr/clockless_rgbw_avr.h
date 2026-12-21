#pragma once

// IWYU pragma: private

#include "controller.h"
#include "fl/chipsets/led_timing.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/type_traits.h"
#include "fl/system/fastpin.h"
#include "pixel_controller.h"
#include "platforms/avr/led_sysdefs_avr.h"

namespace fl {

#if defined(__AVR_ATmega2560__) && F_CPU == 16000000

// Exported by the Arduino AVR core's wiring.c, alongside timer0_millis.
extern "C" {
extern volatile unsigned long timer0_overflow_count;
}

/// SK6812 RGBW output with CRGB source storage and one pixel of scratch space.
template <u8 DATA_PIN, typename TIMING, EOrder RGB_ORDER, int XTRA0, bool FLIP>
class ClocklessRgbwAvr {
public:
    static const Rgbw *config(const CLEDController &controller) FL_NO_EXCEPT {
        if (!is_same<TIMING, TIMING_SK6812>::value || XTRA0 != 0 || FLIP) {
            return nullptr;
        }
        const Rgbw *rgbw = controller.rgbwConfig();
        return rgbw && rgbw->active() ? rgbw : nullptr;
    }

    // Conversion happens between pixels while the line is low. Built-in
    // integer modes fit inside the SK6812 reset interval; user callbacks must
    // also finish before that interval expires. No frame buffer is allocated.
    static FL_OPTIMIZE_FUNCTION void show(PixelController<RGB_ORDER> &pixels,
                                         const Rgbw &rgbw,
                                         u8 &timeAccum) FL_NO_EXCEPT {
        auto port = FastPin<DATA_PIN>::port();
        const u8 mask = FastPin<DATA_PIN>::mask();
        const u8 hi = *port | mask;
        const u8 lo = *port & ~mask;
        *port = lo;

        // Arduino's 16 MHz Timer0 timebase advances every 4 us. Sampling once
        // per pixel accounts for conversion time as well as the 32 wire bits,
        // even when interrupts stay disabled across multiple timer overflows.
        bool overflowPending = TIFR0 & (1 << TOV0);
        u8 previousTick = TCNT0;
        if (!overflowPending && (TIFR0 & (1 << TOV0))) {
            // An overflow between the flag and counter reads belongs to the
            // pending ISR, rather than to the interval measured below.
            overflowPending = true;
            previousTick = TCNT0;
        }
        const u8 firstTick = previousTick;
        u32 ticks = 0;
        while (pixels.has(1)) {
            u8 bytes[4];
            pixels.loadAndScaleRGBW(rgbw, &bytes[0], &bytes[1], &bytes[2], &bytes[3]);
            u8 next;
            // ST takes two cycles on both low and extended I/O ports. The
            // selection takes three cycles for either bit value. A complete
            // bit takes 5 + 5 + 10 = 20 cycles, with a 5- or 10-cycle high.
            // SK6812RGBW Rev. 01, section 10: T0H=0.3 us, T1H=0.6 us.
            asm __volatile__(
                ".irp byte, %[b0], %[b1], %[b2], %[b3]\n\t"
                ".irp bit, 7, 6, 5, 4, 3, 2, 1, 0\n\t"
                "mov %[next], %[lo]\n\t"
                "sbrc \\byte, \\bit\n\t"
                "mov %[next], %[hi]\n\t"
                "st %a[port], %[hi]\n\t"
                ".rept 3\n\tnop\n\t.endr\n\t"
                "st %a[port], %[next]\n\t"
                ".rept 3\n\tnop\n\t.endr\n\t"
                "st %a[port], %[lo]\n\t"
                ".rept 5\n\tnop\n\t.endr\n\t"
                ".endr\n\t.endr\n\t"
                : [next] "=&r" (next)
                : [port] "e" (port), [hi] "r" (hi), [lo] "r" (lo),
                  [b0] "r" (bytes[0]), [b1] "r" (bytes[1]),
                  [b2] "r" (bytes[2]), [b3] "r" (bytes[3])
                : "memory");
            pixels.advanceData();
            pixels.stepDithering();
            const u8 tick = TCNT0;
            ticks += static_cast<u8>(tick - previousTick);
            previousTick = tick;
        }
#if (!defined(NO_CLOCK_CORRECTION) || (NO_CLOCK_CORRECTION == 0))
        // Finish the correction away from a timer boundary. This wait is
        // after the final wire bit, and leaves at least 256 us for the bounded
        // counter update below. Include the wait in the sampled interval.
        u8 finalTick = TCNT0;
        while (finalTick >= 192) {
            finalTick = TCNT0;
        }
        ticks += static_cast<u8>(finalTick - previousTick);
        // A pending overflow is serviced after SREG is restored. Only the
        // overflows it could not represent need software compensation.
        u32 missedOverflows = (ticks + firstTick) >> 8;
        if (missedOverflows && !overflowPending) {
            --missedOverflows;
        }
        timer0_overflow_count += missedOverflows;
        // Keep micros() and millis() consistent. Each lost overflow is 1024 us;
        // carry fractional milliseconds through the existing AVR accumulator.
        const u32 millis256 = (missedOverflows * 262144UL) / 1000 + timeAccum;
        MS_COUNTER += millis256 >> 8;
        timeAccum = static_cast<u8>(millis256);
#else
        FL_UNUSED(firstTick);
        FL_UNUSED(overflowPending);
        FL_UNUSED(timeAccum);
#endif
    }
};

#else

// Other AVR chips and clocks retain their existing clockless implementation.
template <u8 DATA_PIN, typename TIMING, EOrder RGB_ORDER, int XTRA0, bool FLIP>
class ClocklessRgbwAvr {
public:
    static const Rgbw *config(const CLEDController &) FL_NO_EXCEPT { return nullptr; }
    static void show(PixelController<RGB_ORDER> &, const Rgbw &, u8 &) FL_NO_EXCEPT {}
};

#endif

} // namespace fl
