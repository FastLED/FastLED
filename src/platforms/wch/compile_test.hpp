#pragma once

// IWYU pragma: private

#include "fl/stl/static_assert.h"
#include "fl/system/fastled.h"

namespace fl {

static void wch_compile_tests() {
#ifndef FL_IS_WCH
#error "FL_IS_WCH should be defined for WCH CH32 platforms"
#endif

// platforms.h used to end in an AVR `#else`, so an unrecognized RISC-V part
// silently took the AVR path. Pin both halves: ours was taken, theirs was not.
#ifndef __INC_FASTLED_WCH_CH32_H
#error "platforms.h did not dispatch to platforms/wch/fastled_wch_ch32.h"
#endif
#if defined(__INC_FASTLED_AVR_H) || defined(FL_IS_AVR)
#error "WCH CH32 build pulled in the AVR platform headers"
#endif

#ifndef HAS_HARDWARE_PIN_SUPPORT
#ifndef FASTLED_FORCE_SOFTWARE_PINS
#error "CH32V003 FastPin table was not selected"
#endif
#endif

#if FASTLED_USE_PROGMEM != 0
#error "FASTLED_USE_PROGMEM should be 0 for WCH CH32"
#endif

#if !defined(FL_PLATFORM_HAS_TINY_MEMORY_OVERRIDDEN) && FL_PLATFORM_HAS_TINY_MEMORY != 1
#error "FL_PLATFORM_HAS_TINY_MEMORY should be 1 for CH32V003"
#endif
#if !defined(FL_PLATFORM_HAS_LARGE_MEMORY_OVERRIDDEN) && FL_PLATFORM_HAS_LARGE_MEMORY != 0
#error "FL_PLATFORM_HAS_LARGE_MEMORY should be 0 for CH32V003"
#endif

    FL_STATIC_ASSERT(sizeof(uptr) == 4, "CH32V003 requires 32-bit pointer types");
    FL_STATIC_ASSERT(FastPin<0>::validpin() && FastPin<MAX_PIN>::validpin(),
                     "CH32V003 pins 0..17 must be in the FastPin table");
}

}  // namespace fl
