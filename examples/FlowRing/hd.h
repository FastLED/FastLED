// hd.h - 8.8 fixed-point colour helpers for FlowRing.
//
// Every concept renders into fl::CRGB16 (three fl::u8x8 channels, 0 to
// 255.996). Palette lookups, scaling, adding and crossfades all stay in 8.8;
// the frame is quantized to 8-bit CRGB exactly once, in quantizeFrame(),
// with an optional spatiotemporal dither of the fraction byte. Quantizing
// at every stage instead is what turns slow, dim gradients into stair steps.
//
// Conventions follow ColorFromPaletteHD (src/fl/gfx/colorutils.h): an 8-bit
// value v promotes to raw v << 8, and u8x8 brightness 1.0 (raw 256) is
// identity.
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

/// Gain as raw u8x8 (256 = 1.0). Gains above 1 are allowed (up to ~255x).
inline fl::u32 hdGainRaw(float k) {
    if (k <= 0.0f)
        return 0;
    const float r = k * 256.0f + 0.5f;
    return r > 65535.0f ? 65535u : static_cast<fl::u32>(r);
}

inline fl::u16 hdSat(fl::u32 v) {
    return v > 0xFFFFu ? fl::u16(0xFFFF) : static_cast<fl::u16>(v);
}

inline CRGB16 hdBlack() {
    return CRGB16(u8x8::from_raw(0), u8x8::from_raw(0), u8x8::from_raw(0));
}

/// 8-bit colour promoted to 8.8 (no information added, none lost).
inline CRGB16 hdPromote(const CRGB &c) {
    return CRGB16(u8x8::from_raw(static_cast<fl::u16>(c.r) << 8),
                  u8x8::from_raw(static_cast<fl::u16>(c.g) << 8),
                  u8x8::from_raw(static_cast<fl::u16>(c.b) << 8));
}

/// Palette lookup with a 16-bit position and an 8.8 brightness.
inline CRGB16 hdPal(const CRGBPalette16 &p, float pos, float bri) {
    const float f = pos - fl::floor(pos);
    const fl::u16 idx = static_cast<fl::u16>(f * 65535.0f);
    return ColorFromPaletteHD(
        p, idx, u8x8::from_raw(static_cast<fl::u16>(hdGainRaw(hdClamp01(bri)))),
        LINEARBLEND);
}

/// Saturating scale by any non-negative gain (CRGB16::nscale can wrap).
inline void hdScale(CRGB16 &c, float k) {
    const fl::u32 g = hdGainRaw(k);
    c.r = u8x8::from_raw(hdSat((static_cast<fl::u32>(c.r.raw()) * g) >> 8));
    c.g = u8x8::from_raw(hdSat((static_cast<fl::u32>(c.g.raw()) * g) >> 8));
    c.b = u8x8::from_raw(hdSat((static_cast<fl::u32>(c.b.raw()) * g) >> 8));
}

/// dst += c * k, saturating.
inline void hdAdd(CRGB16 &dst, CRGB16 c, float k) {
    hdScale(c, k);
    dst += c;
}

/// Linear blend a -> b, t in [0, 1], in 8.8.
inline CRGB16 hdLerp(const CRGB16 &a, const CRGB16 &b, float t) {
    const fl::u32 w = hdGainRaw(hdClamp01(t)); // 0..256
    const fl::u32 iw = 256u - w;
    return CRGB16(
        u8x8::from_raw(hdSat((a.r.raw() * iw + b.r.raw() * w) >> 8)),
        u8x8::from_raw(hdSat((a.g.raw() * iw + b.g.raw() * w) >> 8)),
        u8x8::from_raw(hdSat((a.b.raw() * iw + b.b.raw() * w) >> 8)));
}

