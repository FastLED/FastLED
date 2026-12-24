// ok no namespace fl
#pragma once

/// @file wave_simd.h
/// Selects the vector backends used by the 2D wave row kernel
/// (fl/math/wave/wave_row_kernel.cpp.hpp).
///
/// Each backend is a struct of static functions over one register type. The
/// kernel is a single template over that struct, so every ISA runs the same
/// arithmetic. Targets with no backend here run the scalar row.

#include "platforms/shared/wave_simd_x86.hpp"  // IWYU pragma: keep
#include "platforms/arm/wave_simd_neon.hpp"    // IWYU pragma: keep

#ifndef FL_WAVE_SIMD_HAS_128
#define FL_WAVE_SIMD_HAS_128 0
#endif
#ifndef FL_WAVE_SIMD_HAS_256
#define FL_WAVE_SIMD_HAS_256 0
#endif
