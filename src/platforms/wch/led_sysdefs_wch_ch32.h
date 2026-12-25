// IWYU pragma: private

// ok no namespace fl
#ifndef __INC_LED_SYSDEFS_WCH_CH32_H
#define __INC_LED_SYSDEFS_WCH_CH32_H

#include "platforms/wch/is_ch32.h"

#ifndef FL_IS_WCH
#error "FL_IS_WCH must be defined before including this header. See platforms/wch/is_ch32.h."
#endif

#include "fl/stl/stdint.h"

// Vendor register definitions (GPIO_TypeDef, RCC, ...) and core intrinsics
// (__enable_irq / __disable_irq). FastLED carries no register map of its own.
// IWYU pragma: begin_keep
#include <ch32v00x.h>
// IWYU pragma: end_keep

#if !defined(GPIOA_BASE) || !defined(RCC_BASE)
#error "CH32V003 selected, but <ch32v00x.h> did not define GPIOA_BASE / RCC_BASE. Build with the OpenWCH Arduino core."
#endif

#define FASTLED_RISCV

// HSI (24 MHz) x2 through the PLL: the OpenWCH core's default clock tree.
#ifndef F_CPU
#define F_CPU 48000000UL
#endif

#ifndef FASTLED_ALLOW_INTERRUPTS
#define FASTLED_ALLOW_INTERRUPTS 1
#endif

#ifndef FASTLED_USE_PROGMEM
#define FASTLED_USE_PROGMEM 0
#endif

// Pins come from the FastPin table in fastpin_wch_ch32.h.
#ifndef FASTLED_NO_PINMAP
#define FASTLED_NO_PINMAP
#endif

typedef volatile fl::u32 RoReg;
typedef volatile fl::u32 RwReg;

#define cli() __disable_irq()
#define sei() __enable_irq()

#endif  // __INC_LED_SYSDEFS_WCH_CH32_H
