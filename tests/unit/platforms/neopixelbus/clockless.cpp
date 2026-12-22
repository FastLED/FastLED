// Host unit tests for the NeoPixelBus clockless adapter (#4780).
// Verifies:
//   1. Timing classification & method selection (800 kHz vs 400 kHz, and
//      rejection of out-of-band timings like TIMING_UCS1912 / 1600 kHz).
//   2. Wire byte ordering across RGB / GRB / BRG (no double color permutation).
//   3. 4-channel RGBW output when getRgbw().active() (e.g., WS2814 / setRgbw).
//   4. Multi-strip ESP32 RMT channel allocation (distinct channels per strip,
//      exhaustion refusal, and release on destruction).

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

enum FakeNeoBusChannel {
    NeoBusChannel0 = 0,
    NeoBusChannel1 = 1,
    NeoBusChannel2 = 2,
    NeoBusChannel3 = 3,
    NeoBusChannel_COUNT = 4
};

struct FakeEsp32RmtN800KbpsMethod {
    static constexpr fl::u32 kKbps = 800;
};

struct FakeEsp32RmtN400KbpsMethod {
    static constexpr fl::u32 kKbps = 400;
};

// Track active hardware channels to simulate ESP-IDF 4.4's
// rmt_driver_install() rejecting duplicate installs on the same channel.
struct FakeRmtDriverState {
    fl::u32 installedMask = 0;
    fl::i32 collisionCount = 0;
    fl::i32 beginCount = 0;
    fl::i32 showCount = 0;
};

static FakeRmtDriverState& fakeRmtState() {
    static FakeRmtDriverState sState;
    return sState;
}

static void resetFakeRmtState() {
    fakeRmtState() = FakeRmtDriverState{};
}

template <typename T_COLOR_FEATURE, typename T_METHOD>
class FakeNeoPixelBus {
public:
    using ColorFeature = T_COLOR_FEATURE;
    using Method = T_METHOD;
    using ColorObject = typename T_COLOR_FEATURE::ColorObject;

    FakeNeoPixelBus(fl::u16 countPixels, fl::u8 pin, FakeNeoBusChannel channel)
        : mCount(countPixels),
          mPin(pin),
          mChannel(channel),
          mBegun(false),
          mPixels(countPixels) {}

    ~FakeNeoPixelBus() {
        if (mBegun) {
            const fl::u32 bit = fl::u32(1) << static_cast<fl::i32>(mChannel);
            fakeRmtState().installedMask &= ~bit;
        }
    }

    void Begin() {
        const fl::u32 bit = fl::u32(1) << static_cast<fl::i32>(mChannel);
        if (!mBegun) {
            if ((fakeRmtState().installedMask & bit) != 0) {
                ++fakeRmtState().collisionCount;
            }
            fakeRmtState().installedMask |= bit;
            mBegun = true;
        }
        ++fakeRmtState().beginCount;
    }

    bool CanShow() const { return true; }

    void Show() { ++fakeRmtState().showCount; }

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
    FakeNeoBusChannel channel() const { return mChannel; }

private:
    fl::u16 mCount;
    fl::u8 mPin;
    FakeNeoBusChannel mChannel;
    bool mBegun;
    fl::vector<ColorObject> mPixels;
};

using RgbColor = FakeRgbColor;
using RgbwColor = FakeRgbwColor;
using NeoRgbFeature = FakeNeoRgbFeature;
using NeoRgbwFeature = FakeNeoRgbwFeature;
using NeoBusChannel = FakeNeoBusChannel;
using NeoEsp32RmtN800KbpsMethod = FakeEsp32RmtN800KbpsMethod;
using NeoEsp32RmtN400KbpsMethod = FakeEsp32RmtN400KbpsMethod;
template <typename F, typename M>
using NeoPixelBus = FakeNeoPixelBus<F, M>;

