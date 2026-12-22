// Host unit tests for the NeoPixelBus clockless adapter (#4780).
// Verifies:
//   1. Timing classification & method selection (800 kHz vs 400 kHz, and
//      rejection of out-of-band timings like TIMING_UCS1912 / 1600 kHz).
//   2. Wire byte ordering across RGB / GRB / BRG (no double color permutation).
//   3. 4-channel RGBW output when getRgbw().active() (e.g., WS2814 / setRgbw).
//   4. Multi-strip concurrent initialization and transmission on distinct pins.

#include "test.h"

#include "fl/stl/vector.h"

struct FakeRgbColor {
    fl::u8 R;
    fl::u8 G;
    fl::u8 B;
    FakeRgbColor(fl::u8 r = 0, fl::u8 g = 0, fl::u8 b = 0) : R(r), G(g), B(b) {}
};

struct FakeRgbwColor {
    fl::u8 R;
    fl::u8 G;
    fl::u8 B;
    fl::u8 W;
    FakeRgbwColor(fl::u8 r = 0, fl::u8 g = 0, fl::u8 b = 0, fl::u8 w = 0)
        : R(r), G(g), B(b), W(w) {}
};

// Identity wire-order features matching NeoPixelBus's NeoRgbFeature / NeoRgbwFeature
struct FakeNeoRgbFeature {
    using ColorObject = FakeRgbColor;
    static constexpr fl::u8 kBytesPerPixel = 3;
};

struct FakeNeoRgbwFeature {
    using ColorObject = FakeRgbwColor;
    static constexpr fl::u8 kBytesPerPixel = 4;
};

struct FakeEsp32BitBang800KbpsMethod {
    static constexpr fl::u32 kKbps = 800;
};

struct FakeEsp32BitBang400KbpsMethod {
    static constexpr fl::u32 kKbps = 400;
};

struct FakeBusStats {
    fl::i32 beginCount = 0;
    fl::i32 showCount = 0;
    bool canShowAfterBegin = true;
};

static FakeBusStats& fakeBusStats() {
    static FakeBusStats sStats;
    return sStats;
}

static void resetFakeBusStats() {
    fakeBusStats() = FakeBusStats{};
}

template <typename T_COLOR_FEATURE, typename T_METHOD>
class FakeNeoPixelBus {
public:
    using ColorFeature = T_COLOR_FEATURE;
    using Method = T_METHOD;
    using ColorObject = typename T_COLOR_FEATURE::ColorObject;

    FakeNeoPixelBus(fl::u16 countPixels, fl::u8 pin)
        : mCount(countPixels),
          mPin(pin),
          mPixels(countPixels) {}

    void Begin() { ++fakeBusStats().beginCount; }

    bool CanShow() const { return fakeBusStats().canShowAfterBegin; }

    void Show() { ++fakeBusStats().showCount; }

    fl::u16 PixelCount() const { return mCount; }

    void SetPixelColor(fl::u16 index, ColorObject color) {
        if (index < mPixels.size()) {
            mPixels[index] = color;
        }
    }

    ColorObject GetPixelColor(fl::u16 index) const {
        return index < mPixels.size() ? mPixels[index] : ColorObject{};
    }

    fl::u8 pin() const { return mPin; }

private:
    fl::u16 mCount;
    fl::u8 mPin;
    fl::vector<ColorObject> mPixels;
};

using RgbColor = FakeRgbColor;
using RgbwColor = FakeRgbwColor;
using NeoRgbFeature = FakeNeoRgbFeature;
using NeoRgbwFeature = FakeNeoRgbwFeature;
using NeoEsp32BitBang800KbpsMethod = FakeEsp32BitBang800KbpsMethod;
using NeoEsp32BitBang400KbpsMethod = FakeEsp32BitBang400KbpsMethod;
template <typename F, typename M>
using NeoPixelBus = FakeNeoPixelBus<F, M>;

#define FASTLED_USE_NEOPIXEL_BUS 1
#define FL_NEOPIXELBUS_HEADER_PROVIDED 1
#define FL_NEOPIXELBUS_TEST_ESP32 1
#include "platforms/neopixelbus/clockless.h"

namespace {

template <int DATA_PIN, typename TIMING, EOrder RGB_ORDER>
class InspectableNeoPixelBusController
    : public fl::NeoPixelBusClocklessController<DATA_PIN, TIMING, RGB_ORDER> {
public:
    using Base = fl::NeoPixelBusClocklessController<DATA_PIN, TIMING, RGB_ORDER>;
    using Base::getPixelBus;
    using Base::getRgbwPixelBus;
    using Base::isInitialized;
};

}  // namespace

