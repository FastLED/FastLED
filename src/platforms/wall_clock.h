#pragma once

#include "fl/stl/noexcept.h"
#include "fl/stl/stdint.h"
#include "platforms/is_platform.h"

#if defined(FL_IS_ESP32) || defined(FL_IS_POSIX) || defined(FL_IS_WIN) || \
    defined(FL_IS_WASM)
#include <time.h>  // IWYU pragma: keep
#endif

namespace fl {
namespace platforms {

/// Read the OS / libc UTC wall-clock epoch in seconds since 1970-01-01 UTC.
/// Returns 0 on bare-metal targets without a POSIX/ESP-IDF time() wall clock.
inline fl::i64 utcEpoch() FL_NO_EXCEPT {
#if defined(FL_IS_ESP32) || defined(FL_IS_POSIX) || defined(FL_IS_WIN) || \
    defined(FL_IS_WASM)
    const ::time_t now = ::time(nullptr);
    return (now != static_cast<::time_t>(-1) && now > 0)
               ? static_cast<fl::i64>(now)
               : 0;
#else
    return 0;
#endif
}

}  // namespace platforms
}  // namespace fl
