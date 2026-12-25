// ok no namespace fl
#pragma once

/// @file wave_simd.h
/// Selects the vector backends used by the 2D wave row kernel
/// (fl/math/wave/wave_row_kernel.cpp.hpp).
///
/// Each backend is a struct of static functions over one register type. The
/// kernel is a single template over that struct, so every ISA runs the same
/// arithmetic. Targets with no backend here run the scalar row.
///
/// The ESP32-S3 is the exception. The compiler cannot hold its vectors in a
/// variable, so that backend is a whole row loop (FL_WAVE_SIMD_HAS_ROW).

#include "platforms/shared/wave_simd_x86.hpp"  // IWYU pragma: keep
#include "platforms/arm/wave_simd_neon.hpp"    // IWYU pragma: keep
#include "platforms/esp/32/wave_simd_pie.hpp"  // IWYU pragma: keep

#ifndef FL_WAVE_SIMD_HAS_128
#define FL_WAVE_SIMD_HAS_128 0
#endif
#ifndef FL_WAVE_SIMD_HAS_256
#define FL_WAVE_SIMD_HAS_256 0
#endif
#ifndef FL_WAVE_SIMD_HAS_ROW
#define FL_WAVE_SIMD_HAS_ROW 0
#endif
