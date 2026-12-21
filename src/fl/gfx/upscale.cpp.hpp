/// @file    bilinear_expansion.cpp
/// @brief   Demonstrates how to mix noise generation with color palettes on a
/// 2D LED matrix

#include "fl/stl/stdint.h"

#include "crgb.h"
#include "fl/gfx/upscale.h"
#include "fl/math/xymap.h"
#include "fl/stl/noexcept.h"

namespace fl {

// A singleton axis has only coordinate zero, so a divisor of one maps it to zero.
static inline u16 upscaleDivisor(u16 size) FL_NO_EXCEPT {
    return size > 1 ? size - 1 : 1;
}

// Compute floor(position * (inputSize - 1) * 256 / divisor) without
// a 64-bit multiply or divide. Only wide grids need the extra division.
static u32 upscaleCoordinate(u16 position, u16 inputSize, u16 outputSize) FL_NO_EXCEPT {
    const u32 product = static_cast<u32>(position) * (inputSize - 1);
    const u16 divisor = upscaleDivisor(outputSize);
    if (product <= 0xffffffu)
        return (product << 8) / divisor;
    // The remainder is smaller than the 16-bit divisor, so its shift fits.
    return ((product / divisor) << 8) + (((product % divisor) << 8) / divisor);
}

u8 bilinearInterpolate(u8 v00, u8 v10, u8 v01, u8 v11,
                            u16 dx, u16 dy) FL_NO_EXCEPT;

u8 bilinearInterpolatePowerOf2(u8 v00, u8 v10, u8 v01,
                                    u8 v11, u8 dx, u8 dy) FL_NO_EXCEPT;

void upscaleRectangular(const CRGB *input, CRGB *output, u16 inputWidth,
                        u16 inputHeight, u16 outputWidth, u16 outputHeight) FL_NO_EXCEPT {
    if (!upscale_detail::fitsGrid(inputWidth, inputHeight) ||
        !upscale_detail::fitsGrid(outputWidth, outputHeight))
        return;
    const u16 scale_factor = 256; // Using 8 bits for the fractional part

    for (u16 y = 0; y < outputHeight; y++) {
        const u32 fy = upscaleCoordinate(y, inputHeight, outputHeight);
        for (u16 x = 0; x < outputWidth; x++) {
            const u32 fx = upscaleCoordinate(x, inputWidth, outputWidth);

            u16 ix = fx / scale_factor; // Integer part of x
            u16 iy = fy / scale_factor; // Integer part of y
            u16 dx = fx % scale_factor; // Fractional part of x
            u16 dy = fy % scale_factor; // Fractional part of y

            u16 ix1 = (ix + 1 < inputWidth) ? ix + 1 : ix;
            u16 iy1 = (iy + 1 < inputHeight) ? iy + 1 : iy;

            // Direct array access - no XY mapping overhead
            u16 i00 = iy * inputWidth + ix;
            u16 i10 = iy * inputWidth + ix1;
            u16 i01 = iy1 * inputWidth + ix;
            u16 i11 = iy1 * inputWidth + ix1;

            CRGB c00 = input[i00];
            CRGB c10 = input[i10];
            CRGB c01 = input[i01];
            CRGB c11 = input[i11];

            CRGB result;
            result.r = bilinearInterpolate(c00.r, c10.r, c01.r, c11.r, dx, dy);
            result.g = bilinearInterpolate(c00.g, c10.g, c01.g, c11.g, dx, dy);
            result.b = bilinearInterpolate(c00.b, c10.b, c01.b, c11.b, dx, dy);

            // Direct array access - no XY mapping overhead
            u16 idx = y * outputWidth + x;
            output[idx] = result;
        }
    }
}

void upscaleRectangularPowerOf2(const CRGB *input, CRGB *output, u8 inputWidth,
                                u8 inputHeight, u8 outputWidth, u8 outputHeight) FL_NO_EXCEPT {
    if (!upscale_detail::fitsGrid(inputWidth, inputHeight) ||
        !upscale_detail::fitsGrid(outputWidth, outputHeight))
        return;
    for (u8 y = 0; y < outputHeight; y++) {
        for (u8 x = 0; x < outputWidth; x++) {
            // The 8.8 result fits in u16, but its numerator needs up to 24 bits.
            u16 fx = ((u32)x * (inputWidth - 1) * 256) / upscaleDivisor(outputWidth);
            u16 fy = ((u32)y * (inputHeight - 1) * 256) / upscaleDivisor(outputHeight);

            u8 ix = fx >> 8; // Integer part
            u8 iy = fy >> 8;
            u8 dx = fx & 0xFF; // Fractional part
            u8 dy = fy & 0xFF;

            u8 ix1 = (ix + 1 < inputWidth) ? ix + 1 : ix;
            u8 iy1 = (iy + 1 < inputHeight) ? iy + 1 : iy;

            // Direct array access - no XY mapping overhead
            u16 i00 = iy * inputWidth + ix;
            u16 i10 = iy * inputWidth + ix1;
            u16 i01 = iy1 * inputWidth + ix;
            u16 i11 = iy1 * inputWidth + ix1;

            CRGB c00 = input[i00];
            CRGB c10 = input[i10];
            CRGB c01 = input[i01];
            CRGB c11 = input[i11];

            CRGB result;
            result.r =
                bilinearInterpolatePowerOf2(c00.r, c10.r, c01.r, c11.r, dx, dy);
            result.g =
                bilinearInterpolatePowerOf2(c00.g, c10.g, c01.g, c11.g, dx, dy);
            result.b =
                bilinearInterpolatePowerOf2(c00.b, c10.b, c01.b, c11.b, dx, dy);

            // Direct array access - no XY mapping overhead
            u16 idx = y * outputWidth + x;
            output[idx] = result;
        }
    }
}

void upscaleArbitrary(const CRGB *input, CRGB *output, u16 inputWidth,
                      u16 inputHeight, const XYMap& xyMap) FL_NO_EXCEPT {
    if (!upscale_detail::fitsGrid(inputWidth, inputHeight) ||
        !upscale_detail::fitsGrid(xyMap.getWidth(), xyMap.getHeight()))
        return;
    u16 n = xyMap.getTotal();
    u16 outputWidth = xyMap.getWidth();
    u16 outputHeight = xyMap.getHeight();
    const u16 scale_factor = 256; // Using 8 bits for the fractional part

    for (u16 y = 0; y < outputHeight; y++) {
        const u32 fy = upscaleCoordinate(y, inputHeight, outputHeight);
        for (u16 x = 0; x < outputWidth; x++) {
            const u32 fx = upscaleCoordinate(x, inputWidth, outputWidth);

            u16 ix = fx / scale_factor; // Integer part of x
            u16 iy = fy / scale_factor; // Integer part of y
            u16 dx = fx % scale_factor; // Fractional part of x
            u16 dy = fy % scale_factor; // Fractional part of y

            u16 ix1 = (ix + 1 < inputWidth) ? ix + 1 : ix;
            u16 iy1 = (iy + 1 < inputHeight) ? iy + 1 : iy;

            u16 i00 = iy * inputWidth + ix;
            u16 i10 = iy * inputWidth + ix1;
            u16 i01 = iy1 * inputWidth + ix;
            u16 i11 = iy1 * inputWidth + ix1;

            CRGB c00 = input[i00];
            CRGB c10 = input[i10];
            CRGB c01 = input[i01];
            CRGB c11 = input[i11];

            CRGB result;
            result.r = bilinearInterpolate(c00.r, c10.r, c01.r, c11.r, dx, dy);
            result.g = bilinearInterpolate(c00.g, c10.g, c01.g, c11.g, dx, dy);
            result.b = bilinearInterpolate(c00.b, c10.b, c01.b, c11.b, dx, dy);

            u16 idx = xyMap.mapToIndex(x, y);
            if (idx < n) {
                output[idx] = result;
            }
        }
    }
}
u8 bilinearInterpolate(u8 v00, u8 v10, u8 v01, u8 v11,
                            u16 dx, u16 dy) FL_NO_EXCEPT {
    u16 dx_inv = 256 - dx;
    u16 dy_inv = 256 - dy;

    u32 w00 = (u32)dx_inv * dy_inv;
    u32 w10 = (u32)dx * dy_inv;
    u32 w01 = (u32)dx_inv * dy;
    u32 w11 = (u32)dx * dy;

    u32 sum = v00 * w00 + v10 * w10 + v01 * w01 + v11 * w11;

    // Normalize the result by dividing by 65536 (shift right by 16 bits),
    // with rounding
    u8 result = (u8)((sum + 32768) >> 16);

    return result;
}

void upscalePowerOf2(const CRGB *input, CRGB *output, u8 inputWidth,
                     u8 inputHeight, const XYMap& xyMap) FL_NO_EXCEPT {
    u8 width = xyMap.getWidth();
    u8 height = xyMap.getHeight();
    if (width != xyMap.getWidth() || height != xyMap.getHeight()) {
        // xyMap has width and height that do not fit in an u16.
        return;
    }
    if (!upscale_detail::fitsGrid(inputWidth, inputHeight) ||
        !upscale_detail::fitsGrid(xyMap.getWidth(), xyMap.getHeight()))
        return;
    u16 n = xyMap.getTotal();

    for (u8 y = 0; y < height; y++) {
        for (u8 x = 0; x < width; x++) {
            // The 8.8 result fits in u16, but its numerator needs up to 24 bits.
            u16 fx = ((u32)x * (inputWidth - 1) * 256) / upscaleDivisor(width);
            u16 fy = ((u32)y * (inputHeight - 1) * 256) / upscaleDivisor(height);

            u8 ix = fx >> 8; // Integer part
            u8 iy = fy >> 8;
            u8 dx = fx & 0xFF; // Fractional part
            u8 dy = fy & 0xFF;

            u8 ix1 = (ix + 1 < inputWidth) ? ix + 1 : ix;
            u8 iy1 = (iy + 1 < inputHeight) ? iy + 1 : iy;

            u16 i00 = iy * inputWidth + ix;
            u16 i10 = iy * inputWidth + ix1;
            u16 i01 = iy1 * inputWidth + ix;
            u16 i11 = iy1 * inputWidth + ix1;

            CRGB c00 = input[i00];
            CRGB c10 = input[i10];
            CRGB c01 = input[i01];
            CRGB c11 = input[i11];

            CRGB result;
            result.r =
                bilinearInterpolatePowerOf2(c00.r, c10.r, c01.r, c11.r, dx, dy);
            result.g =
                bilinearInterpolatePowerOf2(c00.g, c10.g, c01.g, c11.g, dx, dy);
            result.b =
                bilinearInterpolatePowerOf2(c00.b, c10.b, c01.b, c11.b, dx, dy);

            u16 idx = xyMap.mapToIndex(x, y);
            if (idx < n) {
                output[idx] = result;
            }
        }
    }
}

u8 bilinearInterpolatePowerOf2(u8 v00, u8 v10, u8 v01,
                                    u8 v11, u8 dx, u8 dy) FL_NO_EXCEPT {
    u16 dx_inv = 256 - dx; // 0 to 256
    u16 dy_inv = 256 - dy; // 0 to 256

    // Widen before multiplying: 256 * 256 needs 17 bits, and dx * dy
    // can overflow a signed 16-bit int after integer promotion.
    u16 w00 = (static_cast<u32>(dx_inv) * dy_inv) >> 8;
    u16 w10 = (static_cast<u32>(dx) * dy_inv) >> 8;
    u16 w01 = (static_cast<u32>(dx_inv) * dy) >> 8;
    u16 w11 = (static_cast<u32>(dx) * dy) >> 8;

    // Sum of weights should be approximately 256
    u16 weight_sum = w00 + w10 + w01 + w11;

    // Compute the weighted sum of pixel values
    u16 sum = v00 * w00 + v10 * w10 + v01 * w01 + v11 * w11;

    // Normalize the result
    u8 result = (sum + (weight_sum >> 1)) / weight_sum;

    return result;
}

// Floating-point version of bilinear interpolation
u8 upscaleFloat(u8 v00, u8 v10, u8 v01,
                                 u8 v11, float dx, float dy) FL_NO_EXCEPT {
    float dx_inv = 1.0f - dx;
    float dy_inv = 1.0f - dy;

    // Calculate the weights for each corner
    float w00 = dx_inv * dy_inv;
    float w10 = dx * dy_inv;
    float w01 = dx_inv * dy;
    float w11 = dx * dy;

    // Compute the weighted sum
    float sum = v00 * w00 + v10 * w10 + v01 * w01 + v11 * w11;

    // Clamp the result to [0, 255] and round
    u8 result = static_cast<u8>(sum + 0.5f);

    return result;
}

// Floating-point version for arbitrary grid sizes
void upscaleArbitraryFloat(const CRGB *input, CRGB *output, u16 inputWidth,
                           u16 inputHeight, const XYMap& xyMap) FL_NO_EXCEPT {
    if (!upscale_detail::fitsGrid(inputWidth, inputHeight) ||
        !upscale_detail::fitsGrid(xyMap.getWidth(), xyMap.getHeight()))
        return;
    u16 n = xyMap.getTotal();
    u16 outputWidth = xyMap.getWidth();
    u16 outputHeight = xyMap.getHeight();

    for (u16 y = 0; y < outputHeight; y++) {
        for (u16 x = 0; x < outputWidth; x++) {
            // Map output pixel to input grid position
            float fx =
                static_cast<float>(x) * (inputWidth - 1) / upscaleDivisor(outputWidth);
            float fy =
                static_cast<float>(y) * (inputHeight - 1) / upscaleDivisor(outputHeight);

            u16 ix = static_cast<u16>(fx);
            u16 iy = static_cast<u16>(fy);
            float dx = fx - ix;
            float dy = fy - iy;

            u16 ix1 = (ix + 1 < inputWidth) ? ix + 1 : ix;
            u16 iy1 = (iy + 1 < inputHeight) ? iy + 1 : iy;

            u16 i00 = iy * inputWidth + ix;
            u16 i10 = iy * inputWidth + ix1;
            u16 i01 = iy1 * inputWidth + ix;
            u16 i11 = iy1 * inputWidth + ix1;

            CRGB c00 = input[i00];
            CRGB c10 = input[i10];
            CRGB c01 = input[i01];
            CRGB c11 = input[i11];

            CRGB result;
            result.r =
                upscaleFloat(c00.r, c10.r, c01.r, c11.r, dx, dy);
            result.g =
                upscaleFloat(c00.g, c10.g, c01.g, c11.g, dx, dy);
            result.b =
                upscaleFloat(c00.b, c10.b, c01.b, c11.b, dx, dy);

            u16 idx = xyMap.mapToIndex(x, y);
            if (idx < n) {
                output[idx] = result;
            }
        }
    }
}

// Floating-point version for power-of-two grid sizes
void upscaleFloat(const CRGB *input, CRGB *output, u8 inputWidth,
                  u8 inputHeight, const XYMap& xyMap) FL_NO_EXCEPT {
    u8 outputWidth = xyMap.getWidth();
    u8 outputHeight = xyMap.getHeight();
    if (outputWidth != xyMap.getWidth() || outputHeight != xyMap.getHeight()) {
        // xyMap has width and height that do not fit in a u8.
        return;
    }
    if (!upscale_detail::fitsGrid(inputWidth, inputHeight) ||
        !upscale_detail::fitsGrid(xyMap.getWidth(), xyMap.getHeight()))
        return;
    u16 n = xyMap.getTotal();

    for (u8 y = 0; y < outputHeight; y++) {
        for (u8 x = 0; x < outputWidth; x++) {
            // Map output pixel to input grid position
            float fx =
                static_cast<float>(x) * (inputWidth - 1) / upscaleDivisor(outputWidth);
            float fy =
                static_cast<float>(y) * (inputHeight - 1) / upscaleDivisor(outputHeight);

            u8 ix = static_cast<u8>(fx);
            u8 iy = static_cast<u8>(fy);
            float dx = fx - ix;
            float dy = fy - iy;

            u8 ix1 = (ix + 1 < inputWidth) ? ix + 1 : ix;
            u8 iy1 = (iy + 1 < inputHeight) ? iy + 1 : iy;

            u16 i00 = iy * inputWidth + ix;
            u16 i10 = iy * inputWidth + ix1;
            u16 i01 = iy1 * inputWidth + ix;
            u16 i11 = iy1 * inputWidth + ix1;

            CRGB c00 = input[i00];
            CRGB c10 = input[i10];
            CRGB c01 = input[i01];
            CRGB c11 = input[i11];

            CRGB result;
            result.r =
                upscaleFloat(c00.r, c10.r, c01.r, c11.r, dx, dy);
            result.g =
                upscaleFloat(c00.g, c10.g, c01.g, c11.g, dx, dy);
            result.b =
                upscaleFloat(c00.b, c10.b, c01.b, c11.b, dx, dy);

            u16 idx = xyMap.mapToIndex(x, y);
            if (idx < n) {
                output[idx] = result;
            }
        }
    }
}

} // namespace fl
