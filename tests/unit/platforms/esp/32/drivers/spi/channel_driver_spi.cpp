/// @file channel_driver_spi.cpp
/// @brief Tests for ChannelEngineSpi on the host, using SpiPeripheralMock
///
/// Tests the canHandle() predicate in ChannelEngineSpi to ensure correct routing:
/// - Accept clockless chipsets (WS2812, SK6812, etc.)
/// - Reject true SPI chipsets (APA102, SK9822, etc.)
///
/// This is critical for preventing routing conflicts with SpiChannelEngineAdapter.
///
/// Also covers the FastLED#4907 rebuild: an idle channel whose pin was
/// rerouted must release its device and host and re-initialize the bus.

#include "test.h"
#include "FastLED.h"
#include "fl/channels/data.h"
#include "fl/channels/config.h"
#include "fl/channels/manager.h"
#include "fl/chipsets/spi.h"
#include "fl/chipsets/led_timing.h"
#include "fl/stl/vector.h"
#include "platforms/esp/32/drivers/spi/channel_driver_spi.h"
#include "platforms/shared/mock/esp/32/drivers/spi_peripheral_mock.h"
#include "test_malloc_budget.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;

namespace {

/// @brief Create SPI channel data (APA102, SK9822, etc.)
ChannelDataPtr createSpiChannelData(int dataPin = 5, int clockPin = 18) {
    SpiEncoder encoder = SpiEncoder::apa102();
    SpiChipsetConfig spiConfig{dataPin, clockPin, encoder};
    fl::vector_psram<uint8_t> data = {0x00, 0xFF, 0xAA, 0x55};
    return ChannelData::create(spiConfig, fl::move(data));
}

/// @brief Create clockless channel data (WS2812, SK6812, etc.)
ChannelDataPtr createClocklessChannelData(int pin = 5) {
    auto timing = makeTimingConfig<TIMING_WS2812_800KHZ>();
    fl::vector_psram<uint8_t> data = {0xFF, 0x00, 0xAA};
    return ChannelData::create(pin, timing, fl::move(data));
}

/// @brief Transmit one frame and drive the mock until the driver is READY
void showFrame(ChannelEngineSpi& driver, detail::SpiPeripheralMock& mock, int pin) {
    driver.enqueue(createClocklessChannelData(pin));
    driver.show();
    for (int i = 0; i < 100 && driver.poll() != IChannelDriver::DriverState::READY; ++i) {
        mock.simulateTransactionComplete();
    }
    FL_REQUIRE(driver.poll() == IChannelDriver::DriverState::READY);
}

/// @brief Clockless channel data of `leds` pixels in the given format
ChannelDataPtr createStrip(size_t leds, ChannelPixelFormat format = ChannelPixelFormat::RGB) {
    const size_t bytes = leds * channelPixelFormatBytesPerPixel(format);
    return ChannelData::create(5, makeTimingConfig<TIMING_WS2812_800KHZ>(),
                               fl::vector_psram<uint8_t>(bytes, 0xAA), format);
}

/// @brief Registered driver that counts the strips it is given
class CountingDriver : public IChannelDriver {
public:
    explicit CountingDriver(const char* name) : mName(name) {}
    bool canHandle(const ChannelDataPtr&) const override { return true; }
    void enqueue(ChannelDataPtr) override { ++strips; }
    void show() override {}
    DriverState poll() override { return DriverState::READY; }
    fl::string getName() const override { return mName; }
    Capabilities getCapabilities() const override { return Capabilities(true, false); }
    int strips = 0;

private:
    fl::string mName;
};

} // anonymous namespace