/// Bilinear sample of an 8-bit grid into 8.8. Unlike sampling into CRGB,
/// the in-between values keep their fraction, so a 32-cell grid spread over
/// hundreds of LEDs ramps smoothly instead of in flat 8-bit plateaus.
inline CRGB16 hdSampleGrid(const CRGB *grid, int w, int h, fl::vec2f p) {
    float x = p.x < 0.0f ? 0.0f : (p.x > w - 1.0f ? w - 1.0f : p.x);
    float y = p.y < 0.0f ? 0.0f : (p.y > h - 1.0f ? h - 1.0f : p.y);
    const int x0 = static_cast<int>(x);
    const int y0 = static_cast<int>(y);
    const int x1 = x0 + 1 < w ? x0 + 1 : x0;
    const int y1 = y0 + 1 < h ? y0 + 1 : y0;
    const fl::u32 fx = hdGainRaw(x - x0); // 0..256
    const fl::u32 fy = hdGainRaw(y - y0);
    const CRGB &c00 = grid[y0 * w + x0];
    const CRGB &c10 = grid[y0 * w + x1];
    const CRGB &c01 = grid[y1 * w + x0];
    const CRGB &c11 = grid[y1 * w + x1];
    // Weights sum to 65536; channel << 8 times that, >> 16, gives 8.8.
    const fl::u32 w00 = (256u - fx) * (256u - fy), w10 = fx * (256u - fy);
    const fl::u32 w01 = (256u - fx) * fy, w11 = fx * fy;
    auto mix = [&](fl::u8 a, fl::u8 b, fl::u8 c, fl::u8 d) {
        const fl::u32 s = a * w00 + b * w10 + c * w01 + d * w11; // <= 255*65536
        return u8x8::from_raw(hdSat(s >> 8));
    };
    return CRGB16(mix(c00.r, c10.r, c01.r, c11.r),
                  mix(c00.g, c10.g, c01.g, c11.g),
                  mix(c00.b, c10.b, c01.b, c11.b));
}

/// Below this 8-bit level a dither step is a large relative jump (0<->1 is
/// off/on, 3<->4 is 33 %) and can read as flicker at the 30-60 fps a long
/// strip refreshes at, so those levels round to nearest instead.
constexpr fl::u32 kDitherFloor = 8;

/// The single 8.8 -> 8-bit conversion. Brightness and per-channel colour
/// correction are folded into one 8.8 gain first, so neither costs levels
/// (the sketch sets FastLED's own correction to UncorrectedColor and its
/// dither off for the same reason). With dither on, a channel at or above
/// kDitherFloor rounds up when its fraction byte beats a threshold walking a
/// golden-ratio sequence over LED, channel and frame; averaged over a few
/// frames it shows the full 8.8 value. Everything else rounds to nearest.
inline void quantizeFrame(fl::span<const CRGB16> in, CRGB *out, float brightness,
                          const CRGB &correction, bool dither, fl::u8 frame) {
    const float b = hdClamp01(brightness);
    const fl::u32 gains[3] = {hdGainRaw(b * correction.r / 255.0f),
                              hdGainRaw(b * correction.g / 255.0f),
                              hdGainRaw(b * correction.b / 255.0f)};
    const int n = static_cast<int>(in.size());
    for (int i = 0; i < n; ++i) {
        const fl::u16 raws[3] = {in[i].r.raw(), in[i].g.raw(), in[i].b.raw()};
        fl::u8 bytes[3];
        for (int ch = 0; ch < 3; ++ch) {
            const fl::u32 v = (static_cast<fl::u32>(raws[ch]) * gains[ch]) >> 8;
            fl::u32 q = v >> 8;
            if (dither && q >= kDitherFloor) {
                const fl::u8 th = static_cast<fl::u8>(i * 158 + frame * 194 +
                                                      ch * 85);
                if ((v & 0xFF) > th)
                    ++q;
            } else {
                q = (v + 128) >> 8;
            }
            bytes[ch] = static_cast<fl::u8>(q > 255 ? 255 : q);
        }
        out[i] = CRGB(bytes[0], bytes[1], bytes[2]);
    }
}

} // namespace flowring