FL_TEST_CASE("NeoPixelBusTimingClass selects 800/400 kHz and rejects out-of-band timings") {
    FL_CHECK(fl::NeoPixelBusTimingClass<fl::TIMING_WS2812_800KHZ>::kIs800Kbps);
    FL_CHECK_FALSE(fl::NeoPixelBusTimingClass<fl::TIMING_WS2812_800KHZ>::kIs400Kbps);
    FL_CHECK(fl::NeoPixelBusTimingClass<fl::TIMING_WS2812_800KHZ>::kIsSupported);

    FL_CHECK(fl::NeoPixelBusTimingClass<fl::TIMING_WS2814>::kIs800Kbps);
    FL_CHECK(fl::NeoPixelBusTimingClass<fl::TIMING_SK6812>::kIs800Kbps);

    FL_CHECK(fl::NeoPixelBusTimingClass<fl::TIMING_WS2811_400KHZ>::kIs400Kbps);
    FL_CHECK_FALSE(fl::NeoPixelBusTimingClass<fl::TIMING_WS2811_400KHZ>::kIs800Kbps);
    FL_CHECK(fl::NeoPixelBusTimingClass<fl::TIMING_WS2811_400KHZ>::kIsSupported);

    // Out-of-band timings must be rejected rather than silently coerced to 800/400 kHz
    FL_CHECK_FALSE(fl::NeoPixelBusTimingClass<fl::TIMING_UCS1912>::kIsSupported);
    FL_CHECK_FALSE(fl::NeoPixelBusTimingClass<fl::TIMING_TM1829_1600KHZ>::kIsSupported);
    FL_CHECK_FALSE(fl::NeoPixelBusTimingClass<fl::TIMING_DP1903_400KHZ>::kIsSupported);
    FL_CHECK_FALSE(fl::NeoPixelBusTimingClass<fl::TIMING_WS2815>::kIsSupported);

    // Verify method selector maps 800 kHz vs 400 kHz to the matching ESP32 bit-bang method
    using Method800 = fl::NeoPixelBusMethodSelector<5, fl::TIMING_WS2812_800KHZ>::DefaultMethod;
    using Method400 = fl::NeoPixelBusMethodSelector<6, fl::TIMING_WS2811_400KHZ>::DefaultMethod;
    FL_CHECK_EQ(Method800::kKbps, 800u);
    FL_CHECK_EQ(Method400::kKbps, 400u);
}