// On ESP32-C6 the second DMA chunk of a frame starts at least 0.6 ms late,
// which resets the strip, so a frame must fit in one 16 KB chunk (#2304).
FL_TEST_CASE("ChannelEngineSpi - one-chunk mode sends only strips that fit in one DMA transfer") {
    struct Case { size_t leds; ChannelPixelFormat format; bool sent; };
    auto& mock = detail::SpiPeripheralMock::instance();
    // The strip stays dark, so the message must be an error: Arduino builds
    // print nothing below that by default. It is printed once per run, so this
    // must stay the first test that refuses a strip.
    fl::string log;
    fl::inject_println_handler([&log](const char* line) { log += line; log += "\n"; });
    for (const Case& c : {Case{682, ChannelPixelFormat::RGB, true},
                          Case{683, ChannelPixelFormat::RGB, false},
                          Case{512, ChannelPixelFormat::RGBW, true},
                          Case{513, ChannelPixelFormat::RGBW, false},
                          Case{409, ChannelPixelFormat::RGBWW, true},
                          Case{410, ChannelPixelFormat::RGBWW, false}}) {
        mock.reset();
        ChannelEngineSpi driver(mock, true);
        auto strip = createStrip(c.leds, c.format);
        driver.enqueue(strip);
        driver.show();
        FL_CHECK_EQ(mock.getTransactionCount(), c.sent ? 1u : 0u);
        FL_CHECK_EQ(strip->isInUse(), c.sent);
        for (int i = 0; i < 100 && driver.poll() != IChannelDriver::DriverState::READY; ++i) {
            mock.simulateTransactionComplete();
        }
        FL_CHECK_EQ(mock.getTransactionCount(), c.sent ? 1u : 0u);
        // A refused strip does not block the next one.
        showFrame(driver, mock, 5);
    }
    fl::clear_println_handler();
    const auto first = log.find("ERROR: SPI: the strip on pin");
    FL_CHECK(first != fl::string::npos);
    FL_CHECK(log.find("ERROR: SPI: the strip on pin", first + 1) == fl::string::npos);
    // Not FastLED.enable<fl::Bus::RMT>(): addLeds() never constructs that driver.
    FL_CHECK(log.find("Fix: leave fl::Bus::SPI out of the sketch or replace it with "
                      "fl::Bus::RMT") != fl::string::npos);
    FL_CHECK(log.find("enable<") == fl::string::npos);
    mock.reset();
}

FL_TEST_CASE("ChannelEngineSpi - without one-chunk mode a long strip is still sent in chunks") {
    auto& mock = detail::SpiPeripheralMock::instance();
    mock.reset();
    {
        ChannelEngineSpi driver(mock);
        driver.enqueue(createStrip(683));
        driver.show();
        FL_CHECK_EQ(mock.getTransactionCount(), 2u);
        for (int i = 0; i < 100 && driver.poll() != IChannelDriver::DriverState::READY; ++i) {
            mock.simulateTransactionComplete();
        }
    }
    mock.reset();
}

FL_TEST_CASE("ChannelEngineSpi - a strip too long for one chunk goes to RMT or nowhere") {
    auto& mock = detail::SpiPeripheralMock::instance();
    mock.reset();
    {
        auto& manager = ChannelManager::registry();
        ChannelEngineSpi spi(mock, true);
        // PARLIO may leave gaps in long strips as well (#5803).
        auto parlio = fl::make_shared<CountingDriver>("PARLIO");
        auto rmt = fl::make_shared<CountingDriver>("RMT");
        manager.addDriver(9902, parlio);

        // RMT is not registered.
        spi.enqueue(createStrip(683));
        FL_CHECK_EQ(parlio->strips, 0);

        manager.addDriver(9901, rmt);
        spi.enqueue(createStrip(683));
        spi.enqueue(createStrip(682));
        FL_CHECK_EQ(rmt->strips, 1);

        manager.setDriverEnabled("RMT", false);
        spi.enqueue(createStrip(683));
        FL_CHECK_EQ(rmt->strips, 1);
        FL_CHECK_EQ(parlio->strips, 0);

        // Only the strip that fits was left for SPI to send.
        spi.show();
        for (int i = 0; i < 100 && spi.poll() != IChannelDriver::DriverState::READY; ++i) {
            mock.simulateTransactionComplete();
        }
        FL_CHECK_EQ(mock.getTransactionCount(), 1u);

        manager.removeDriver(rmt);
        manager.removeDriver(parlio);
    }
    mock.reset();
}

