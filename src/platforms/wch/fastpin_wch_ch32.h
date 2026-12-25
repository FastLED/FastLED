// IWYU pragma: private

// ok no namespace fl
#ifndef __INC_FASTPIN_WCH_CH32_H
#define __INC_FASTPIN_WCH_CH32_H

#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"
#include "fl/system/arduino.h"  // IWYU pragma: keep - PIN_Ax analog aliases
#include "fl/system/fastpin_base.h"
#include "platforms/wch/is_ch32.h"

#if defined(FL_IS_WCH_CH32V003)

namespace fl {

#ifndef FL_FASTPIN_HAS_NO_PINMAP

// One struct per GPIO port, all built on the vendor <ch32v00x.h> register map.
// CH32V003 bonds out ports A, C and D only, with at most 8 pins each, so every
// pin is configured through CFGLR and CFGHR is never needed.
#define _FL_WCH_DEFPORT(LETTER)                                                \
    struct WchPort##LETTER {                                                   \
        FASTLED_FORCE_INLINE static GPIO_TypeDef* gpio() FL_NO_EXCEPT {        \
            return GPIO##LETTER;                                               \
        }                                                                      \
        FASTLED_FORCE_INLINE static void enableClock() FL_NO_EXCEPT {          \
            RCC->APB2PCENR |= RCC_IOP##LETTER##EN;                             \
        }                                                                      \
    };
_FL_WCH_DEFPORT(A)
_FL_WCH_DEFPORT(C)
_FL_WCH_DEFPORT(D)
#undef _FL_WCH_DEFPORT

/// CH32V003 GPIO pin. Level changes are single stores to BSHR/BCR, so they are
/// atomic against interrupts. Direction changes and toggle() read first.
template <u8 PIN, typename PORT, u8 BIT> class _WCHPIN : public ValidPinBase {
  public:
    typedef volatile u32* port_ptr_t;
    typedef u32 port_t;

    // 50 MHz push-pull (CNF = 00, MODE = 11), as the core's pinMode(OUTPUT).
    static void setOutput() FL_NO_EXCEPT { configure(GPIO_CFGLR_MODE0); }
    // Floating input (CNF = 01, MODE = 00), as the core's pinMode(INPUT).
    static void setInput() FL_NO_EXCEPT { configure(GPIO_CFGLR_CNF0_0); }

    FASTLED_FORCE_INLINE static void hi() FL_NO_EXCEPT { PORT::gpio()->BSHR = mask(); }
    FASTLED_FORCE_INLINE static void lo() FL_NO_EXCEPT { PORT::gpio()->BCR = mask(); }
    FASTLED_FORCE_INLINE static void set(port_t val) FL_NO_EXCEPT { PORT::gpio()->OUTDR = val; }

    FASTLED_FORCE_INLINE static void strobe() FL_NO_EXCEPT {
        toggle();
        toggle();
    }
    // Low half of BSHR sets, high half resets: exactly one of the two is written.
    FASTLED_FORCE_INLINE static void toggle() FL_NO_EXCEPT {
        const u32 latch = PORT::gpio()->OUTDR;
        PORT::gpio()->BSHR = ((latch & mask()) << 16) | (~latch & mask());
    }

    FASTLED_FORCE_INLINE static void hi(port_ptr_t) FL_NO_EXCEPT { hi(); }
    FASTLED_FORCE_INLINE static void lo(port_ptr_t) FL_NO_EXCEPT { lo(); }
    FASTLED_FORCE_INLINE static void fastset(port_ptr_t port, port_t val) FL_NO_EXCEPT { *port = val; }

    FASTLED_FORCE_INLINE static port_t hival() FL_NO_EXCEPT { return PORT::gpio()->OUTDR | mask(); }
    FASTLED_FORCE_INLINE static port_t loval() FL_NO_EXCEPT { return PORT::gpio()->OUTDR & ~mask(); }
    FASTLED_FORCE_INLINE static port_ptr_t port() FL_NO_EXCEPT { return &PORT::gpio()->OUTDR; }
    FASTLED_FORCE_INLINE static port_ptr_t sport() FL_NO_EXCEPT { return &PORT::gpio()->BSHR; }
    FASTLED_FORCE_INLINE static port_ptr_t cport() FL_NO_EXCEPT { return &PORT::gpio()->BCR; }
    FASTLED_FORCE_INLINE static port_t mask() FL_NO_EXCEPT { return static_cast<port_t>(1) << BIT; }

    FASTLED_FORCE_INLINE static bool isset() FL_NO_EXCEPT {
        return (PORT::gpio()->INDR & mask()) != 0;
    }

  private:
    // `mode` is the 4-bit CNF:MODE field, given as the vendor's pin 0 bits.
    static void configure(u32 mode) FL_NO_EXCEPT {
        PORT::enableClock();
        const u32 field = GPIO_CFGLR_MODE0 | GPIO_CFGLR_CNF0;
        PORT::gpio()->CFGLR =
            (PORT::gpio()->CFGLR & ~(field << (BIT * 4))) | (mode << (BIT * 4));
    }
};

