// ok no namespace fl
#pragma once

// IWYU pragma: private

#ifndef __INC_FASTLED_PLATFORMS_NRF52_DELAYCYCLES_H
#define __INC_FASTLED_PLATFORMS_NRF52_DELAYCYCLES_H

#include "platforms/cycle_type.h"
#include "fl/stl/compiler_control.h"
#include "fl/stl/noexcept.h"

/// @file platforms/arm/nrf52/delaycycles.h
/// nRF52 platform-specific cycle-accurate delay utilities

/// nRF52 (Cortex-M4): Use DWT cycle counter
/// Requires enabling DWT first (done once at init)
constexpr fl::u32 DEMCR_ADDR = 0xE000EDFC;
constexpr fl::u32 DWT_CTRL_ADDR = 0xE0001000;
constexpr fl::u32 DWT_CYCCNT_ADDR = 0xE0001004;

FASTLED_FORCE_INLINE void dwt_enable_cycle_counter() FL_NO_EXCEPT {
  // Enable trace and DWT
  volatile fl::u32* demcr = (volatile fl::u32*)DEMCR_ADDR;
  volatile fl::u32* dwt_ctrl = (volatile fl::u32*)DWT_CTRL_ADDR;

  *demcr |= (1u << 24);  // DEMCR.TRCENA = 1
  *dwt_ctrl |= 1u;       // DWT.CYCCNTENA = 1
}

FASTLED_FORCE_INLINE bool dwt_cycle_counter_enabled() FL_NO_EXCEPT {
  volatile fl::u32* demcr = (volatile fl::u32*)DEMCR_ADDR;
  volatile fl::u32* dwt_ctrl = (volatile fl::u32*)DWT_CTRL_ADDR;
  return ((*demcr & (1u << 24)) != 0u) && ((*dwt_ctrl & 1u) != 0u);
}

FASTLED_FORCE_INLINE fl::u32 dwt_cyccnt() FL_NO_EXCEPT {
  volatile fl::u32* cyccnt = (volatile fl::u32*)DWT_CYCCNT_ADDR;
  return *cyccnt;
}

FASTLED_FORCE_INLINE void delay_cycles_dwt(fl::u32 cycles) FL_NO_EXCEPT {
  if (cycles == 0) return;
  // On stock Adafruit/Seeed nRF52 cores, DWT->CTRL.CYCCNTENA is 0 by default
  // (and enabling DWT globally changes Adafruit's micros() to DWT->CYCCNT/64,
  // which wraps at 67.1s instead of 0xFFFFFFFF). Only spin on DWT when it is
  // already enabled; otherwise use a 3-cycle ARM Thumb-2 loop so we never hang
  // forever waiting on a stopped CYCCNT (#5915).
  if (dwt_cycle_counter_enabled()) {
    fl::u32 start = dwt_cyccnt();
    while ((fl::u32)(dwt_cyccnt() - start) < cycles) { }
    return;
  }
#if defined(__arm__) || defined(__thumb__)
  fl::u32 iters = (cycles + 2u) / 3u;
  if (iters == 0u) iters = 1u;
  __asm__ __volatile__(
      "1:\n\t"
      "subs %0, %0, #1\n\t"
      "bne 1b\n\t"
      : "+l"(iters)
      :
      : "cc");
#else
  volatile fl::u32 spin = cycles;
  while (spin > 0u) {
    spin = spin - 1u;
  }
#endif
}

#endif  // __INC_FASTLED_PLATFORMS_NRF52_DELAYCYCLES_H