FL_TEST_CASE("ChannelEngineSpi - idle channel rebuilds its bus after a pin reroute (#4907)") {
    auto& mock = detail::SpiPeripheralMock::instance();
    mock.reset();
    {
        ChannelEngineSpi driver(mock);

        // Frame 1 creates the channel: one bus on pin 5, with a device.
        showFrame(driver, mock, 5);
        FL_CHECK_EQ(mock.getBusInitializeCount(), 1u);
        FL_CHECK_EQ(mock.getBusConfig().mosi_pin, 5);
        FL_CHECK_EQ(mock.getTransactionCount(), 1u);

        // Frame 2, routing unchanged: the idle channel reuses its bus.
        showFrame(driver, mock, 5);
        FL_CHECK_EQ(mock.getBusInitializeCount(), 1u);
        FL_CHECK_EQ(mock.getDeviceRemoveCount(), 0u);
        FL_CHECK_EQ(mock.getBusFreeCount(), 0u);

        // Another driver takes pin 5 while the channel is idle.
        mock.simulatePinReroute(5);

        // Frame 3: release the old device and host, then re-initialize.
        showFrame(driver, mock, 5);
        FL_CHECK_EQ(mock.getDeviceRemoveCount(), 1u);
        FL_CHECK_EQ(mock.getBusFreeCount(), 1u);
        FL_CHECK_EQ(mock.getBusInitializeCount(), 2u);
        FL_CHECK_EQ(mock.getBusConfig().mosi_pin, 5);
        FL_CHECK_TRUE(mock.hasDevice());
        FL_CHECK_EQ(mock.getTransactionCount(), 3u);
    }
    // The destructor releases the device and the bus.
    FL_CHECK_FALSE(mock.hasDevice());
    FL_CHECK_FALSE(mock.isInitialized());
    mock.reset();
}

FL_TEST_CASE("ChannelEngineSpi - show timeout preserves the in-flight pipeline") {
    auto& mock = detail::SpiPeripheralMock::instance();
    mock.reset();
    ChannelEngineSpi driver(mock);

    auto active = createClocklessChannelData(5);
    driver.enqueue(active);
    driver.show();
    FL_CHECK(active->isInUse());

    auto dropped = createClocklessChannelData(6);
    driver.enqueue(dropped);
    driver.show();
    FL_CHECK_EQ(mock.getTransactionCount(), 1u);
    FL_CHECK(active->isInUse());
    FL_CHECK_FALSE(dropped->isInUse());

    for (int i = 0; i < 100 && driver.poll() != IChannelDriver::DriverState::READY; ++i) {
        mock.simulateTransactionComplete();
    }
    FL_CHECK(driver.poll() == IChannelDriver::DriverState::READY);
    FL_CHECK_FALSE(active->isInUse());

    showFrame(driver, mock, 5);
    FL_CHECK_EQ(mock.getTransactionCount(), 2u);
    FL_CHECK_FALSE(dropped->isInUse());
}

FL_TEST_CASE("ChannelEngineSpi - canHandle accepts WS2812 (clockless)") {
    ChannelEngineSpi driver;

    auto data = createClocklessChannelData(5);
    CHECK_TRUE(driver.canHandle(data));
}

FL_TEST_CASE("ChannelEngineSpi - canHandle accepts SK6812 (clockless)") {
    ChannelEngineSpi driver;

    auto timing = makeTimingConfig<TIMING_SK6812>();
    fl::vector_psram<uint8_t> channelData = {0xFF, 0x00, 0xAA};
    auto data = ChannelData::create(5, timing, fl::move(channelData));

    CHECK_TRUE(driver.canHandle(data));
}

FL_TEST_CASE("ChannelEngineSpi - canHandle rejects APA102 (true SPI)") {
    ChannelEngineSpi driver;

    auto data = createSpiChannelData(5, 18);
    FL_CHECK_FALSE(driver.canHandle(data));
}

FL_TEST_CASE("ChannelEngineSpi - canHandle rejects SK9822 (true SPI)") {
    ChannelEngineSpi driver;

    SpiEncoder encoder = SpiEncoder::sk9822();
    SpiChipsetConfig spiConfig{5, 18, encoder};
    fl::vector_psram<uint8_t> channelData = {0x00, 0xFF};
    auto data = ChannelData::create(spiConfig, fl::move(channelData));

    FL_CHECK_FALSE(driver.canHandle(data));
}

