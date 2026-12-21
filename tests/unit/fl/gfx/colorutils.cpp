#include "FastLED.h"
#include "test.h"
#include "fl/stl/vector.h"

namespace {

static const TProgmemHSVPalette16 kProgmemHsv16 FL_PROGMEM = {
    0x010203, 0x111213, 0x212223, 0x313233,
    0x414243, 0x515253, 0x616263, 0x717273,
    0x818283, 0x919293, 0xA1A2A3, 0xB1B2B3,
    0xC1C2C3, 0xD1D2D3, 0xE1E2E3, 0xF1F2F3,
};

static const TProgmemHSVPalette32 kProgmemHsv32 FL_PROGMEM = {
    0x000102, 0x030405, 0x060708, 0x090A0B, 0x0C0D0E, 0x0F1011, 0x121314, 0x151617,
    0x18191A, 0x1B1C1D, 0x1E1F20, 0x212223, 0x242526, 0x272829, 0x2A2B2C, 0x2D2E2F,
    0x303132, 0x333435, 0x363738, 0x393A3B, 0x3C3D3E, 0x3F4041, 0x424344, 0x454647,
    0x48494A, 0x4B4C4D, 0x4E4F50, 0x515253, 0x545556, 0x575859, 0x5A5B5C, 0x5D5E5F,
};

static const TProgmemRGBPalette32 kProgmemRgb32 FL_PROGMEM = {
    0x000102, 0x030405, 0x060708, 0x090A0B, 0x0C0D0E, 0x0F1011, 0x121314, 0x151617,
    0x18191A, 0x1B1C1D, 0x1E1F20, 0x212223, 0x242526, 0x272829, 0x2A2B2C, 0x2D2E2F,
    0x303132, 0x333435, 0x363738, 0x393A3B, 0x3C3D3E, 0x3F4041, 0x424344, 0x454647,
    0x48494A, 0x4B4C4D, 0x4E4F50, 0x515253, 0x545556, 0x575859, 0x5A5B5C, 0x5D5E5F,
};

static const TProgmemRGBPalette16 kProgmemRgb16 FL_PROGMEM = {
    0x000000, 0xFFFFFF, 0x000000, 0x000000,
    0x000000, 0x000000, 0x000000, 0x000000,
    0x000000, 0x000000, 0x000000, 0x000000,
    0x000000, 0x000000, 0x000000, 0x800000,
};

CHSV make_hsv(int i) {
    return CHSV(static_cast<fl::u8>(i), static_cast<fl::u8>(100 + i),
                static_cast<fl::u8>(200 - i));
}

CRGB make_rgb(int i) {
    return CRGB(static_cast<fl::u8>(i), static_cast<fl::u8>(2 * i),
                static_cast<fl::u8>(255 - i));
}

void check_hsv_eq(const CHSV &lhs, const CHSV &rhs) {
    FL_CHECK_EQ(lhs.hue, rhs.hue);
    FL_CHECK_EQ(lhs.sat, rhs.sat);
    FL_CHECK_EQ(lhs.val, rhs.val);
}

void check_rgb_eq(const CRGB &lhs, const CRGB &rhs) {
    FL_CHECK_EQ(lhs.red, rhs.red);
    FL_CHECK_EQ(lhs.green, rhs.green);
    FL_CHECK_EQ(lhs.blue, rhs.blue);
}

CRGB downconvert(const fl::CRGB16 &rgb) {
    return CRGB(static_cast<fl::u8>(rgb.r.to_int()),
                static_cast<fl::u8>(rgb.g.to_int()),
                static_cast<fl::u8>(rgb.b.to_int()));
}

} // namespace

