/// @file channel_typed.cpp
/// @brief Compile-time bus/chipset enforcement tests.

#include "FastLED.h"

#include "fl/channels/bus.h"
#include "fl/channels/bus_traits.h"
#include "fl/channels/channel.h"
#include "fl/channels/channel_events.h"
#include "fl/channels/channel_typed.h"
#include "fl/channels/config.h"
#include "fl/channels/data.h"
#include "fl/channels/manager.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/gfx/crgb.h"
#include "fl/stl/static_assert.h"
#include "platforms/shared/bitbang/bus_traits.h"
#include "test.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

FL_STATIC_ASSERT(
    fl::BusSupports<fl::Bus::BIT_BANG, fl::ClocklessChipset>::value,
    "BIT_BANG bus must support ClocklessChipset");

FL_STATIC_ASSERT(
    fl::BusSupports<fl::Bus::BIT_BANG, fl::SpiChipsetConfig>::value,
    "BIT_BANG bus must support SpiChipsetConfig");

FL_STATIC_ASSERT(
    fl::DefaultBus<fl::ClocklessChipset>::value == fl::Bus::BIT_BANG,
    "Host platform default clockless bus must be BIT_BANG");

FL_STATIC_ASSERT(
    fl::TypedChannel<fl::Bus::AUTO, fl::ClocklessChipset>::kBus == fl::Bus::BIT_BANG,
    "TypedChannel<Bus::AUTO, ClocklessChipset>::kBus must resolve to the host default");

FL_STATIC_ASSERT(
    fl::TypedChannel<fl::Bus::BIT_BANG, fl::ClocklessChipset>::kBus == fl::Bus::BIT_BANG,
    "Explicit Bus argument must be preserved");

FL_TEST_CASE("ChannelConfigOf<ClocklessChipset> implicit conversion to ChannelConfig") {
    CRGB workspace[4];
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::ClocklessChipset clockless(4, timing);

    fl::ChannelConfigOf<fl::ClocklessChipset> typed{
        clockless, fl::span<CRGB>(workspace, 4), GRB};

    fl::ChannelConfig erased = typed;
    FL_CHECK(erased.isClockless());
    FL_CHECK_FALSE(erased.isSpi());
    FL_CHECK(erased.getDataPin() == 4);
    FL_CHECK(erased.rgb_order == GRB);
    FL_CHECK(erased.mLeds.size() == 4u);
}

FL_TEST_CASE("TypedChannel<Bus::AUTO, ClocklessChipset>::create resolves to host default") {
    CRGB workspace[2];
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::ChannelConfigOf<fl::ClocklessChipset> cfg{
        fl::ClocklessChipset(7, timing),
        fl::span<CRGB>(workspace, 2),
        RGB};

    auto channel = fl::TypedChannel<fl::Bus::AUTO, fl::ClocklessChipset>::create(cfg);
    FL_REQUIRE(channel != nullptr);
    FL_CHECK(channel->getPin() == 7);
    FL_CHECK(channel->isClockless());
}

FL_TEST_CASE("TypedChannel<Bus::BIT_BANG, ClocklessChipset>::create binds BIT_BANG") {
    auto& manager = fl::ChannelManager::instance();
    manager.clearAllDrivers();
    CRGB workspace[3];
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::ChannelConfigOf<fl::ClocklessChipset> cfg{
        fl::ClocklessChipset(8, timing),
        fl::span<CRGB>(workspace, 3),
        RGB};

    auto channel = fl::TypedChannel<fl::Bus::BIT_BANG, fl::ClocklessChipset>::create(cfg);
    FL_REQUIRE(channel != nullptr);
    FL_CHECK(channel->isClockless());
    FL_CHECK(channel->getPin() == 8);
    FL_CHECK(manager.getDriverByName(fl::string::from_literal("BIT_BANG")) != nullptr);

    channel->removeFromDrawList();
}

