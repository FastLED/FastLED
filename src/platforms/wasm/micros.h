#pragma once
// IWYU pragma: private
#include "fl/stl/int.h"
#include "fl/stl/noexcept.h"
namespace fl { namespace platforms {
// Emscripten pthread clocks include the epoch. Narrow only after converting
// to u64 so the final conversion wraps modulo 2^32 instead of saturating.
inline u32 wasm_wrapping_micros(double milliseconds) FL_NO_EXCEPT {
    return static_cast<u32>(static_cast<u64>(milliseconds * 1000.0));
}
} }
