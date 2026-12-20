#pragma once

// Keep this framework-free so AVR and Arm can compile it directly with
// -std=gnu++17 -Os -Isrc -x c++ -fsyntax-only (without -fpermissive).
#include "fl/stl/static_assert.h"
#include "platforms/scale8.h"

namespace nscale8x3_test {
// 255 * 128 fits a signed 16-bit int; 255 * 129 does not. This helper
// always divides by 256, even when FASTLED_SCALE8_FIXED is enabled.
constexpr auto below = fl::nscale8x3_constexpr(255, 255, 255, 128);
FL_STATIC_ASSERT(below.r == 127 && below.g == 127 && below.b == 127,
                 "scale 128");
constexpr auto above = fl::nscale8x3_constexpr(255, 255, 255, 129);
FL_STATIC_ASSERT(above.r == 128 && above.g == 128 && above.b == 128,
                 "scale 129");
constexpr auto full = fl::nscale8x3_constexpr(255, 255, 255, 255);
FL_STATIC_ASSERT(full.r == 254 && full.g == 254 && full.b == 254, "scale 255");
constexpr auto mixed = fl::nscale8x3_constexpr(0, 128, 255, 255);
FL_STATIC_ASSERT(mixed.r == 0 && mixed.g == 127 && mixed.b == 254,
                 "preserve channel order");
} // namespace nscale8x3_test