FL_TEST_CASE("runtime FastLED.add(cfg) with cfg.options.mBus = Bus::BIT_BANG") {
    CRGB workspace[5];
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::ChannelConfigOf<fl::ClocklessChipset> typed_cfg{
        fl::ClocklessChipset(2, timing),
        fl::span<CRGB>(workspace, 5),
        RGB};

    fl::ChannelConfig erased = typed_cfg.toErased();
    erased.options.mBus = fl::Bus::BIT_BANG;
    auto channel = FastLED.add(erased);
    FL_REQUIRE(channel != nullptr);
    FL_CHECK(channel->isClockless());
    FL_CHECK(channel->getPin() == 2);

    channel->removeFromDrawList();
}

FL_TEST_CASE("Channel applyConfig rejects a chipset with other datasheet limits") {
    CRGB original[1] = {CRGB::Red};
    CRGB replacement[2] = {CRGB::Blue, CRGB::Green};
    // Same T1/T2/T3; only the wave3 permission differs.
    fl::ChannelConfig config(fl::ClocklessChipset(9, fl::makeTimingConfig<fl::TIMING_WS2813>()),
                             fl::span<CRGB>(original, 1), RGB);
    auto channel = fl::TypedChannel<fl::Bus::BIT_BANG, fl::ClocklessChipset>::create(config);
    FL_REQUIRE_TRUE(channel != nullptr);

    channel->applyConfig(fl::ChannelConfig(
        fl::ClocklessChipset(9, fl::makeTimingConfig<fl::TIMING_WS2814>()),
        fl::span<CRGB>(replacement, 2), BGR));
    FL_CHECK_EQ(channel->leds().data(), original);
    FL_CHECK_EQ(channel->getRgbOrder(), RGB);
    channel->removeFromDrawList();
}

FL_TEST_CASE("Channel applyConfig rejects conflicting encoder without changing settings") {
    CRGB original[1] = {CRGB::Red};
    CRGB replacement[2] = {CRGB::Blue, CRGB::Green};
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::ClocklessChipset chipset(9, timing);
    fl::ChannelConfig config(chipset, fl::span<CRGB>(original, 1), RGB);
    auto channel = fl::TypedChannel<fl::Bus::BIT_BANG, fl::ClocklessChipset>::create(config);
    FL_REQUIRE_TRUE(channel != nullptr);

    fl::ClocklessChipset conflicting(9, timing,
        fl::ClocklessEncoder::CLOCKLESS_ENCODER_UCS7604_8BIT);
    fl::ChannelConfig replacementConfig(conflicting, fl::span<CRGB>(replacement, 2), BGR);
    channel->applyConfig(replacementConfig);

    FL_CHECK_EQ(channel->leds().data(), original);
    FL_CHECK_EQ(channel->size(), 1);
    FL_CHECK_EQ(channel->getRgbOrder(), RGB);
    FL_CHECK_EQ(channel->getChipset().ptr<fl::ClocklessChipset>()->encoder,
                fl::ClocklessEncoder::CLOCKLESS_ENCODER_WS2812);

    fl::vector<u8> encoded;
    auto& events = fl::ChannelEvents::instance();
    int listener = events.onChannelDataEncoded.add(
        [&](const fl::IChannel& source, const fl::ChannelData& data) {
            if (&source == channel.get()) {
                for (u8 byte : data.getData()) {
                    encoded.push_back(byte);
                }
            }
        });
    FastLED.add(channel);
    FastLED.show();
    FastLED.remove(channel);
    events.onChannelDataEncoded.remove(listener);
    FL_REQUIRE_EQ(encoded.size(), 3u);
    FL_CHECK_GT(encoded[0], 0);
    FL_CHECK_EQ(encoded[1], 0);
    FL_CHECK_EQ(encoded[2], 0);
}

