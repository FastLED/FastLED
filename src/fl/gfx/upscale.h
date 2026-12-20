/// @file    bilinear_expansion.h
/// @brief   Demonstrates how to mix noise generation with color palettes on a
/// 2D LED matrix

#pragma once

#include "fl/stl/stdint.h"

#include "fl/math/xymap.h"
#include "fl/stl/noexcept.h"

namespace fl {

/// @brief Performs bilinear interpolation for upscaling an image.
/// @param output The output grid to write into the interpolated values.
/// @param input The input grid to read from.
/// @param inputWidth The width of the input grid.
/// @param inputHeight The height of the input grid.
/// @param xyMap The XYMap to use to determine where to write the pixel. If the
/// pixel is mapped outside of the range then it is clipped.
void upscaleArbitrary(const CRGB *input, CRGB *output, u16 inputWidth,
                      u16 inputHeight, const fl::XYMap& xyMap) FL_NO_EXCEPT;

/// @brief Performs bilinear interpolation for upscaling an image.
/// @param output The output grid to write into the interpolated values.
/// @param input The input grid to read from.
/// @param inputWidth The width of the input grid.
/// @param inputHeight The height of the input grid.
/// @param xyMap The XYMap to use to determine where to write the pixel. If the
/// pixel is mapped outside of the range then it is clipped.
void upscalePowerOf2(const CRGB *input, CRGB *output, u8 inputWidth,
                     u8 inputHeight, const fl::XYMap& xyMap) FL_NO_EXCEPT;

/// @brief Optimized upscale for rectangular/line-by-line XY maps.
/// @param input The input grid to read from.
/// @param output The output grid to write into the interpolated values.
/// @param inputWidth The width of the input grid.
/// @param inputHeight The height of the input grid.
/// @param outputWidth The width of the output grid.
/// @param outputHeight The height of the output grid.
/// This version bypasses XY mapping overhead for rectangular layouts.
void upscaleRectangular(const CRGB *input, CRGB *output, u16 inputWidth,
                        u16 inputHeight, u16 outputWidth, u16 outputHeight) FL_NO_EXCEPT;

/// @brief Optimized upscale for rectangular/line-by-line XY maps (power-of-2 version).
/// @param input The input grid to read from.
/// @param output The output grid to write into the interpolated values.
/// @param inputWidth The width of the input grid (must be power of 2).
/// @param inputHeight The height of the input grid (must be power of 2).
/// @param outputWidth The width of the output grid (must be power of 2).
/// @param outputHeight The height of the output grid (must be power of 2).
/// This version bypasses XY mapping overhead for rectangular layouts.
void upscaleRectangularPowerOf2(const CRGB *input, CRGB *output, u8 inputWidth,
                                u8 inputHeight, u8 outputWidth, u8 outputHeight) FL_NO_EXCEPT;

/// Singleton output axes sample input coordinate zero. Empty inputs and
/// grids exceeding the u16 pixel index range leave the output unchanged.
inline void upscale(const CRGB *input, CRGB *output, u16 inputWidth,
                    u16 inputHeight, const fl::XYMap& xyMap) FL_NO_EXCEPT {
    const u16 outputWidth = xyMap.getWidth();
    const u16 outputHeight = xyMap.getHeight();
    if (!inputWidth || !inputHeight ||
        static_cast<u32>(inputWidth) * inputHeight > 65535u ||
        static_cast<u32>(outputWidth) * outputHeight > 65535u) {
        return;
    }
    const bool useFastPath = inputWidth <= 255 && inputHeight <= 255 &&
                             outputWidth <= 255 && outputHeight <= 255 &&
                             !(inputWidth & (inputWidth - 1)) &&
                             !(inputHeight & (inputHeight - 1));

    if (xyMap.getType() == XYMap::kLineByLine) {
        if (useFastPath) {
            upscaleRectangularPowerOf2(input, output, inputWidth, inputHeight,
                                       outputWidth, outputHeight);
        } else {
            upscaleRectangular(input, output, inputWidth, inputHeight,
                               outputWidth, outputHeight);
        }
    } else if (useFastPath) {
        upscalePowerOf2(input, output, inputWidth, inputHeight, xyMap);
    } else {
        upscaleArbitrary(input, output, inputWidth, inputHeight, xyMap);
    }
}

// These are here for testing purposes and are slow. Their primary use
// is to test against the fixed integer version above.
void upscaleFloat(const CRGB *input, CRGB *output, u8 inputWidth,
                  u8 inputHeight, const fl::XYMap& xyMap) FL_NO_EXCEPT;

void upscaleArbitraryFloat(const CRGB *input, CRGB *output, u16 inputWidth,
                           u16 inputHeight, const fl::XYMap& xyMap) FL_NO_EXCEPT;

u8 upscaleFloat(u8 v00, u8 v10, u8 v01,
                                 u8 v11, float dx, float dy) FL_NO_EXCEPT;

} // namespace fl