FL_TEST_CASE("NeoPixelBusClocklessController preserves single color-order permutation on wire") {
    resetFakeBusStats();
    CRGB leds[2] = {CRGB(0xAA, 0xBB, 0xCC), CRGB(0xFF, 0x00, 0x00)};

    // GRB strip: red CRGB(0xFF, 0, 0) must emit wire bytes (G=0, R=0xFF, B=0)
    // into identity NeoRgbFeature so NeoPixelBus does not swap R and G a second time.
    {
        InspectableNeoPixelBusController<5, fl::TIMING_WS2812_800KHZ, GRB> ctrl;
        ctrl.init();
        FL_REQUIRE(ctrl.isInitialized());
        PixelController<GRB> pixels(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
        ctrl.showPixels(pixels);

        auto* bus = ctrl.getPixelBus();
        FL_REQUIRE(bus != nullptr);
        FL_CHECK_EQ(bus->PixelCount(), 2u);
        const RgbColor p0 = bus->GetPixelColor(0);
        FL_CHECK_EQ(p0.R, 0xBBu);  // wire byte 0 = G
        FL_CHECK_EQ(p0.G, 0xAAu);  // wire byte 1 = R
        FL_CHECK_EQ(p0.B, 0xCCu);  // wire byte 2 = B

        const RgbColor red = bus->GetPixelColor(1);
        FL_CHECK_EQ(red.R, 0x00u);  // wire byte 0 = G
        FL_CHECK_EQ(red.G, 0xFFu);  // wire byte 1 = R
        FL_CHECK_EQ(red.B, 0x00u);  // wire byte 2 = B
    }

    // RGB strip: red CRGB(0xFF, 0, 0) emits (0xFF, 0, 0)
    {
        InspectableNeoPixelBusController<6, fl::TIMING_WS2812_800KHZ, RGB> ctrl;
        ctrl.init();
        FL_REQUIRE(ctrl.isInitialized());
        PixelController<RGB> pixels(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
        ctrl.showPixels(pixels);

        auto* bus = ctrl.getPixelBus();
        FL_REQUIRE(bus != nullptr);
        const RgbColor p0 = bus->GetPixelColor(0);
        FL_CHECK_EQ(p0.R, 0xAAu);
        FL_CHECK_EQ(p0.G, 0xBBu);
        FL_CHECK_EQ(p0.B, 0xCCu);
    }

    // BRG strip: CRGB(0xAA, 0xBB, 0xCC) emits (0xCC, 0xAA, 0xBB)
    {
        InspectableNeoPixelBusController<7, fl::TIMING_WS2812_800KHZ, BRG> ctrl;
        ctrl.init();
        FL_REQUIRE(ctrl.isInitialized());
        PixelController<BRG> pixels(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
        ctrl.showPixels(pixels);

        auto* bus = ctrl.getPixelBus();
        FL_REQUIRE(bus != nullptr);
        const RgbColor p0 = bus->GetPixelColor(0);
        FL_CHECK_EQ(p0.R, 0xCCu);  // wire byte 0 = B
        FL_CHECK_EQ(p0.G, 0xAAu);  // wire byte 1 = R
        FL_CHECK_EQ(p0.B, 0xBBu);  // wire byte 2 = G
    }
}

FL_TEST_CASE("NeoPixelBusClocklessController emits 4-byte RGBW frames when getRgbw() is active") {
    resetFakeBusStats();
    CRGB leds[2] = {CRGB(0xFF, 0x00, 0x00), CRGB(0xFF, 0xFF, 0xFF)};

    InspectableNeoPixelBusController<5, fl::TIMING_WS2814, GRB> ctrl;
    ctrl.setRgbw(fl::RgbwDefault());
    ctrl.init();
    FL_REQUIRE(ctrl.isInitialized());
    FL_CHECK(ctrl.getPixelBus() == nullptr);
    FL_CHECK(ctrl.getRgbwPixelBus() != nullptr);

    PixelController<GRB> pixels(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
    ctrl.showPixels(pixels);

    auto* rgbwBus = ctrl.getRgbwPixelBus();
    FL_REQUIRE(rgbwBus != nullptr);
    FL_CHECK_EQ(rgbwBus->PixelCount(), 2u);

    // Pure red on GRB+W strip: wire bytes (G=0, R=255, B=0, W=0)
    const RgbwColor red = rgbwBus->GetPixelColor(0);
    FL_CHECK_EQ(red.R, 0x00u);
    FL_CHECK_EQ(red.G, 0xFFu);
    FL_CHECK_EQ(red.B, 0x00u);
    FL_CHECK_EQ(red.W, 0x00u);

    // Pure white on GRB+W strip: white channel must be non-zero
    const RgbwColor white = rgbwBus->GetPixelColor(1);
    FL_CHECK_GT(white.W, 0u);
}

FL_TEST_CASE("NeoPixelBusClocklessController supports multiple concurrent strips on distinct pins") {
    resetFakeBusStats();
    CRGB leds[2] = {CRGB::Red, CRGB::Blue};

    InspectableNeoPixelBusController<4, fl::TIMING_WS2812_800KHZ, GRB> strip0;
    InspectableNeoPixelBusController<5, fl::TIMING_WS2812_800KHZ, RGB> strip1;
    InspectableNeoPixelBusController<18, fl::TIMING_WS2811_400KHZ, RGB> strip2;

    strip0.init();
    strip1.init();
    strip2.init();

    FL_REQUIRE(strip0.isInitialized());
    FL_REQUIRE(strip1.isInitialized());
    FL_REQUIRE(strip2.isInitialized());

    PixelController<GRB> p0(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
    PixelController<RGB> p1(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
    PixelController<RGB> p2(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
    strip0.showPixels(p0);
    strip1.showPixels(p1);
    strip2.showPixels(p2);

    FL_CHECK_EQ(strip0.getPixelBus()->pin(), 4u);
    FL_CHECK_EQ(strip1.getPixelBus()->pin(), 5u);
    FL_CHECK_EQ(strip2.getPixelBus()->pin(), 18u);
    FL_CHECK_EQ(fakeBusStats().showCount, 3);
}

FL_TEST_CASE("NeoPixelBus controllers do not drop frames when CanShow() is initially false after Begin()") {
    resetFakeBusStats();
    // Simulate NeoEspBitBangMethodBase setting its 50 us reset latch in Begin()
    fakeBusStats().canShowAfterBegin = false;
    CRGB leds[2] = {CRGB::Red, CRGB::Green};

    InspectableNeoPixelBusController<4, fl::TIMING_WS2812_800KHZ, GRB> rgbCtrl;
    rgbCtrl.init();
    PixelController<GRB> pRgb(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
    rgbCtrl.showPixels(pRgb);
    FL_CHECK_EQ(fakeBusStats().showCount, 1);

    InspectableNeoPixelBusController<5, fl::TIMING_WS2814, GRB> ws2814Ctrl;
    ws2814Ctrl.setRgbw(fl::RgbwDefault());
    ws2814Ctrl.init();
    PixelController<GRB> pWs2814(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
    ws2814Ctrl.showPixels(pWs2814);
    FL_CHECK_EQ(fakeBusStats().showCount, 2);

    fl::NeoPixelBusRGBWController<18, fl::TIMING_WS2812_800KHZ, GRB> rgbwCtrl;
    rgbwCtrl.init();
    PixelController<GRB> pRgbw(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
    rgbwCtrl.showPixels(pRgbw);
    FL_CHECK_EQ(fakeBusStats().showCount, 3);
}