#define _FL_DEFPIN(PIN, LETTER, BIT)                                           \
    template <> class FastPin<PIN> : public _WCHPIN<PIN, WchPort##LETTER, BIT> {};

#else

// FASTLED_FORCE_SOFTWARE_PINS: same pin table, driven through fl::pinMode /
// fl::digitalWrite (pin_wch_ch32.hpp).
#define _FL_DEFPIN(PIN, LETTER, BIT)                                           \
    template <> class FastPin<PIN> : public NoPinMapPin<PIN> {};

#endif  // FL_FASTPIN_HAS_NO_PINMAP

// OpenWCH digital pin numbers (variants/CH32V00x/CH32V003F4, digitalPin[]),
// the one CH32V003 variant the core ships. The 8- and 16-pin packages bond out
// fewer pads. PD1 is the SWIO debug/programming line and PD7 is NRST by default.
#define MAX_PIN 17
_FL_DEFPIN(0, A, 1)
_FL_DEFPIN(1, A, 2)
_FL_DEFPIN(2, C, 0)
_FL_DEFPIN(3, C, 1)
_FL_DEFPIN(4, C, 2)
_FL_DEFPIN(5, C, 3)
_FL_DEFPIN(6, C, 4)
_FL_DEFPIN(7, C, 5)
_FL_DEFPIN(8, C, 6)
_FL_DEFPIN(9, C, 7)
_FL_DEFPIN(10, D, 0)
_FL_DEFPIN(11, D, 1)
_FL_DEFPIN(12, D, 2)
_FL_DEFPIN(13, D, 3)
_FL_DEFPIN(14, D, 4)
_FL_DEFPIN(15, D, 5)
_FL_DEFPIN(16, D, 6)
_FL_DEFPIN(17, D, 7)

// The core spells the analog-capable pads (PA1, PA2, PC4, PD2..PD6) as PIN_Ax,
// numbered from 0xC0, so `FastPin<PC4>` needs an entry under that number too.
#if defined(PIN_A0) && defined(PIN_A7)
_FL_DEFPIN(PIN_A0, A, 2)
_FL_DEFPIN(PIN_A1, A, 1)
_FL_DEFPIN(PIN_A2, C, 4)
_FL_DEFPIN(PIN_A3, D, 2)
_FL_DEFPIN(PIN_A4, D, 3)
_FL_DEFPIN(PIN_A5, D, 5)
_FL_DEFPIN(PIN_A6, D, 6)
_FL_DEFPIN(PIN_A7, D, 4)
#endif

#undef _FL_DEFPIN

#ifndef FL_FASTPIN_HAS_NO_PINMAP
#define HAS_HARDWARE_PIN_SUPPORT 1
#endif

}  // namespace fl

#endif  // FL_IS_WCH_CH32V003

#endif  // __INC_FASTPIN_WCH_CH32_H