FL_TEST_FILE(FL_FILEPATH) {

FL_TEST_CASE("RGB gradients stop at the inclusive endpoint and skip empty ranges") {
    fl::vector<CRGB> pixels(65536, CRGB::Blue);
    const CRGB a = CRGB::Red;
    const CRGB b = CRGB::White;
    fill_gradient_RGB(pixels.data(), 65535, b, 65534, a);
    check_rgb_eq(pixels[65534], a);
    check_rgb_eq(pixels[65535], b);
    check_rgb_eq(pixels[0], CRGB::Blue);
    fill_gradient_RGB(pixels.data(), 0, a, b);
    check_rgb_eq(pixels[0], CRGB::Blue);
    fill_gradient_RGB(pixels.data(), 0, a, b, a);
    check_rgb_eq(pixels[0], CRGB::Blue);
    fill_gradient_RGB(pixels.data(), 0, a, b, a, b);
    check_rgb_eq(pixels[0], CRGB::Blue);
    fill_gradient_RGB(pixels.data(), 1, a, b);
    check_rgb_eq(pixels[0], a);
    check_rgb_eq(pixels[1], CRGB::Blue);

    // A long positive distance must not become a small negative divisor.
    fill_gradient_RGB(pixels.data(), 0, a, 65534, b);
    check_rgb_eq(pixels[1], a);
    fill_gradient_RGB(pixels.data(), 0, b, 65534, a);
    check_rgb_eq(pixels[1], b);
}

FL_TEST_CASE("Circular rainbow handles large pixel counts in both directions") {
    for (int count : {65536, 65537}) {
        fl::vector<CHSV> hsv(count);
        fl::vector<CRGB> rgb(count);
        for (int reversed = 0; reversed < 2; ++reversed) {
            fill_rainbow_circular(hsv.data(), count, 0, reversed);
            fill_rainbow_circular(rgb.data(), count, 0, reversed);
            for (int i : {0, count / 4, count / 2, 3 * count / 4, count - 1}) {
                const fl::u16 phase = static_cast<fl::u16>(
                    static_cast<fl::u64>(i) * 65536u / count);
                const fl::u16 offset = reversed ? static_cast<fl::u16>(-phase) : phase;
                const CHSV expected(static_cast<fl::u8>(offset >> 8), 240, 255);
                check_hsv_eq(hsv[i], expected);
                check_rgb_eq(rgb[i], CRGB(expected));
                rgb[i] = CRGB::Black; // The span call must rewrite each sample.
            }
            fill_rainbow_circular(fl::span<CRGB>(rgb), 0, reversed);
            for (int i : {0, count / 4, count / 2, 3 * count / 4, count - 1}) {
                check_rgb_eq(rgb[i], CRGB(hsv[i]));
            }
        }
    }
}

FL_TEST_CASE("Circular rainbow preserves zero and 65535 pixel behavior") {
    CHSV untouched(12, 34, 56);
    fill_rainbow_circular(&untouched, 0, 0, false);
    check_hsv_eq(untouched, CHSV(12, 34, 56));
    fl::vector<CHSV> hsv(65535);
    for (int reversed = 0; reversed < 2; ++reversed) {
        fill_rainbow_circular(hsv.data(), 65535, 0, reversed);
        for (int i : {0, 16383, 32767, 49151, 65534}) {
            const fl::u16 offset = static_cast<fl::u16>(reversed ? -i : i);
            check_hsv_eq(hsv[i], CHSV(static_cast<fl::u8>(offset >> 8), 240, 255));
        }
    }
}

FL_TEST_CASE("HSV gradient uses signed division and modular steps") {
#if FASTLED_USE_32_BIT_GRADIENT_FILL
    const int fractionBits = 24;
#else
    const int fractionBits = 8;
#endif
    const fl::i64 unit = fl::i64(1) << fractionBits;
    for (int difference : {127, 128, 129, 255}) {
        for (int descending = 0; descending < 2; ++descending) {
            const fl::u8 start = descending ? difference : 0;
            const fl::u8 end = descending ? 0 : difference;
            const auto direction = descending ? BACKWARD_HUES : FORWARD_HUES;
            for (int distance : {1, 7}) {
                // Keep hue endpoints chromatic: black/white suppress hue changes.
                CHSV hues[8], levels[8];
                fill_gradient(hues, 0, CHSV(start, 255, 255), distance,
                              CHSV(end, 255, 255), direction);
                fill_gradient(levels, 0, CHSV(0, start, start), distance,
                              CHSV(0, end, end), direction);
                const fl::i64 step = (end - start) * (unit / 2) / distance * 2;
                for (int i = 0; i <= distance; ++i) {
                    const fl::u8 expected = static_cast<fl::u8>(
                        (start * unit + step * i) >> fractionBits);
                    check_hsv_eq(hues[i], CHSV(expected, 255, 255));
                    check_hsv_eq(levels[i], CHSV(0, expected, expected));
                }
            }
        }
    }
}

FL_TEST_CASE("RGB gradient uses signed division and modular steps") {
    const int differences[] = {127, 128, 129, 255};
    for (int difference : differences) {
        for (int descending = 0; descending < 2; ++descending) {
            const fl::u8 start = descending ? difference : 0;
            const fl::u8 end = descending ? 0 : difference;
            for (int distance : {1, 3}) {
                CRGB pixels[4];
                fill_gradient_RGB(pixels, 0, CRGB(start, start, start),
                                  distance, CRGB(end, end, end));
                const fl::i32 step = ((fl::i32(end) - start) * 128 / distance) * 2;
                for (int i = 0; i <= distance; ++i) {
                    const fl::u16 value = static_cast<fl::u16>(
                        fl::i32(start) * 256 + step * i);
                    const fl::u8 expected = value >> 8;
                    FL_CHECK_EQ(pixels[i].r, expected);
                    FL_CHECK_EQ(pixels[i].g, expected);
                    FL_CHECK_EQ(pixels[i].b, expected);
                }
            }
        }
    }
}

FL_TEST_CASE("palette mapping preserves destination at zero opacity") {
    CRGBPalette16 palette(CRGB(200, 100, 50));
    fl::u8 index[] = {0};
    const CRGB original(37, 81, 129);
    CRGB destination[] = {original};

    map_data_into_colors_through_palette(index, 1, destination, palette, 255,
                                         0);
    FL_CHECK_EQ(destination[0], original);

    destination[0] = original;
    CRGB expected = original;
    expected.nscale8(255);
    CRGB contribution = ColorFromPalette(palette, 0);
    contribution.nscale8_video(1);
    expected += contribution;
    map_data_into_colors_through_palette(index, 1, destination, palette, 255,
                                         1);
    FL_CHECK_EQ(destination[0], expected);

    map_data_into_colors_through_palette(index, 1, destination, palette, 255,
                                         255);
    FL_CHECK_EQ(destination[0], ColorFromPalette(palette, 0));
}

FL_TEST_CASE("palette cross-fade respects zero and nonzero change budgets") {
    CRGBPalette16 current(CRGB::Black);
    CRGBPalette16 target(CRGB::Red);

    nblendPaletteTowardPalette(current, target, 0);
    for (int i = 0; i < 16; ++i) {
        FL_CHECK_EQ(current[i], CRGB::Black);
    }

    nblendPaletteTowardPalette(current, target, 1);
    FL_CHECK_EQ(current[0], CRGB(1, 0, 0));
    for (int i = 1; i < 16; ++i) {
        FL_CHECK_EQ(current[i], CRGB::Black);
    }
}

FL_TEST_CASE("Oklab blending is opt-in and preserves endpoints") {
    const CRGB first(12, 34, 56);
    const CRGB second(210, 180, 90);

    FL_CHECK_EQ(blend_oklab(first, second, 0), first);
    FL_CHECK_EQ(blend_oklab(first, second, 255), second);

    // In linear-light Oklab, halfway from black to white has L=0.5 and
    // therefore RGB channels of 0.5 cubed, or approximately 32/255.
    FL_CHECK_EQ(blend_oklab(CRGB::Black, CRGB::White, 128), CRGB(32, 32, 32));
    // This interpolation reconstructs a negative red channel, which must be
    // clipped to the CRGB gamut instead of wrapping during conversion.
    FL_CHECK_EQ(blend_oklab(CRGB::Green, CRGB::Blue, 128), CRGB(0, 63, 107));
    FL_CHECK_NE(blend_oklab(CRGB::Red, CRGB::Blue, 128),
                blend(CRGB::Red, CRGB::Blue, 128));
}

FL_TEST_CASE("CHSV palettes upscale consistently") {
    CHSVPalette16 hsv16(
        make_hsv(0), make_hsv(1), make_hsv(2), make_hsv(3),
        make_hsv(4), make_hsv(5), make_hsv(6), make_hsv(7),
        make_hsv(8), make_hsv(9), make_hsv(10), make_hsv(11),
        make_hsv(12), make_hsv(13), make_hsv(14), make_hsv(15));

    FL_SUBCASE("32-entry constructor and assignment repeat 16-entry anchors") {
        CHSVPalette32 from_ctor(hsv16);
        CHSVPalette32 from_assign;
        from_assign = hsv16;

        FL_CHECK(from_ctor == from_assign);
        for (int i = 0; i < 16; ++i) {
            check_hsv_eq(from_ctor[2 * i + 0], hsv16[i]);
            check_hsv_eq(from_ctor[2 * i + 1], hsv16[i]);
        }
    }

    FL_SUBCASE("256-entry constructor and assignment from 32-entry preserve ColorFromPalette semantics") {
        CHSVPalette32 hsv32(hsv16);
        CHSVPalette256 from_ctor(hsv32);
        CHSVPalette256 from_assign;
        from_assign = hsv32;

        FL_CHECK(from_ctor == from_assign);
        for (int i = 0; i < 256; ++i) {
            check_hsv_eq(from_ctor[i], ColorFromPalette(hsv32, static_cast<fl::u8>(i)));
        }
    }
}

FL_TEST_CASE("palette progmem constructors stay aligned with runtime conversions") {
    FL_SUBCASE("CHSV 16-entry progmem can build 32-entry and 256-entry palettes") {
        CHSVPalette16 from_prog16(kProgmemHsv16);
        CHSVPalette32 hsv32(kProgmemHsv16);
        CHSVPalette256 hsv256(kProgmemHsv16);

        for (int i = 0; i < 16; ++i) {
            check_hsv_eq(hsv32[2 * i + 0], from_prog16[i]);
            check_hsv_eq(hsv32[2 * i + 1], from_prog16[i]);
            check_hsv_eq(hsv256[16 * i], from_prog16[i]);
        }
    }

    FL_SUBCASE("CHSV 32-entry progmem can build a 256-entry palette") {
        CHSVPalette32 from_prog32(kProgmemHsv32);
        CHSVPalette256 hsv256(kProgmemHsv32);

        for (int i = 0; i < 256; ++i) {
            check_hsv_eq(hsv256[i], ColorFromPalette(from_prog32, static_cast<fl::u8>(i)));
        }
    }

    FL_SUBCASE("CRGB 32-entry progmem can build a 256-entry palette") {
        CRGBPalette32 from_prog32(kProgmemRgb32);
        CRGBPalette256 rgb256(kProgmemRgb32);

        for (int i = 0; i < 256; ++i) {
            check_rgb_eq(rgb256[i], ColorFromPalette(from_prog32, static_cast<fl::u8>(i)));
        }
    }
}

FL_TEST_CASE("CRGB palettes still support same-size CHSV conversions and 32-to-256 upscaling") {
    CHSVPalette32 hsv32(
        make_hsv(0), make_hsv(1), make_hsv(2), make_hsv(3),
        make_hsv(4), make_hsv(5), make_hsv(6), make_hsv(7),
        make_hsv(8), make_hsv(9), make_hsv(10), make_hsv(11),
        make_hsv(12), make_hsv(13), make_hsv(14), make_hsv(15));

    CRGBPalette32 rgb32_from_hsv(hsv32);
    for (int i = 0; i < 32; ++i) {
        check_rgb_eq(rgb32_from_hsv[i], CRGB(hsv32[i]));
    }

    CRGBPalette32 rgb32(
        make_rgb(0), make_rgb(1), make_rgb(2), make_rgb(3),
        make_rgb(4), make_rgb(5), make_rgb(6), make_rgb(7),
        make_rgb(8), make_rgb(9), make_rgb(10), make_rgb(11),
        make_rgb(12), make_rgb(13), make_rgb(14), make_rgb(15));

    CRGBPalette256 rgb256(rgb32);
    CRGBPalette256 rgb256_assign;
    rgb256_assign = rgb32;

    FL_CHECK(rgb256 == rgb256_assign);
    for (int i = 0; i < 256; ++i) {
        check_rgb_eq(rgb256[i], ColorFromPalette(rgb32, static_cast<fl::u8>(i)));
    }
}

FL_TEST_CASE("palette single-color constructors remain copy-initializable") {
    CHSV hsv_color = make_hsv(7);
    CRGB rgb_color = make_rgb(9);

    CHSVPalette16 hsv_solid = hsv_color;
    CRGBPalette32 rgb_solid = rgb_color;
    CRGBPalette16 rgb_from_hsv = hsv_color;

    for (int i = 0; i < 16; ++i) {
        check_hsv_eq(hsv_solid[i], hsv_color);
        check_rgb_eq(rgb_from_hsv[i], CRGB(hsv_color));
    }

    for (int i = 0; i < 32; ++i) {
        check_rgb_eq(rgb_solid[i], rgb_color);
    }
}

FL_TEST_CASE("ColorFromPaletteHD preserves CRGB16 precision") {
    CRGBPalette16 pal(CRGB::Black);
    pal[0] = CRGB::Black;
    pal[1] = CRGB::White;
    pal[15] = CRGB(128, 0, 0);

    FL_SUBCASE("CRGBPalette16 lookup keeps sub-8-bit interpolation") {
        fl::CRGB16 color = ColorFromPaletteHD(pal, 1, fl::u8x8(1),
                                              LINEARBLEND);

        FL_CHECK_EQ(color.r.to_int(), 0u);
        FL_CHECK_GT(color.r.raw(), 0u);
        FL_CHECK_EQ(color.r.raw(), color.g.raw());
        FL_CHECK_EQ(color.g.raw(), color.b.raw());
    }

    FL_SUBCASE("low brightness scaling keeps fractional channel data") {
        fl::CRGB16 color = ColorFromPaletteHD(
            pal, 0x1000, fl::u8x8::from_raw(1), NOBLEND);

        FL_CHECK_EQ(color.r.to_int(), 0u);
        FL_CHECK_GT(color.r.raw(), 0u);
        FL_CHECK_EQ(color.r.raw(), color.g.raw());
        FL_CHECK_EQ(color.g.raw(), color.b.raw());
    }

    FL_SUBCASE("LINEARBLEND wraps and LINEARBLEND_NOWRAP holds final entry") {
        fl::CRGB16 wrap = ColorFromPaletteHD(pal, 0xF800, fl::u8x8(1),
                                             LINEARBLEND);
        fl::CRGB16 no_wrap = ColorFromPaletteHD(pal, 0xF800, fl::u8x8(1),
                                                LINEARBLEND_NOWRAP);

        FL_CHECK_LT(wrap.r.raw(), no_wrap.r.raw());
        FL_CHECK_EQ(no_wrap.r.raw(), fl::u16(128) << 8);
        FL_CHECK_EQ(no_wrap.g.raw(), 0u);
        FL_CHECK_EQ(no_wrap.b.raw(), 0u);
    }

    FL_SUBCASE("downconversion matches existing extended lookup at anchors") {
        const fl::u16 anchors[] = {0x0000, 0x1000, 0xF000};
        for (fl::u16 index : anchors) {
            CRGB legacy =
                ColorFromPaletteExtended(pal, index, 255, LINEARBLEND);
            CRGB hd = downconvert(
                ColorFromPaletteHD(pal, index, fl::u8x8(1), LINEARBLEND));
            check_rgb_eq(hd, legacy);
        }
    }
}

FL_TEST_CASE("ColorFromPaletteHD supports existing RGB palette families") {
    CRGBPalette16 pal16(CRGB::Black);
    pal16[0] = CRGB(0, 0, 0);
    pal16[1] = CRGB(255, 0, 0);

    CRGBPalette32 pal32(CRGB::Black);
    pal32[0] = CRGB(0, 0, 0);
    pal32[1] = CRGB(0, 255, 0);

    CRGBPalette256 pal256(CRGB::Black);
    pal256[0] = CRGB(0, 0, 0);
    pal256[1] = CRGB(0, 0, 255);

    FL_CHECK_GT(ColorFromPaletteHD(pal16, 1, fl::u8x8(1), LINEARBLEND).r.raw(),
                0u);
    FL_CHECK_GT(ColorFromPaletteHD(pal32, 1, fl::u8x8(1), LINEARBLEND).g.raw(),
                0u);
    FL_CHECK_GT(ColorFromPaletteHD(pal256, 1, fl::u8x8(1), LINEARBLEND).b.raw(),
                0u);

    FL_CHECK_GT(
        ColorFromPaletteHD(kProgmemRgb16, 1, fl::u8x8(1), LINEARBLEND).r.raw(),
        0u);
    FL_CHECK_GT(
        ColorFromPaletteHD(kProgmemRgb32, 0x0800, fl::u8x8(1), LINEARBLEND)
            .r.raw(),
        0u);
}

FL_TEST_CASE("palette mapping span stops at destination length") {
    CRGBPalette256 palette(CRGB::Black);
    palette[1] = CRGB::Red;
    palette[2] = CRGB::Blue;
    fl::u8 indices[] = {1, 2};

    CRGB short_output[] = {CRGB::Black, CRGB::Green};
    map_data_into_colors_through_palette(
        fl::span<fl::u8>(indices, 2), fl::span<CRGB>(short_output, 1),
        palette, 255, 255, NOBLEND);
    FL_CHECK_EQ(short_output[0], CRGB::Red);
    FL_CHECK_EQ(short_output[1], CRGB::Green);

    CRGB full_output[] = {CRGB::Black, CRGB::Black};
    map_data_into_colors_through_palette(
        fl::span<fl::u8>(indices, 2), fl::span<CRGB>(full_output, 2),
        palette, 255, 255, NOBLEND);
    FL_CHECK_EQ(full_output[0], CRGB::Red);
    FL_CHECK_EQ(full_output[1], CRGB::Blue);
}

} // FL_TEST_FILE

FL_TEST_CASE("RGB and HSV progmem palette types are distinct (issue #807)") {
    // Both were `typedef fl::u32 X[16]`, i.e. THE SAME TYPE. So an RGB
    // progmem palette bound silently to every CHSV palette constructor, and
    // loadProgmemPalette(CHSV*, ...) reinterpreted red/green/blue as
    // hue/sat/val -- garbage, with nothing to catch it.
    FL_CHECK(!(fl::is_same<TProgmemRGBPalette16, TProgmemHSVPalette16>::value));
}
