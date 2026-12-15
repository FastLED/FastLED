// IWYU pragma: private

/// @file fl/net/link/_build.cpp.hpp
/// @brief Unity build header for fl/net/link/ directory. Compiled as its own
/// translation unit (`fl/build/fl.net.link+.cpp`) so sketches that do not use
/// FastLED Link incur zero flash/RAM overhead.

// begin current directory includes
#include "fl/net/link/link.cpp.hpp"
#include "fl/net/link/protocol.cpp.hpp"