FL_TEST_CASE("ChannelEngineSpi - canHandle rejects null channel data") {
    ChannelEngineSpi driver;

    FL_CHECK_FALSE(driver.canHandle(nullptr));
}

FL_TEST_CASE("ChannelEngineSpi - Routing architecture validation") {
    // This test validates the critical routing distinction:
    //
    // ChannelEngineSpi (this driver):
    //   - Implements CLOCKLESS protocols (WS2812, SK6812) using SPI hardware
    //   - Uses SPI clock internally for timing, NOT connected to LEDs
    //   - Accept: !data->isSpi() (clockless chipsets)
    //   - Reject: data->isSpi() (true SPI chipsets)
    //
    // SpiChannelEngineAdapter (hardware SPI):
    //   - Implements TRUE SPI protocols (APA102, SK9822)
    //   - Uses SPI clock physically connected to LEDs
    //   - Accept: data->isSpi() (true SPI chipsets)
    //   - Reject: !data->isSpi() (clockless chipsets)
    //
    // Correct routing:
    //   APA102 → SpiChannelEngineAdapter (priority 5-9)
    //   WS2812 → ChannelEngineSpi (priority 2)

    ChannelEngineSpi driver;

    // Clockless data should be accepted
    auto clocklessData = createClocklessChannelData(5);
    CHECK_TRUE(driver.canHandle(clocklessData));
    FL_CHECK_FALSE(clocklessData->isSpi());

    // True SPI data should be rejected
    auto spiData = createSpiChannelData(5, 18);
    FL_CHECK_FALSE(driver.canHandle(spiData));
    CHECK_TRUE(spiData->isSpi());
}


FL_TEST_CASE("ChannelEngineSpi - a frame it cannot group is dropped, not half sent #5941") {
    auto &mock = detail::SpiPeripheralMock::instance();
    mock.reset();
    {
        ChannelEngineSpi driver(mock);
        showFrame(driver, mock, 5);
        int dropped = 0;
        bool complete = false;
        for (int allowed = 0; allowed < 64 && !complete; ++allowed) {
            auto data = createClocklessChannelData(5);
            const size_t sent = mock.getTransactionCount();
            driver.enqueue(data);
            bool refused;
            {
                fl_test::MallocBudget budget(allowed);
                driver.show();
                refused = budget.refused();
            }
            for (int i = 0; i < 100 && driver.poll() != IChannelDriver::DriverState::READY; ++i) {
                mock.simulateTransactionComplete();
            }
            FL_REQUIRE(driver.poll() == IChannelDriver::DriverState::READY);
            FL_CHECK_FALSE(data->isInUse());
            if (mock.getTransactionCount() == sent) ++dropped;
            complete = !refused;
        }
        FL_CHECK(complete);
        FL_CHECK_GT(dropped, 0);
        const size_t sent = mock.getTransactionCount();
        showFrame(driver, mock, 5);  // recovers
        FL_CHECK_EQ(mock.getTransactionCount(), sent + 1);
    }
    mock.reset();
}

FL_TEST_CASE("ChannelEngineSpi - a refused lane configuration leaves the pin single-lane #5941") {
    auto &mock = detail::SpiPeripheralMock::instance();
    mock.reset();
    {
        ChannelEngineSpi driver(mock);
        {
            fl_test::MallocBudget deny;
            driver.configureMultiLanePins(MultiLanePinConfig(5, 19));
        }
        showFrame(driver, mock, 5);
        // The bus carries MOSI only, so the lane count shows in the flags.
        FL_REQUIRE_GT(mock.getTransactionHistory().size(), 0u);
        FL_CHECK_EQ(mock.getTransactionHistory().back().flags, 0u);
    }
    mock.reset();
    {
        ChannelEngineSpi driver(mock);
        driver.configureMultiLanePins(MultiLanePinConfig(5, 19));
        showFrame(driver, mock, 5);
        FL_REQUIRE_GT(mock.getTransactionHistory().size(), 0u);
        FL_CHECK_EQ(mock.getTransactionHistory().back().flags,
                    static_cast<fl::u32>(detail::kSpiTransModeDio));
    }
    mock.reset();
}

} // FL_TEST_FILE
