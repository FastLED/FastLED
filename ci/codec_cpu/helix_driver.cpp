// Helix instantiation for the CPU audit driver -- BENCHMARK ONLY.
//
// libhelix_mp3 is RPSL/RCSL-licensed and is NOT part of the FastLED library.
// See ci/codec_cpu/reference/README.md. This translation unit is built only by
// ci/codec_cpu/audit.py; nothing under src/ includes it and no user firmware
// links it.
//
// It exists so the audit can compare the shipping fixed-point minimp3 against
// the decoder it replaced on the same host, same corpus, same counter --
// FastLED#4138 measured a ~1.59x regression and FastLED#4139 is closing it.
//
// The allocator and fl::memcpy/memmove/memset shims Helix needs are provided by
// driver.cpp, which links alongside this TU. Defining them here too would be a
// duplicate symbol.

#include "platforms/new.h"
#include "third_party/libhelix_mp3/_build.cpp.hpp"