#define FASTLED_USE_NEOPIXEL_BUS 1
#define FL_NEOPIXELBUS_HEADER_PROVIDED 1
#define FL_NEOPIXELBUS_TEST_ESP32_CHANNELS 1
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

void resetTestState() {
    resetFakeRmtState();
    fl::detail::neoPixelBusEsp32ChannelMask() = 0;
}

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

    // Verify method selector maps 800 kHz vs 400 kHz to the matching NeoPixelBus method
    using Method800 = fl::NeoPixelBusMethodSelector<5, fl::TIMING_WS2812_800KHZ>::DefaultMethod;
    using Method400 = fl::NeoPixelBusMethodSelector<6, fl::TIMING_WS2811_400KHZ>::DefaultMethod;
    FL_CHECK_EQ(Method800::kKbps, 800u);
    FL_CHECK_EQ(Method400::kKbps, 400u);
}

FL_TEST_CASE("NeoPixelBusClocklessController preserves single color-order permutation on wire") {
    resetTestState();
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
    resetTestState();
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
    FL_CHECK_EQ(fakeRmtState().collisionCount, 0);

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

FL_TEST_CASE("NeoPixelBusClocklessController allocates distinct ESP32 RMT channels per strip") {
    resetTestState();
    CRGB leds[2] = {CRGB::Red, CRGB::Blue};

    {
        InspectableNeoPixelBusController<5, fl::TIMING_WS2812_800KHZ, GRB> strip0;
        InspectableNeoPixelBusController<18, fl::TIMING_WS2812_800KHZ, GRB> strip1;
        InspectableNeoPixelBusController<19, fl::TIMING_WS2811_400KHZ, RGB> strip2;
        InspectableNeoPixelBusController<21, fl::TIMING_WS2812_800KHZ, GRB> strip3;
        InspectableNeoPixelBusController<22, fl::TIMING_WS2812_800KHZ, GRB> overflowStrip;

        strip0.init();
        strip1.init();
        strip2.init();
        strip3.init();
        overflowStrip.init();

        FL_REQUIRE(strip0.isInitialized());
        FL_REQUIRE(strip1.isInitialized());
        FL_REQUIRE(strip2.isInitialized());
        FL_REQUIRE(strip3.isInitialized());
        // 5th strip exceeds NeoBusChannel_COUNT (4): must refuse init cleanly
        FL_CHECK_FALSE(overflowStrip.isInitialized());

        FL_CHECK_EQ(strip0.getPixelBus()->channel(), NeoBusChannel0);
        FL_CHECK_EQ(strip1.getPixelBus()->channel(), NeoBusChannel1);
        FL_CHECK_EQ(strip2.getPixelBus()->channel(), NeoBusChannel2);
        FL_CHECK_EQ(strip3.getPixelBus()->channel(), NeoBusChannel3);
        FL_CHECK_EQ(fakeRmtState().collisionCount, 0);

        // Both strips resize and transmit concurrently without colliding on RMT0
        PixelController<GRB> p0(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
        PixelController<GRB> p1(leds, 2, ColorAdjustment::noAdjustment(), DISABLE_DITHER);
        strip0.showPixels(p0);
        strip1.showPixels(p1);
        FL_CHECK_EQ(fakeRmtState().collisionCount, 0);
        FL_CHECK_EQ(fakeRmtState().showCount, 2);
    }

    // All 4 channels must be released when controllers are destroyed
    FL_CHECK_EQ(fl::detail::neoPixelBusEsp32ChannelMask(), 0u);
    FL_CHECK_EQ(fakeRmtState().installedMask, 0u);

    // Subsequent controller reuses channel 0 cleanly
    InspectableNeoPixelBusController<5, fl::TIMING_WS2812_800KHZ, GRB> reused;
    reused.init();
    FL_REQUIRE(reused.isInitialized());
    FL_CHECK_EQ(reused.getPixelBus()->channel(), NeoBusChannel0);
    FL_CHECK_EQ(fakeRmtState().collisionCount, 0);
}
