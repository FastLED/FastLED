// hd.h - 8.8 fixed-point colour helpers for FlowRing (63 FPS integer + two-tier WS2812B low-end dither).
#pragma once

#include "FastLED.h"
#include "fl/gfx/colorutils.h"
#include "fl/gfx/crgb16.h"
#include "fl/math/fixed_point/u8x8.h"
#include "fl/math/geometry.h"
#include "fl/stl/span.h"

namespace flowring {

using fl::CRGB16;
using fl::u8x8;

inline float hdClamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

inline fl::u32 hdGainRaw(float k) {
    if (k <= 0.0f)
        return 0;
    const float r = k * 256.0f + 0.5f;
    return r > 65535.0f ? 65535u : static_cast<fl::u32>(r);
}

inline fl::u16 hdSat(fl::u32 v) {
    return v > 0xFFFFu ? fl::u16(0xFFFF) : static_cast<fl::u16>(v);
}

inline CRGB16 hdPromote(const CRGB &c) {
    return CRGB16(u8x8::from_raw(static_cast<fl::u16>(c.r) << 8),
                  u8x8::from_raw(static_cast<fl::u16>(c.g) << 8),
                  u8x8::from_raw(static_cast<fl::u16>(c.b) << 8));
}

inline CRGB16 hdPalRaw(const CRGBPalette16 &p, fl::u16 idx, fl::u16 briRaw) {
    const fl::u16 b = briRaw > 256u ? 256u : briRaw;
    return ColorFromPaletteHD(p, idx, u8x8::from_raw(b), LINEARBLEND);
}

inline void hdScaleRaw(CRGB16 &c, fl::u32 g) {
    c.r = u8x8::from_raw(hdSat((static_cast<fl::u32>(c.r.raw()) * g) >> 8));
    c.g = u8x8::from_raw(hdSat((static_cast<fl::u32>(c.g.raw()) * g) >> 8));
    c.b = u8x8::from_raw(hdSat((static_cast<fl::u32>(c.b.raw()) * g) >> 8));
}

inline void hdAddRaw(CRGB16 &dst, const CRGB16 &c, fl::u32 g) {
    dst.r = u8x8::from_raw(hdSat(dst.r.raw() + ((static_cast<fl::u32>(c.r.raw()) * g) >> 8)));
    dst.g = u8x8::from_raw(hdSat(dst.g.raw() + ((static_cast<fl::u32>(c.g.raw()) * g) >> 8)));
    dst.b = u8x8::from_raw(hdSat(dst.b.raw() + ((static_cast<fl::u32>(c.b.raw()) * g) >> 8)));
}

inline CRGB16 hdLerpRaw(const CRGB16 &a, const CRGB16 &b, fl::u32 w) {
    const fl::u32 ww = w > 256u ? 256u : w;
    const fl::u32 iw = 256u - ww;
    return CRGB16(
        u8x8::from_raw(hdSat((a.r.raw() * iw + b.r.raw() * ww) >> 8)),
        u8x8::from_raw(hdSat((a.g.raw() * iw + b.g.raw() * ww) >> 8)),
        u8x8::from_raw(hdSat((a.b.raw() * iw + b.b.raw() * ww) >> 8)));
}

struct GridTap {
    fl::u16 i00, i10, i01, i11;
    fl::u16 w00, w10, w01, w11;
};

inline GridTap makeGridTap(int w, int h, fl::vec2f p) {
    float x = p.x < 0.0f ? 0.0f : (p.x > w - 1.0f ? w - 1.0f : p.x);
    float y = p.y < 0.0f ? 0.0f : (p.y > h - 1.0f ? h - 1.0f : p.y);
    const int x0 = static_cast<int>(x);
    const int y0 = static_cast<int>(y);
    const int x1 = x0 + 1 < w ? x0 + 1 : x0;
    const int y1 = y0 + 1 < h ? y0 + 1 : y0;
    const fl::u32 fx = hdGainRaw(x - x0);
    const fl::u32 fy = hdGainRaw(y - y0);
    const fl::u32 ifx = 256u - fx;
    const fl::u32 ify = 256u - fy;
    GridTap t;
    t.i00 = static_cast<fl::u16>(y0 * w + x0);
    t.i10 = static_cast<fl::u16>(y0 * w + x1);
    t.i01 = static_cast<fl::u16>(y1 * w + x0);
    t.i11 = static_cast<fl::u16>(y1 * w + x1);
    t.w00 = static_cast<fl::u16>((ifx * ify) >> 1);
    t.w10 = static_cast<fl::u16>((fx * ify) >> 1);
    t.w01 = static_cast<fl::u16>((ifx * fy) >> 1);
    t.w11 = static_cast<fl::u16>((fx * fy) >> 1);
    return t;
}

inline CRGB16 hdSampleGridTap(const CRGB *grid, const GridTap &t) {
    const CRGB &c00 = grid[t.i00];
    const CRGB &c10 = grid[t.i10];
    const CRGB &c01 = grid[t.i01];
    const CRGB &c11 = grid[t.i11];
    const fl::u32 r = (c00.r * t.w00 + c10.r * t.w10 + c01.r * t.w01 + c11.r * t.w11) >> 7;
    const fl::u32 g = (c00.g * t.w00 + c10.g * t.w10 + c01.g * t.w01 + c11.g * t.w11) >> 7;
    const fl::u32 b = (c00.b * t.w00 + c10.b * t.w10 + c01.b * t.w01 + c11.b * t.w11) >> 7;
    return CRGB16(u8x8::from_raw(hdSat(r)), u8x8::from_raw(hdSat(g)), u8x8::from_raw(hdSat(b)));
}

// Two-tier WS2812B low-end dither (eliminates BOTH banding AND shimmer):
//   - q == 0     : rounds to nearest without dithering (no 0<->1 sparkle)
//   - 1 <= q < 6 : spatial-only ordered dither (0% temporal flicker, smooth gradient across diffuser)
//   - q >= 6     : spatiotemporal 63 Hz dither (<1.3% per-frame step, full 8.8 depth)
constexpr fl::u32 kSpatialDitherFloor = 1;
constexpr fl::u32 kTemporalDitherFloor = 6;

// Subtle perceptual gamma-1.35 curve in 8.8 fixed point (33 entries, piecewise linear).
// Smooths WS2812B low-end roll-off without crushing midtones on already-authored palettes.
inline fl::u16 gamma135_88(fl::u16 raw88) {
    static const fl::u16 kLut[33] = {
            0,   607,  1546,  2676,  3949,  5342,  6841,  8434,
        10114, 11874, 13708, 15612, 17582, 19614, 21706, 23856,
        26061, 28319, 30628, 32988, 35395, 37850, 40350, 42895,
        45484, 48115, 50788, 53501, 56254, 59046, 61877, 64746,
        65280
    };
    const fl::u32 idx = raw88 >> 11; // 0..31 for u16 raw88
    const fl::u32 frac = raw88 & 2047u;
    const fl::u32 a = kLut[idx];
    const fl::u32 b = kLut[idx + 1u];
    return static_cast<fl::u16>(a + (((b - a) * frac) >> 11));
}

inline void quantizeFrame(fl::span<const CRGB16> in, CRGB *out, float brightness,
                          const CRGB &correction, bool dither, fl::u8 frame,
                          bool applyGamma = true) {
    const float b = hdClamp01(brightness);
    const fl::u32 gains[3] = {hdGainRaw(b * correction.r * (1.0f / 255.0f)),
                              hdGainRaw(b * correction.g * (1.0f / 255.0f)),
                              hdGainRaw(b * correction.b * (1.0f / 255.0f))};
    const int n = static_cast<int>(in.size());
    const fl::u8 frameOff = static_cast<fl::u8>(frame * 194u);
    fl::u8 spatialBase = 0;
    for (int i = 0; i < n; ++i) {
        fl::u16 raws[3] = {in[i].r.raw(), in[i].g.raw(), in[i].b.raw()};
        if (applyGamma) {
            raws[0] = gamma135_88(raws[0]);
            raws[1] = gamma135_88(raws[1]);
            raws[2] = gamma135_88(raws[2]);
        }
        fl::u8 bytes[3];
        fl::u8 thS = spatialBase;
        for (int ch = 0; ch < 3; ++ch) {
            const fl::u32 v = (static_cast<fl::u32>(raws[ch]) * gains[ch]) >> 8;
            fl::u32 q = v >> 8;
            if (dither && q >= kTemporalDitherFloor) {
                const fl::u8 th = static_cast<fl::u8>(thS + frameOff);
                if ((v & 0xFFu) > th)
                    ++q;
            } else if (dither && q >= kSpatialDitherFloor) {
                if ((v & 0xFFu) > thS)
                    ++q;
            } else {
                q = (v + 128u) >> 8;
            }
            bytes[ch] = static_cast<fl::u8>(q > 255u ? 255u : q);
            thS = static_cast<fl::u8>(thS + 85u);
        }
        out[i] = CRGB(bytes[0], bytes[1], bytes[2]);
        spatialBase = static_cast<fl::u8>(spatialBase + 158u);
    }
}

} // namespace flowring
