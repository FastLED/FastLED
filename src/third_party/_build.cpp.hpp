/// @file _build.hpp
/// @brief Unity build header for third_party/ directory
/// Includes all immediate subdirectory _build.hpp files

// Subdirectory implementations (alphabetical order - one level down only)
#include "third_party/TJpg_Decoder/_build.cpp.hpp"
#include "third_party/cq_kernel/_build.cpp.hpp"

// Helix is compiled only when selected as the MP3 backend (FastLED#4139).
// Guarding it here rather than including unconditionally keeps the default
// build free of RPSL/RCSL code -- see the licensing note in fl/codec/mp3.h.
#if defined(FASTLED_MP3_HELIX_AVAILABLE) || defined(FASTLED_MP3_BACKEND_HELIX)
#include "third_party/libhelix_mp3/_build.cpp.hpp"
#endif

#include "third_party/libnsgif/_build.cpp.hpp"
#include "third_party/minimp3/_build.cpp.hpp"
#include "third_party/mpeg1_decoder/_build.cpp.hpp"
#include "third_party/object_fled/_build.cpp.hpp"
#include "third_party/stb/_build.cpp.hpp"