FL_TEST_CASE("Typed channel keeps its bus across default reconfiguration") {
    CRGB original[1] = {CRGB::Red};
    CRGB updated[1] = {CRGB::Blue};
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::ClocklessChipset chipset(9, timing);
    fl::ChannelConfig config(chipset, fl::span<CRGB>(original, 1), RGB);
    auto channel = fl::TypedChannel<fl::Bus::BIT_BANG, fl::ClocklessChipset>::create(config);
    FL_REQUIRE_TRUE(channel != nullptr);

    fl::ChannelConfig defaults(chipset, fl::span<CRGB>(updated, 1), RGB);
    channel->applyConfig(defaults);
    FL_CHECK_EQ(channel->leds().data(), updated);

    // An explicit repeat of the original binding must remain valid.
    config.options.mBus = fl::Bus::BIT_BANG;
    channel->applyConfig(config);
    FL_CHECK_EQ(channel->leds().data(), original);

    // A conflicting explicit binding must not modify even unrelated fields.
    defaults.options.mBus = fl::Bus::RMT;
    defaults.rgb_order = BGR;
    channel->applyConfig(defaults);
    FL_CHECK_EQ(channel->leds().data(), original);
    FL_CHECK_EQ(channel->getRgbOrder(), RGB);

    defaults.options.mBus = fl::Bus::BIT_BANG;
    defaults.options.mBusWhich = 1;
    channel->applyConfig(defaults);
    FL_CHECK_EQ(channel->leds().data(), original);
    FL_CHECK_EQ(channel->getRgbOrder(), RGB);
}

FL_TEST_CASE("ChannelConfig RGBW settings encode four bytes per pixel") {
    CRGB workspace[2] = {CRGB::Red, CRGB::Blue};
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::ChannelOptions options;
    options.mBus = fl::Bus::BIT_BANG;
    options.mWhiteCfg = fl::RgbwDefault::value();

    fl::enableDrivers<fl::Bus::BIT_BANG>();
    fl::ChannelConfig config(fl::ClocklessChipset(9, timing),
                             fl::span<CRGB>(workspace, 2), RGB, options);
    auto channel = fl::Channel::create(config);
    FL_REQUIRE(channel != nullptr);

    bool encoded = false;
    fl::ChannelPixelFormat pixelFormat = fl::ChannelPixelFormat::RGB;
    size_t encodedBytes = 0;
    auto& events = fl::ChannelEvents::instance();
    int listenerId = events.onChannelDataEncoded.add(
        [&](const fl::IChannel& source, const fl::ChannelData& data) {
            if (&source == channel.get()) {
                encoded = true;
                pixelFormat = data.getPixelFormat();
                encodedBytes = data.getData().size();
            }
        });

    FastLED.add(channel);
    FastLED.show();
    FastLED.remove(channel);
    events.onChannelDataEncoded.remove(listenerId);

    FL_REQUIRE(encoded);
    FL_CHECK_EQ(pixelFormat, fl::ChannelPixelFormat::RGBW);
    FL_CHECK_EQ(encodedBytes, 8u);
}

FL_TEST_CASE("CLEDController RGBW setter reaches Channel encoding") {
    CRGB workspace[2] = {CRGB::Red, CRGB::Blue};
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::ChannelOptions options;
    options.mBus = fl::Bus::BIT_BANG;

    fl::enableDrivers<fl::Bus::BIT_BANG>();
    fl::ChannelConfig config(fl::ClocklessChipset(10, timing),
                             fl::span<CRGB>(workspace, 2), RGB, options);
    auto channel = fl::Channel::create(config);
    FL_REQUIRE(channel != nullptr);

    fl::CLEDController& controller = *channel;
    controller.setRgbw(fl::RgbwDefault::value());
    FL_REQUIRE(controller.getRgbw().active());

    bool encoded = false;
    fl::ChannelPixelFormat pixelFormat = fl::ChannelPixelFormat::RGB;
    size_t encodedBytes = 0;
    auto& events = fl::ChannelEvents::instance();
    int listenerId = events.onChannelDataEncoded.add(
        [&](const fl::IChannel& source, const fl::ChannelData& data) {
            if (&source == channel.get()) {
                encoded = true;
                pixelFormat = data.getPixelFormat();
                encodedBytes = data.getData().size();
            }
        });

    FastLED.add(channel);
    FastLED.show();
    FastLED.remove(channel);
    events.onChannelDataEncoded.remove(listenerId);

    FL_REQUIRE(encoded);
    FL_CHECK_EQ(pixelFormat, fl::ChannelPixelFormat::RGBW);
    FL_CHECK_EQ(encodedBytes, 8u);
}

FL_STATIC_ASSERT(
    !fl::BusSupports<fl::Bus::RMT, fl::SpiChipsetConfig>::value,
    "RMT + SpiChipsetConfig must fail the BusSupports predicate on host");

}  // FL_TEST_FILE
