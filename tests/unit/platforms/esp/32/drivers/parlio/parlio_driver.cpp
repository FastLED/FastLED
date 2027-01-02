// ok standalone
/// @file parlio_driver.cpp
/// @brief Comprehensive unit tests for PARLIO driver subsystem
///
/// Tests cover:
/// - WS2812 PARLIO bit encoding (pure encoding, no mock)
/// - Chipset timing grouping and state machine
/// - Mock peripheral initialization, transmission, ISR, error injection
/// - DMA output capture and waveform validation
/// - SPI byte encoding and SPI-over-PARLIO integration
/// - Mode switching (clockless <-> SPI)
/// - Full ChannelDriverPARLIO API (enqueue/show/poll)
/// - Untransposition, bit packing modes
/// - ParlioBufferCalculator DMA buffer size math

#include "fl/stl/stdint.h"
#include "test.h"
#include "fl/stl/int.h"


#include "platforms/esp/32/drivers/parlio/parlio_peripheral_mock.h"
#include "platforms/esp/32/drivers/parlio/parlio_engine.h"
#include "platforms/esp/32/drivers/parlio/parlio_buffer_calc.h"
#include "platforms/esp/32/drivers/parlio/channel_driver_parlio.h"
#include "platforms/esp/32/drivers/parlio/iparlio_peripheral.h"
#include "fl/stl/cstddef.h"
#include "fl/stl/new.h"
#include "fl/channels/data.h"
#include "fl/channels/slim_bridge_controller.h"
#include "fl/channels/config.h"
#include "fl/channels/wave3.h"
#include "fl/channels/wave8.h"
#include "fl/channels/detail/wave3.h"
#include "fl/channels/detail/wave8.h"
#include "fl/chipsets/spi.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/chipsets/led_timing.h"
#include "fl/stl/span.h"
#include "fl/stl/allocator.h"
#include "fl/stl/vector.h"
#include "fl/stl/move.h"
#include "fl/stl/map.h"
#include "fl/stl/cstdio.h"
#include "fl/stl/string.h"
#include "fl/log/log.h"

FL_TEST_FILE(FL_FILEPATH) {



using namespace fl;

//=============================================================================
// WS2812 PARLIO Encoding (pure math, no mock needed)
//=============================================================================

namespace {

/// @brief Encode a single LED byte (0x00-0xFF) into 32-bit PARLIO waveform
/// @param byte LED color byte to encode (R, G, or B value)
/// @return 32-bit waveform for PARLIO transmission
///
/// WS2812 timing with PARLIO 4-tick encoding:
/// - Bit 0: 0b1000 (312.5ns high, 937.5ns low)
/// - Bit 1: 0b1110 (937.5ns high, 312.5ns low)
///
/// Each byte produces 8 x 4 = 32 bits of output.
/// MSB is transmitted first (standard WS2812 protocol).
static uint32_t encodeLedByte(uint8_t byte) {
    uint32_t result = 0;

    // Process each bit (MSB first)
    for (int i = 7; i >= 0; i--) {
        // Shift result to make room for 4 new bits
        result <<= 4;

        // Check bit value
        if (byte & (1 << i)) {
            // Bit is 1: encode as 0b1110 (hex: 0xE)
            result |= 0xE;
        } else {
            // Bit is 0: encode as 0b1000 (hex: 0x8)
            result |= 0x8;
        }
    }

    return result;
}

} // anonymous namespace

FL_TEST_CASE("WS2812 PARLIO encoding - all zeros") {
    uint32_t result = encodeLedByte(0x00);
    FL_CHECK_EQ(result, 0x88888888);
}

FL_TEST_CASE("WS2812 PARLIO encoding - all ones") {
    uint32_t result = encodeLedByte(0xFF);
    FL_CHECK_EQ(result, 0xEEEEEEEE);
}

FL_TEST_CASE("WS2812 PARLIO encoding - alternating pattern 0xAA") {
    uint32_t result = encodeLedByte(0xAA);
    FL_CHECK_EQ(result, 0xE8E8E8E8);
}

FL_TEST_CASE("WS2812 PARLIO encoding - alternating pattern 0x55") {
    uint32_t result = encodeLedByte(0x55);
    FL_CHECK_EQ(result, 0x8E8E8E8E);
}

FL_TEST_CASE("WS2812 PARLIO encoding - arbitrary value 0x0F") {
    uint32_t result = encodeLedByte(0x0F);
    FL_CHECK_EQ(result, 0x8888EEEE);
}

FL_TEST_CASE("WS2812 PARLIO encoding - arbitrary value 0xF0") {
    uint32_t result = encodeLedByte(0xF0);
    FL_CHECK_EQ(result, 0xEEEE8888);
}

FL_TEST_CASE("WS2812 PARLIO encoding - arbitrary value 0xC3") {
    uint32_t result = encodeLedByte(0xC3);
    FL_CHECK_EQ(result, 0xEE8888EE);
}

FL_TEST_CASE("WS2812 PARLIO encoding - single bit patterns") {
    FL_SUBCASE("Only MSB set (0x80)") {
        uint32_t result = encodeLedByte(0x80);
        FL_CHECK_EQ(result, 0xE8888888);
    }

    FL_SUBCASE("Only LSB set (0x01)") {
        uint32_t result = encodeLedByte(0x01);
        FL_CHECK_EQ(result, 0x8888888E);
    }

    FL_SUBCASE("Middle bit set (0x10)") {
        uint32_t result = encodeLedByte(0x10);
        FL_CHECK_EQ(result, 0x888E8888);
    }
}

//=============================================================================
// Mock-dependent tests (only run on stub platform)
//=============================================================================


using namespace fl::detail;

namespace {

/// @brief Helper to create WS2812B timing config
static ChipsetTimingConfig getWS2812Timing() {
    return ChipsetTimingConfig(350, 800, 450, 50, "WS2812B");
}

/// @brief Full reset of mock state (initialization + history)
static void resetMockFull() {
    auto& mock = ParlioPeripheralMock::instance();
    mock.reset();
}

/// @brief Light reset of mock (history only, keep initialization)
static void resetMockHistory() {
    auto& mock = ParlioPeripheralMock::instance();
    mock.clearTransmissionHistory();
    mock.setTransmitFailure(false);
    mock.setTransmitDelay(0);
}

/// @brief Wait for PARLIO driver to become READY (synchronous mock: instant)
static void waitForDriverReady(fl::IChannelDriver& driver, int maxPolls = 100) {
    for (int i = 0; i < maxPolls; i++) {
        auto state = driver.poll();
        if (state == fl::IChannelDriver::DriverState::READY) break;
    }
}

} // anonymous namespace

//=============================================================================
// Chipset Grouping
//=============================================================================

FL_TEST_CASE("ParlioEngine - single chipset type (all channels same timing)") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2, 4, 8};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_lanes = 4;
    size_t leds_per_lane = 5;
    size_t bytes_per_led = 3;
    size_t lane_stride = leds_per_lane * bytes_per_led;
    size_t total_bytes = num_lanes * lane_stride;

    bool init_ok = driver.initialize(num_lanes, pins, timing, leds_per_lane);
    FL_REQUIRE(init_ok);

    fl::vector<uint8_t> scratch(total_bytes);
    for (size_t i = 0; i < total_bytes; i++) {
        scratch[i] = static_cast<uint8_t>((i * 7) & 0xFF);
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, num_lanes, lane_stride);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_CHECK(history.size() > 0);
}

FL_TEST_CASE("ParlioEngine - chipset timing equality operator") {
    ChipsetTimingConfig ws2812_timing = getWS2812Timing();
    ChipsetTimingConfig ws2812_timing2(350, 800, 450, 50, "WS2812B_ALT");
    ChipsetTimingConfig sk6812_timing(300, 900, 600, 80, "SK6812");

    FL_CHECK(ws2812_timing == ws2812_timing2);
    FL_CHECK(!(ws2812_timing == sk6812_timing));
    FL_CHECK(ws2812_timing != sk6812_timing);
}

FL_TEST_CASE("ParlioEngine - READY state before transmission") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    bool init_ok = driver.initialize(1, pins, timing, 10);
    FL_REQUIRE(init_ok);

    ParlioEngineState state = driver.poll();
    FL_CHECK(state == ParlioEngineState::READY);
}

FL_TEST_CASE("ParlioEngine - document current single-timing constraint") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2};
    ChipsetTimingConfig timing_ws2812 = getWS2812Timing();

    size_t num_lanes = 2;
    size_t leds_per_lane = 5;
    size_t lane_stride = leds_per_lane * 3;
    size_t total_bytes = num_lanes * lane_stride;

    bool init_ok = driver.initialize(num_lanes, pins, timing_ws2812, leds_per_lane);
    FL_REQUIRE(init_ok);

    fl::vector<uint8_t> scratch(total_bytes);
    for (size_t i = 0; i < total_bytes; i++) {
        scratch[i] = static_cast<uint8_t>((i * 11) & 0xFF);
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, num_lanes, lane_stride);
    FL_REQUIRE(tx_ok);

    ParlioEngineState final_state = ParlioEngineState::ERROR;
    for (size_t i = 0; i < 200; i++) {
        ParlioEngineState state = driver.poll();
        if (state == ParlioEngineState::READY) {
            final_state = ParlioEngineState::READY;
            break;
        } else if (state == ParlioEngineState::ERROR) {
            final_state = ParlioEngineState::ERROR;
            break;
        }
    }
    FL_CHECK(final_state == ParlioEngineState::READY);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_CHECK(history.size() > 0);
}

//=============================================================================
// Mock Initialization
//=============================================================================

FL_TEST_CASE("ParlioEngine mock - basic initialization") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    bool success = driver.initialize(1, pins, timing, 10);
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.isInitialized());
    FL_CHECK(mock.getConfig().data_width == 1);
    FL_CHECK(mock.getConfig().gpio_pins[0] == 1);
    FL_CHECK(mock.getConfig().gpio_pins[1] == -1);
}

FL_TEST_CASE("ParlioEngine mock - two-lane initialization") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2};
    ChipsetTimingConfig timing = getWS2812Timing();

    bool success = driver.initialize(2, pins, timing, 100);
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.isInitialized());

    const auto& config = mock.getConfig();
    FL_CHECK(config.data_width == 2);
    FL_CHECK(config.gpio_pins[0] == 1);
    FL_CHECK(config.gpio_pins[1] == 2);
    FL_CHECK(config.gpio_pins[2] == -1);
}

FL_TEST_CASE("ParlioEngine mock - multi-lane initialization") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2, 4, 8};
    ChipsetTimingConfig timing = getWS2812Timing();

    bool success = driver.initialize(4, pins, timing, 100);
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.isInitialized());

    const auto& config = mock.getConfig();
    FL_CHECK(config.data_width == 4);
    FL_CHECK(config.gpio_pins[0] == 1);
    FL_CHECK(config.gpio_pins[1] == 2);
    FL_CHECK(config.gpio_pins[2] == 4);
    FL_CHECK(config.gpio_pins[3] == 8);
    FL_CHECK(config.gpio_pins[4] == -1);
}

// #5351: an unchanged pin set reuses the TX unit, but a changed pin set under
// the same width and timing must still reconfigure the peripheral.
FL_TEST_CASE("ParlioEngine mock - re-initialize applies new pins, keeps same pins") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();
    auto& mock = ParlioPeripheralMock::instance();
    ChipsetTimingConfig timing = getWS2812Timing();

    fl::vector<int> three_lanes = {1, 2, 4, -1};
    FL_REQUIRE(driver.initialize(4, three_lanes, timing, 100));
    FL_CHECK(mock.getConfig().gpio_pins[3] == -1);

    fl::vector<int> four_lanes = {1, 2, 4, 8};
    FL_REQUIRE(driver.initialize(4, four_lanes, timing, 100));
    FL_CHECK(mock.isInitialized());
    FL_CHECK(mock.getConfig().gpio_pins[3] == 8);

    FL_REQUIRE(driver.initialize(4, four_lanes, timing, 100));
    FL_CHECK(mock.isInitialized());
    FL_CHECK(mock.getConfig().gpio_pins[2] == 4);
    FL_CHECK(mock.getConfig().gpio_pins[3] == 8);
}

//=============================================================================
// Basic Transmission
//=============================================================================

FL_TEST_CASE("ParlioEngine mock - single LED transmission") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 1);

    uint8_t scratch[3] = {0xFF, 0x00, 0xAA};

    bool success = driver.beginTransmission(scratch, 3, 1, 3);
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.isEnabled());
    FL_CHECK(mock.getTransmitCount() > 0);

    const auto& history = mock.getTransmissionHistory();
    FL_CHECK(history.size() > 0);

    if (history.size() > 0) {
        FL_CHECK(history[0].bit_count > 0);
        FL_CHECK(history[0].buffer_copy.size() > 0);
    }
}

FL_TEST_CASE("ParlioEngine mock - multiple LEDs transmission") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_leds = 10;
    driver.initialize(1, pins, timing, num_leds);

    fl::vector<uint8_t> scratch(num_leds * 3);
    for (size_t i = 0; i < scratch.size(); i++) {
        scratch[i] = static_cast<uint8_t>(i & 0xFF);
    }

    bool success = driver.beginTransmission(scratch.data(), scratch.size(), 1, scratch.size());
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.getTransmitCount() > 0);

    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 200 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) {
            break;
        }
        if (state == ParlioEngineState::DRAINING) {
            delay(1);
        }
    }
    FL_CHECK(state == ParlioEngineState::READY);
}

FL_TEST_CASE("ParlioEngine mock - two-lane transmission") {
    auto& mock = ParlioPeripheralMock::instance();
    mock.clearTransmissionHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_leds = 10;
    size_t num_lanes = 2;

    bool init_result = driver.initialize(num_lanes, pins, timing, num_leds);
    FL_REQUIRE(init_result);

    fl::vector<uint8_t> scratch(num_leds * num_lanes * 3);
    for (size_t lane = 0; lane < num_lanes; lane++) {
        for (size_t led = 0; led < num_leds; led++) {
            size_t base_idx = lane * num_leds * 3 + led * 3;
            scratch[base_idx + 0] = static_cast<uint8_t>((lane * 100 + led) & 0xFF);
            scratch[base_idx + 1] = static_cast<uint8_t>((lane * 50 + led) & 0xFF);
            scratch[base_idx + 2] = static_cast<uint8_t>((lane * 25 + led) & 0xFF);
        }
    }

    size_t lane_stride = num_leds * 3;
    bool success = driver.beginTransmission(scratch.data(), scratch.size(), num_lanes, lane_stride);
    FL_CHECK(success);

    FL_CHECK(mock.getTransmitCount() > 0);

    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 200 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) {
            break;
        }
        if (state == ParlioEngineState::DRAINING) {
            delay(1);
        }
    }
    FL_CHECK(state == ParlioEngineState::READY);

    const auto& history = mock.getTransmissionHistory();
    FL_CHECK(history.size() > 0);

    if (history.size() > 0) {
        FL_CHECK(history[0].bit_count > 0);
        FL_CHECK(history[0].buffer_copy.size() > 0);
    }
}

//=============================================================================
// ISR Simulation
//=============================================================================

FL_TEST_CASE("ParlioEngine mock - ISR callback simulation") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 10);

    uint8_t scratch[30];
    for (size_t i = 0; i < 30; i++) {
        scratch[i] = static_cast<uint8_t>(i);
    }

    bool success = driver.beginTransmission(scratch, 30, 1, 30);
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    size_t initial_count = mock.getTransmitCount();
    FL_CHECK(initial_count > 0);

    ParlioEngineState state = driver.poll();
    FL_CHECK(state == ParlioEngineState::READY);
}

//=============================================================================
// Error Injection
//=============================================================================

FL_TEST_CASE("ParlioEngine mock - transmit failure injection") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 10);

    uint8_t scratch[30];

    auto& mock = ParlioPeripheralMock::instance();
    mock.setTransmitFailure(true);

    bool success = driver.beginTransmission(scratch, 30, 1, 30);
    FL_CHECK_FALSE(success);
    FL_CHECK(driver.poll() == ParlioEngineState::ERROR);

    mock.setTransmitFailure(false);
}

FL_TEST_CASE("ParlioEngine mock - failed drain prevents a new transmission") {
    resetMockFull();
    auto& driver = ParlioEngine::getInstance();
    auto& mock = ParlioPeripheralMock::instance();
    const fl::vector<int> pins = {1};
    const u8 frame[] = {0, 128, 255};
    FL_REQUIRE(driver.initialize(1, pins, getWS2812Timing(), 1));

    // The failed submission leaves the TX unit enabled, but software idle.
    mock.setTransmitFailure(true);
    const bool firstStarted = driver.beginTransmission(frame, sizeof(frame), 1, sizeof(frame));
    mock.setTransmitFailure(false);
    FL_REQUIRE_FALSE(firstStarted);
    FL_REQUIRE(driver.poll() == ParlioEngineState::ERROR);
    FL_CHECK_FALSE(driver.getDebugMetrics().mTransmissionActive);

    mock.setWaitFailure(true);
    const bool startedWhileUndrained =
        driver.beginTransmission(frame, sizeof(frame), 1, sizeof(frame));
    mock.setWaitFailure(false);
    FL_CHECK_FALSE(startedWhileUndrained);
    FL_CHECK(mock.getTransmissionHistory().empty());
    FL_CHECK(driver.poll() == ParlioEngineState::READY);

    FL_CHECK(driver.beginTransmission(frame, sizeof(frame), 1, sizeof(frame)));
    FL_CHECK_FALSE(mock.getTransmissionHistory().empty());
    FL_CHECK(driver.poll() == ParlioEngineState::READY);
}

//=============================================================================
// Ring Buffer Streaming
//=============================================================================

FL_TEST_CASE("ParlioEngine mock - large buffer streaming") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_leds = 500;
    driver.initialize(1, pins, timing, num_leds);

    fl::vector<uint8_t> scratch(num_leds * 3);
    for (size_t i = 0; i < scratch.size(); i++) {
        scratch[i] = static_cast<uint8_t>(i & 0xFF);
    }

    bool success = driver.beginTransmission(scratch.data(), scratch.size(), 1, scratch.size());
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.getTransmitCount() > 0);

    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 200 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) {
            break;
        }
        if (state == ParlioEngineState::DRAINING) {
            delay(1);
        }
    }
    FL_CHECK(state == ParlioEngineState::READY);
}

FL_TEST_CASE("ParlioEngine mock - multi-lane streaming") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2, 4, 8};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_leds = 200;
    size_t num_lanes = 4;
    driver.initialize(num_lanes, pins, timing, num_leds);

    fl::vector<uint8_t> scratch(num_leds * num_lanes * 3);
    for (size_t i = 0; i < scratch.size(); i++) {
        scratch[i] = static_cast<uint8_t>((i * 7 + 13) & 0xFF);
    }

    size_t lane_stride = num_leds * 3;
    bool success = driver.beginTransmission(
        scratch.data(),
        scratch.size(),
        num_lanes,
        lane_stride
    );
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.getTransmitCount() > 0);

    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 200 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) {
            break;
        }
        if (state == ParlioEngineState::DRAINING) {
            delay(1);
        }
    }
    FL_CHECK(state == ParlioEngineState::READY);
}

//=============================================================================
// State Inspection
//=============================================================================

FL_TEST_CASE("ParlioEngine mock - state inspection") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2};
    ChipsetTimingConfig timing = getWS2812Timing();

    auto& mock = ParlioPeripheralMock::instance();

    FL_CHECK_FALSE(mock.isInitialized());
    FL_CHECK_FALSE(mock.isEnabled());
    FL_CHECK_FALSE(mock.isTransmitting());
    FL_CHECK(mock.getTransmitCount() == 0);

    driver.initialize(2, pins, timing, 50);
    FL_CHECK(mock.isInitialized());
    FL_CHECK_FALSE(mock.isEnabled());

    fl::vector<uint8_t> scratch(50 * 2 * 3);
    driver.beginTransmission(scratch.data(), scratch.size(), 2, scratch.size());

    FL_CHECK(mock.isEnabled());
    FL_CHECK(mock.getTransmitCount() > 0);

    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 200 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) {
            break;
        }
        if (state == ParlioEngineState::DRAINING) {
            delay(1);
        }
    }
    FL_CHECK(state == ParlioEngineState::READY);
}

//=============================================================================
// Waveform Data Capture
//=============================================================================

FL_TEST_CASE("ParlioEngine mock - waveform data capture") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 3);

    uint8_t scratch[9] = {
        0xFF, 0x00, 0xAA,
        0x55, 0xF0, 0x0F,
        0xC3, 0x3C, 0x99
    };

    driver.beginTransmission(scratch, 9, 1, 9);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& first_tx = history[0];
    FL_CHECK(first_tx.bit_count > 0);
    FL_CHECK(first_tx.buffer_copy.size() > 0);
}

FL_TEST_CASE("ParlioEngine mock - transmission history clearing") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 5);

    uint8_t scratch[15] = {0};

    auto& mock = ParlioPeripheralMock::instance();

    driver.beginTransmission(scratch, 15, 1, 15);
    size_t count1 = mock.getTransmissionHistory().size();
    FL_CHECK(count1 > 0);

    mock.clearTransmissionHistory();
    FL_CHECK(mock.getTransmissionHistory().size() == 0);
    FL_CHECK(mock.getTransmitCount() == count1);

    driver.beginTransmission(scratch, 15, 1, 15);
    size_t count2 = mock.getTransmissionHistory().size();
    FL_CHECK(count2 > 0);
    FL_CHECK(mock.getTransmitCount() > count1);
}

//=============================================================================
// Edge Cases
//=============================================================================

FL_TEST_CASE("ParlioEngine mock - zero LEDs") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 1);

    uint8_t scratch[1] = {0};
    bool success = driver.beginTransmission(scratch, 0, 1, 0);
    (void)success;

    auto& mock = ParlioPeripheralMock::instance();
    (void)mock;
}

FL_TEST_CASE("ParlioEngine mock - maximum data width") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    ChipsetTimingConfig timing = getWS2812Timing();

    bool success = driver.initialize(16, pins, timing, 10);
    FL_CHECK(success);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.getConfig().data_width == 16);

    for (size_t i = 0; i < 16; i++) {
        FL_CHECK(mock.getConfig().gpio_pins[i] == static_cast<int>(i + 1));
    }
}

//=============================================================================
// Untransposition
//=============================================================================

FL_TEST_CASE("parlio_mock_untransposition") {
    ChipsetTiming timing;
    timing.T1 = 1;
    timing.T2 = 999;
    timing.T3 = 1;

    Wave8BitExpansionLut lut = buildWave8ExpansionLUT(timing);

    uint8_t lanes[2] = {0xff, 0x00};
    uint8_t transposed_output[2 * sizeof(Wave8Byte)];

    wave8Transpose_2(lanes, lut, transposed_output);

    for (int i = 0; i < 16; i++) {
        FL_REQUIRE(transposed_output[i] == 0xAA);
    }

    auto& mock = fl::detail::ParlioPeripheralMock::instance();
    mock.reset();

    fl::vector<int> pins = {1, 2};
    fl::detail::ParlioPeripheralConfig config(pins, 8000000, 4, 16, fl::detail::ParlioBitPackOrder::FL_PARLIO_MSB);
    FL_REQUIRE(mock.initialize(config));
    FL_REQUIRE(mock.enable());

    size_t bit_count = 16 * 8;
    FL_REQUIRE(mock.transmit(transposed_output, bit_count, 0));

    delay(5);

    fl::span<const uint8_t> pin1_data = mock.getTransmissionDataForPin(1);
    fl::span<const uint8_t> pin2_data = mock.getTransmissionDataForPin(2);

    FL_REQUIRE(pin1_data.size() == 8);
    FL_REQUIRE(pin2_data.size() == 8);

    // wave8Transpose_2() puts lanes[0] on the upper bit, which is the second pin.
    for (size_t i = 0; i < pin1_data.size(); i++) {
        FL_REQUIRE(pin1_data[i] == 0x00);
    }

    for (size_t i = 0; i < pin2_data.size(); i++) {
        FL_REQUIRE(pin2_data[i] == 0xFF);
    }
}

FL_TEST_CASE("parlio_mock_untransposition_complex_pattern") {
    ChipsetTiming timing;
    timing.T1 = 1;
    timing.T2 = 999;
    timing.T3 = 1;

    Wave8BitExpansionLut lut = buildWave8ExpansionLUT(timing);

    uint8_t lanes[2] = {0xAA, 0x55};
    uint8_t transposed_output[2 * sizeof(Wave8Byte)];

    wave8Transpose_2(lanes, lut, transposed_output);

    auto& mock = fl::detail::ParlioPeripheralMock::instance();
    mock.reset();

    fl::vector<int> pins = {1, 2};
    fl::detail::ParlioPeripheralConfig config(pins, 8000000, 4, 16, fl::detail::ParlioBitPackOrder::FL_PARLIO_MSB);
    FL_REQUIRE(mock.initialize(config));
    FL_REQUIRE(mock.enable());

    size_t bit_count = 16 * 8;
    FL_REQUIRE(mock.transmit(transposed_output, bit_count, 0));

    delay(5);

    fl::span<const uint8_t> pin1_data = mock.getTransmissionDataForPin(1);
    fl::span<const uint8_t> pin2_data = mock.getTransmissionDataForPin(2);

    FL_REQUIRE(pin1_data.size() == 8);
    FL_REQUIRE(pin2_data.size() == 8);

    uint8_t expected_pin1[8] = {0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF};
    for (size_t i = 0; i < pin1_data.size(); i++) {
        FL_REQUIRE(pin1_data[i] == expected_pin1[i]);
    }

    uint8_t expected_pin2[8] = {0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00};
    for (size_t i = 0; i < pin2_data.size(); i++) {
        FL_REQUIRE(pin2_data[i] == expected_pin2[i]);
    }
}

FL_TEST_CASE("parlio_mock_untransposition_with_span_api") {
    ChipsetTiming timing;
    timing.T1 = 1;
    timing.T2 = 999;
    timing.T3 = 1;

    Wave8BitExpansionLut lut = buildWave8ExpansionLUT(timing);

    uint8_t lanes[2] = {0xAA, 0x55};
    uint8_t transposed_output[2 * sizeof(Wave8Byte)];

    wave8Transpose_2(lanes, lut, transposed_output);

    fl::vector<int> pins = {10, 20};
    fl::span<const uint8_t> transposed_span(transposed_output, 16);
    fl::span<const int> pins_span(pins);

    fl::vector<fl::pair<int, fl::vector<uint8_t>>> result =
        fl::detail::ParlioPeripheralMock::untransposeParlioBitstream(transposed_span, pins_span);

    FL_REQUIRE(result.size() == 2);
    FL_REQUIRE(result[0].first == 10);
    FL_REQUIRE(result[1].first == 20);

    FL_REQUIRE(result[0].second.size() == 8);
    FL_REQUIRE(result[1].second.size() == 8);

    const uint8_t expected_pin10[8] = {0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF};
    const uint8_t expected_pin20[8] = {0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00, 0xFF, 0x00};

    auto& pair0 = result[0];
    auto& pair1 = result[1];
    FL_REQUIRE(pair0.first == 10);
    FL_REQUIRE(pair1.first == 20);
    for (size_t i = 0; i < pair0.second.size(); i++) {
        FL_REQUIRE(pair0.second[i] == expected_pin10[i]);
    }
    for (size_t i = 0; i < pair1.second.size(); i++) {
        FL_REQUIRE(pair1.second[i] == expected_pin20[i]);
    }

    #define INTERNAL_ARRAY_SIZE(a) (sizeof(a) / sizeof(a[0]));

    size_t expected_pin20_size = INTERNAL_ARRAY_SIZE(expected_pin20);
    for (size_t i = 0; i < pair1.second.size(); i++) {
        FL_REQUIRE_LE(i, expected_pin20_size);
        uint8_t val = expected_pin20[i];
        FL_REQUIRE(pair1.second[i] == val);
    }
}

FL_TEST_CASE("parlio_mock_untransposition_empty_inputs") {
    fl::vector<uint8_t> empty_data;
    fl::vector<int> pins = {1, 2};
    fl::span<const uint8_t> empty_span(empty_data);
    fl::span<const int> pins_span(pins);

    auto result = fl::detail::ParlioPeripheralMock::untransposeParlioBitstream(empty_span, pins_span);
    FL_REQUIRE(result.empty());

    fl::vector<uint8_t> data = {0xAA, 0x55};
    fl::vector<int> empty_pins;
    fl::span<const uint8_t> data_span(data);
    fl::span<const int> empty_pins_span(empty_pins);

    result = fl::detail::ParlioPeripheralMock::untransposeParlioBitstream(data_span, empty_pins_span);
    FL_REQUIRE(result.empty());
}

//=============================================================================
// LSB vs MSB Bit Packing Modes
//=============================================================================

FL_TEST_CASE("parlio_mock_lsb_packing") {
    auto& mock = fl::detail::ParlioPeripheralMock::instance();
    mock.reset();

    fl::vector<int> pins = {1, 2};
    fl::detail::ParlioPeripheralConfig config(pins, 8000000, 4, 2, fl::detail::ParlioBitPackOrder::FL_PARLIO_LSB);
    FL_REQUIRE(mock.initialize(config));
    FL_REQUIRE(mock.enable());

    uint8_t test_data[2] = {0xAA, 0x55};
    size_t bit_count = 2 * 8;

    FL_REQUIRE(mock.transmit(test_data, bit_count, 0));

    delay(5);

    FL_REQUIRE(mock.getConfig().packing == fl::detail::ParlioBitPackOrder::FL_PARLIO_LSB);

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() == 1);
    FL_REQUIRE(history[0].bit_count == 16);
}

FL_TEST_CASE("parlio_mock_msb_packing") {
    auto& mock = fl::detail::ParlioPeripheralMock::instance();
    mock.reset();

    fl::vector<int> pins = {1, 2};
    fl::detail::ParlioPeripheralConfig config(pins, 8000000, 4, 2, fl::detail::ParlioBitPackOrder::FL_PARLIO_MSB);
    FL_REQUIRE(mock.initialize(config));
    FL_REQUIRE(mock.enable());

    uint8_t test_data[2] = {0xAA, 0x55};
    size_t bit_count = 2 * 8;

    FL_REQUIRE(mock.transmit(test_data, bit_count, 0));

    delay(5);

    FL_REQUIRE(mock.getConfig().packing == fl::detail::ParlioBitPackOrder::FL_PARLIO_MSB);

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() == 1);
    FL_REQUIRE(history[0].bit_count == 16);
}

FL_TEST_CASE("parlio_mock_default_packing_is_msb") {
    auto& mock = fl::detail::ParlioPeripheralMock::instance();
    mock.reset();

    fl::vector<int> pins = {1};
    fl::detail::ParlioPeripheralConfig config(pins, 8000000, 4, 2);
    FL_REQUIRE(mock.initialize(config));

    FL_REQUIRE(mock.getConfig().packing == fl::detail::ParlioBitPackOrder::FL_PARLIO_MSB);
}

FL_TEST_CASE("parlio_mock_packing_mode_persistence") {
    auto& mock = fl::detail::ParlioPeripheralMock::instance();

    {
        mock.reset();
        fl::vector<int> pins = {1, 2};
        fl::detail::ParlioPeripheralConfig config(pins, 8000000, 4, 2, fl::detail::ParlioBitPackOrder::FL_PARLIO_MSB);
        FL_REQUIRE(mock.initialize(config));
        FL_REQUIRE(mock.getConfig().packing == fl::detail::ParlioBitPackOrder::FL_PARLIO_MSB);
    }

    {
        mock.reset();
        fl::vector<int> pins = {1, 2};
        fl::detail::ParlioPeripheralConfig config(pins, 8000000, 4, 2, fl::detail::ParlioBitPackOrder::FL_PARLIO_LSB);
        FL_REQUIRE(mock.initialize(config));
        FL_REQUIRE(mock.getConfig().packing == fl::detail::ParlioBitPackOrder::FL_PARLIO_LSB);
    }
}

//=============================================================================
// DMA Output Capture
//=============================================================================

FL_TEST_CASE("ParlioEngine - DMA output capture basic functionality") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    bool init_ok = driver.initialize(1, pins, timing, 10);
    FL_REQUIRE(init_ok);

    uint8_t scratch[3] = {0xFF, 0x00, 0xAA};

    bool tx_ok = driver.beginTransmission(scratch, 3, 1, 3);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& first_tx = history[0];
    FL_CHECK(first_tx.bit_count > 0);
    FL_CHECK(first_tx.buffer_copy.size() > 0);
    FL_CHECK(first_tx.buffer_copy.size() >= 24);
}

FL_TEST_CASE("ParlioEngine - verify captured DMA data is non-zero") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 5);

    uint8_t scratch[15] = {
        0xFF, 0xFF, 0xFF,
        0xAA, 0x55, 0xF0,
        0x00, 0x00, 0x00,
        0x12, 0x34, 0x56,
        0x80, 0x40, 0x20
    };

    bool tx_ok = driver.beginTransmission(scratch, 15, 1, 15);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    const auto& buffer = tx.buffer_copy;

    bool has_nonzero = false;
    for (size_t i = 0; i < buffer.size(); i++) {
        if (buffer[i] != 0) {
            has_nonzero = true;
            break;
        }
    }
    FL_CHECK(has_nonzero);
}

FL_TEST_CASE("ParlioEngine - multi-lane DMA output capture") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2, 4, 8};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_lanes = 4;
    size_t leds_per_lane = 3;
    size_t bytes_per_led = 3;
    size_t lane_stride = leds_per_lane * bytes_per_led;
    size_t total_bytes = num_lanes * lane_stride;

    bool init_ok = driver.initialize(num_lanes, pins, timing, leds_per_lane);
    FL_REQUIRE(init_ok);

    fl::vector<uint8_t> scratch(total_bytes);

    for (size_t i = 0; i < lane_stride; i++) {
        scratch[0 * lane_stride + i] = 0xFF;
    }
    for (size_t i = 0; i < lane_stride; i++) {
        scratch[1 * lane_stride + i] = 0xAA;
    }
    for (size_t i = 0; i < lane_stride; i++) {
        scratch[2 * lane_stride + i] = 0x55;
    }
    for (size_t i = 0; i < lane_stride; i++) {
        scratch[3 * lane_stride + i] = 0x00;
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, num_lanes, lane_stride);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.buffer_copy.size() > 0);
    FL_CHECK(tx.buffer_copy.size() >= total_bytes * 2);
}

FL_TEST_CASE("ParlioEngine - verify multiple transmissions are captured") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 10);

    auto& mock = ParlioPeripheralMock::instance();
    mock.clearTransmissionHistory();

    uint8_t scratch1[3] = {0xFF, 0x00, 0x00};
    driver.beginTransmission(scratch1, 3, 1, 3);

    size_t count_after_first = mock.getTransmissionHistory().size();
    FL_CHECK(count_after_first > 0);

    uint8_t scratch2[3] = {0x00, 0xFF, 0x00};
    driver.beginTransmission(scratch2, 3, 1, 3);

    size_t count_after_second = mock.getTransmissionHistory().size();
    FL_CHECK(count_after_second >= count_after_first);

    const auto& history = mock.getTransmissionHistory();
    FL_CHECK(history.size() >= 2);
}

FL_TEST_CASE("ParlioEngine - verify bit count matches expected") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 10);

    uint8_t scratch[15];
    for (size_t i = 0; i < 15; i++) {
        scratch[i] = static_cast<uint8_t>((i * 17) & 0xFF);
    }

    bool tx_ok = driver.beginTransmission(scratch, 15, 1, 15);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.bit_count >= 160);

    size_t expected_bytes = (tx.bit_count + 7) / 8;
    FL_CHECK(tx.buffer_copy.size() >= expected_bytes);
}

FL_TEST_CASE("ParlioEngine - verify idle value is captured") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 5);

    uint8_t scratch[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};

    bool tx_ok = driver.beginTransmission(scratch, 6, 1, 6);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.idle_value == 0x0000);
}

FL_TEST_CASE("ParlioEngine - large buffer streaming with capture") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_leds = 100;
    size_t num_bytes = num_leds * 3;

    bool init_ok = driver.initialize(1, pins, timing, num_leds);
    FL_REQUIRE(init_ok);

    fl::vector<uint8_t> scratch(num_bytes);
    for (size_t i = 0; i < num_bytes; i++) {
        scratch[i] = static_cast<uint8_t>((i * 7 + 13) & 0xFF);
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), num_bytes, 1, num_bytes);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_CHECK(history.size() > 0);

    size_t total_bits = 0;
    for (const auto& tx : history) {
        total_bits += tx.bit_count;
    }

    // Wave3-eligible chipsets (WS2812) use 3 ticks/bit, others use 8 ticks/bit
    // Minimum expected bits: num_bytes × 8 bits/byte × ticks_per_bit
    ChipsetTiming ct;
    ct.T1 = timing.t1_ns; ct.T2 = timing.t2_ns; ct.T3 = timing.t3_ns;
    size_t ticks_per_bit = canUseWave3(ct) ? 3 : 8;
    size_t expected_min_bits = num_bytes * 8 * ticks_per_bit;
    FL_CHECK(total_bits >= expected_min_bits);
}

//=============================================================================
// Waveform Parameter Validation
//=============================================================================

FL_TEST_CASE("ParlioEngine - verify timing parameters are applied") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};

    ChipsetTimingConfig custom_timing(400, 850, 500, 80, "CustomTiming");

    bool init_ok = driver.initialize(1, pins, custom_timing, 5);
    FL_REQUIRE(init_ok);

    uint8_t scratch[15] = {0xFF, 0xAA, 0x55, 0xF0, 0x0F, 0xC3, 0x3C, 0x99, 0x66,
                           0x11, 0x22, 0x33, 0x44, 0x55, 0x66};

    bool tx_ok = driver.beginTransmission(scratch, 15, 1, 15);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);
    FL_CHECK(history[0].buffer_copy.size() > 0);
}

FL_TEST_CASE("ParlioEngine - zero-length transmission edge case") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 1);

    uint8_t scratch[1] = {0};
    bool tx_ok = driver.beginTransmission(scratch, 0, 1, 0);
    (void)tx_ok;

    auto& mock = ParlioPeripheralMock::instance();
    (void)mock;

    FL_CHECK(true);
}

FL_TEST_CASE("ParlioEngine - single byte transmission") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    driver.initialize(1, pins, timing, 1);

    uint8_t scratch[1] = {0xA5};

    bool tx_ok = driver.beginTransmission(scratch, 1, 1, 1);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.bit_count >= 64);
    FL_CHECK(tx.buffer_copy.size() >= 8);
}

FL_TEST_CASE("ParlioEngine - max lanes configuration with data capture") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins;
    for (int i = 1; i <= 16; i++) {
        pins.push_back(i);
    }

    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_lanes = 16;
    size_t leds_per_lane = 5;
    size_t bytes_per_led = 3;
    size_t lane_stride = leds_per_lane * bytes_per_led;
    size_t total_bytes = num_lanes * lane_stride;

    bool init_ok = driver.initialize(num_lanes, pins, timing, leds_per_lane);
    FL_REQUIRE(init_ok);

    fl::vector<uint8_t> scratch(total_bytes);
    for (size_t i = 0; i < total_bytes; i++) {
        scratch[i] = static_cast<uint8_t>((i & 0xFF));
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, num_lanes, lane_stride);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.buffer_copy.size() > 0);
    FL_CHECK(tx.bit_count > 0);
}

// On an ESP32-C6 the first tick of a 16-bit wide transfer stays on the pins
// about 300 ns too long, so it must be idle-low, not the first LED bit.
FL_TEST_CASE("ParlioEngine - 16-bit bus starts with an idle-low lead-in") {
    // Lane bytes are all 0xFF, so without a lead-in the first tick is high.
    auto leadingZeroBytes = [](size_t num_lanes, const ChipsetTimingConfig& timing) -> size_t {
        resetMockHistory();
        auto& driver = ParlioEngine::getInstance();
        fl::vector<int> pins;
        for (size_t i = 0; i < num_lanes; i++) {
            pins.push_back(static_cast<int>(i) + 1);
        }
        const size_t lane_bytes = 3;
        FL_REQUIRE(driver.initialize(num_lanes, pins, timing, 1));
        fl::vector<uint8_t> scratch(num_lanes * lane_bytes, 0xFF);
        FL_REQUIRE(driver.beginTransmission(scratch.data(), scratch.size(),
                                            num_lanes, lane_bytes));
        const auto& history = ParlioPeripheralMock::instance().getTransmissionHistory();
        FL_REQUIRE(history.size() > 0);
        const auto& sent = history[0].buffer_copy;
        size_t zeros = 0;
        while (zeros < sent.size() && sent[zeros] == 0) {
            zeros++;
        }
        return zeros;
    };

    const ChipsetTimingConfig wave3 = getWS2812Timing();
    const ChipsetTimingConfig wave8(225, 355, 645, 280, "WS2812B-V5");
    // One wave unit per lane: 8 bits x 3 or 8 ticks, 2 bytes per tick.
    FL_CHECK_EQ(leadingZeroBytes(16, wave3), 48);
    FL_CHECK_EQ(leadingZeroBytes(16, wave8), 128);
    // Narrower buses do not show the stretch and keep their layout.
    FL_CHECK_EQ(leadingZeroBytes(8, wave3), 0);
    FL_CHECK_EQ(leadingZeroBytes(8, wave8), 0);
    FL_CHECK_EQ(leadingZeroBytes(1, wave8), 0);
}

FL_TEST_CASE("ParlioEngine - two channels with different lengths (padding test)") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_lanes = 2;

    size_t lane0_leds = 5;
    size_t bytes_per_led = 3;
    size_t lane0_bytes = lane0_leds * bytes_per_led;

    size_t lane1_leds = 3;
    size_t lane1_bytes = lane1_leds * bytes_per_led;

    size_t max_channel_bytes = lane0_bytes;
    size_t total_bytes = num_lanes * max_channel_bytes;

    bool init_ok = driver.initialize(num_lanes, pins, timing, lane0_leds);
    FL_REQUIRE(init_ok);

    fl::vector<uint8_t> scratch(total_bytes);

    for (size_t i = 0; i < max_channel_bytes; i++) {
        scratch[0 * max_channel_bytes + i] = static_cast<uint8_t>(i + 1);
    }

    for (size_t i = 0; i < lane1_bytes; i++) {
        scratch[1 * max_channel_bytes + i] = static_cast<uint8_t>(0xF0 + i + 1);
    }
    for (size_t i = lane1_bytes; i < max_channel_bytes; i++) {
        scratch[1 * max_channel_bytes + i] = 0x00;
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, num_lanes, max_channel_bytes);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.buffer_copy.size() > 0);
    FL_CHECK(tx.buffer_copy.size() >= total_bytes * 2);
    FL_CHECK(tx.bit_count > 0);
}

FL_TEST_CASE("ParlioEngine - verify reset padding is applied for different channel lengths") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_lanes = 1;
    size_t leds_per_lane = 2;
    size_t bytes_per_led = 3;
    size_t total_bytes = leds_per_lane * bytes_per_led;

    bool init_ok = driver.initialize(num_lanes, pins, timing, leds_per_lane);
    FL_REQUIRE(init_ok);

    fl::vector<uint8_t> scratch(total_bytes);
    for (size_t i = 0; i < total_bytes; i++) {
        scratch[i] = static_cast<uint8_t>(0xAA);
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, num_lanes, total_bytes);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.buffer_copy.size() > total_bytes * 2);
    FL_CHECK(tx.bit_count > total_bytes * 8 * 2);
}

//=============================================================================
// SPI Byte Encoding
//=============================================================================

// Every bit is clock LOW then clock HIGH, with the same data on both ticks.
FL_TEST_CASE("ParlioEngine - encodeSpiByteForTest") {
    struct Case { u8 data; u8 expected[4]; };
    const Case cases[] = {
        {0xFF, {0xBB, 0xBB, 0xBB, 0xBB}},
        {0x00, {0x11, 0x11, 0x11, 0x11}},
        {0xA5, {0xB1, 0xB1, 0x1B, 0x1B}},
    };
    for (const Case& c : cases) {
        u8 output[4];
        ParlioEngine::encodeSpiByteForTest(c.data, output);
        for (int i = 0; i < 4; ++i) FL_CHECK_EQ(output[i], c.expected[i]);
    }
}

//=============================================================================
// SPI via ParlioEngine Integration
//=============================================================================

FL_TEST_CASE("ParlioEngine - initializeSpi basic") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {5, 6};
    bool init_ok = driver.initializeSpi(pins, 6000000, 100);
    FL_REQUIRE(init_ok);

    u8 data[4] = {0xFF, 0x00, 0xAA, 0x55};
    bool tx_ok = driver.beginTransmission(data, 4, 1, 4);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.buffer_copy.size() >= 16);
}

FL_TEST_CASE("ParlioEngine - initializeSpi rejects wrong pin count") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins_one = {5};
    FL_CHECK(!driver.initializeSpi(pins_one, 6000000, 100));

    fl::vector<int> pins_three = {5, 6, 7};
    FL_CHECK(!driver.initializeSpi(pins_three, 6000000, 100));
}

FL_TEST_CASE("ParlioEngine - SPI DMA output matches encoding") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {5, 6};
    bool init_ok = driver.initializeSpi(pins, 6000000, 100);
    FL_REQUIRE(init_ok);

    // Test multiple bytes with diverse bit patterns
    u8 data[] = {0xFF, 0x00, 0xA5, 0x5A, 0x0F, 0xF0, 0xC3, 0x3C};
    const size_t dataLen = sizeof(data);
    bool tx_ok = driver.beginTransmission(data, dataLen, 1, dataLen);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    // Collect all DMA bytes across all chunks
    fl::vector<u8> allDmaBytes;
    for (const auto& tx : history) {
        for (size_t i = 0; i < tx.buffer_copy.size(); i++) {
            allDmaBytes.push_back(tx.buffer_copy[i]);
        }
    }
    FL_REQUIRE(allDmaBytes.size() >= dataLen * 4);

    // Verify every byte is correctly encoded
    for (size_t i = 0; i < dataLen; i++) {
        u8 expected[4];
        ParlioEngine::encodeSpiByteForTest(data[i], expected);
        size_t dmaOffset = i * 4;
        FL_CHECK_EQ(allDmaBytes[dmaOffset + 0], expected[0]);
        FL_CHECK_EQ(allDmaBytes[dmaOffset + 1], expected[1]);
        FL_CHECK_EQ(allDmaBytes[dmaOffset + 2], expected[2]);
        FL_CHECK_EQ(allDmaBytes[dmaOffset + 3], expected[3]);
    }
}

//=============================================================================
// Mode Switching
//=============================================================================

FL_TEST_CASE("ParlioEngine - clockless to SPI mode switch") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins_clockless = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    bool init_ok = driver.initialize(1, pins_clockless, timing, 5);
    FL_REQUIRE(init_ok);

    u8 clockless_data[3] = {0xFF, 0x00, 0xAA};
    bool tx_ok = driver.beginTransmission(clockless_data, 3, 1, 3);
    FL_REQUIRE(tx_ok);

    resetMockHistory();

    fl::vector<int> pins_spi = {5, 6};
    init_ok = driver.initializeSpi(pins_spi, 6000000, 10);
    FL_REQUIRE(init_ok);

    u8 spi_data[2] = {0xFF, 0x00};
    tx_ok = driver.beginTransmission(spi_data, 2, 1, 2);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_REQUIRE(tx.buffer_copy.size() >= 8);

    u8 expected_ff[4];
    ParlioEngine::encodeSpiByteForTest(0xFF, expected_ff);
    FL_CHECK_EQ(tx.buffer_copy[0], expected_ff[0]);
}

FL_TEST_CASE("ParlioEngine - SPI to clockless mode switch") {
    resetMockHistory();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins_spi = {5, 6};
    bool init_ok = driver.initializeSpi(pins_spi, 6000000, 10);
    FL_REQUIRE(init_ok);

    u8 spi_data[1] = {0xFF};
    bool tx_ok = driver.beginTransmission(spi_data, 1, 1, 1);
    FL_REQUIRE(tx_ok);

    resetMockHistory();

    fl::vector<int> pins_clockless = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    init_ok = driver.initialize(1, pins_clockless, timing, 5);
    FL_REQUIRE(init_ok);

    u8 clockless_data[3] = {0xFF, 0x00, 0xAA};
    tx_ok = driver.beginTransmission(clockless_data, 3, 1, 3);
    FL_REQUIRE(tx_ok);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    const auto& tx = history[0];
    FL_CHECK(tx.buffer_copy.size() >= 24);
}

//=============================================================================
// Full Channels API - SPI through PARLIO
//=============================================================================

FL_TEST_CASE("ChannelDriverPARLIO - bounded lane sorting preserves pin order") {
    for (bool reversed : {false, true}) {
        resetMockHistory();
        fl::ChannelDriverPARLIOImpl driver;
        driver.setReversedPinOrder(reversed);
        const auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
        for (int pin : {8, 3, 7, 5}) {
            fl::vector_psram<u8> data = {0xFF, 0x00, 0xAA};
            driver.enqueue(fl::ChannelData::create(pin, timing, fl::move(data)));
        }
        driver.show();
        waitForDriverReady(driver);
        const auto& mock = ParlioPeripheralMock::instance();
        FL_REQUIRE(!mock.getTransmissionHistory().empty());
        const int ascending[] = {3, 5, 7, 8};
        for (size_t i = 0; i < 4; ++i) {
            FL_CHECK_EQ(mock.getConfig().gpio_pins[i], ascending[reversed ? 3 - i : i]);
        }
    }
}

FL_TEST_CASE("ChannelDriverPARLIO - oversized timing group is not transmitted") {
    resetMockHistory();
    fl::ChannelDriverPARLIOImpl driver;
    const auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    for (int pin = 0; pin < 17; ++pin) {
        fl::vector_psram<u8> data = {0xFF, 0x00, 0xAA};
        driver.enqueue(fl::ChannelData::create(pin, timing, fl::move(data)));
    }
    driver.show();
    FL_CHECK(ParlioPeripheralMock::instance().getTransmissionHistory().empty());
}

#if defined(FASTLED_LOG_PARLIO_ENABLED) && FL_HAS_WARN
FL_TEST_CASE("ChannelDriverPARLIO - oversized groups report duplicate pins once") {
    resetMockHistory();
    fl::ChannelDriverPARLIOImpl driver;
    const auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    for (int lane = 0; lane < 17; ++lane) {
        fl::vector_psram<u8> data = {0xFF, 0x00, 0xAA};
        driver.enqueue(fl::ChannelData::create(lane % 8, timing, fl::move(data)));
    }
    static fl::string captured;
    captured.clear();
    const auto capture = [](const char* text) { captured += text; };
    fl::inject_print_handler(capture);
    fl::inject_println_handler(capture);
    driver.show();
    fl::clear_print_handler();
    fl::clear_println_handler();
    const fl::string diagnostic = "PARLIO: Channels in group CHIPSET have non-unique pins";
    const auto first = captured.find(diagnostic);
    FL_REQUIRE_NE(first, fl::string::npos);
    FL_CHECK_EQ(captured.find(diagnostic, first + diagnostic.size()), fl::string::npos);
    FL_CHECK(ParlioPeripheralMock::instance().getTransmissionHistory().empty());
}
#endif

FL_TEST_CASE("ChannelDriverPARLIO - more than sixteen timing groups sort fastest first") {
    resetMockHistory();
    fl::ChannelDriverPARLIOImpl driver;
    // Reuse one physical pin across independent timing groups. Enqueue in
    // descending transmission duration to exercise the unbounded group sort.
    fl::ChannelDataPtr completionChannel;
    for (int length = 20; length > 0; --length) {
        auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
        timing.reset_us += length;
        fl::vector_psram<u8> data(static_cast<size_t>(length * 3), 0xAA);
        completionChannel = fl::ChannelData::create(5, timing, fl::move(data));
        driver.enqueue(completionChannel);
    }
    driver.show();
    // READY can also mean a nonfinal group has just started. Channel use
    // ends only once every timing group has completed.
    for (int poll = 0; poll < 100 && completionChannel->isInUse(); ++poll) {
        driver.poll();
    }
    FL_REQUIRE_FALSE(completionChannel->isInUse());
    const auto& history = ParlioPeripheralMock::instance().getTransmissionHistory();
    FL_REQUIRE_EQ(history.size(), 20);
    for (size_t i = 1; i < history.size(); ++i) {
        FL_CHECK_LT(history[i - 1].bit_count, history[i].bit_count);
    }
}

FL_TEST_CASE("ChannelDriverPARLIO - canHandle accepts SPI channel data") {
    fl::ChannelDriverPARLIO parlioDriver;

    SpiEncoder encoder = SpiEncoder::apa102(6000000);
    SpiChipsetConfig spiConfig{5, 18, encoder};
    fl::vector_psram<u8> data = {0x00, 0x00, 0x00, 0x00,
                                  0xFF, 0xFF, 0x00, 0x00,
                                  0xFF, 0x00, 0xFF, 0x00};
    auto channelData = fl::ChannelData::create(spiConfig, fl::move(data));
    FL_REQUIRE(channelData != nullptr);

    FL_CHECK(channelData->isSpi());
    FL_CHECK(!channelData->isClockless());
    FL_CHECK(parlioDriver.canHandle(channelData));
}

FL_TEST_CASE("ChannelDriverPARLIO - canHandle accepts clockless channel data") {
    fl::ChannelDriverPARLIO parlioDriver;

    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::vector_psram<u8> data = {0xFF, 0x00, 0xAA};
    auto channelData = fl::ChannelData::create(5, timing, fl::move(data));
    FL_REQUIRE(channelData != nullptr);

    FL_CHECK(!channelData->isSpi());
    FL_CHECK(channelData->isClockless());
    FL_CHECK(parlioDriver.canHandle(channelData));
}

// Same T1/T2/T3, so one bus transfer. The chip that refuses wave3 decides.
FL_TEST_CASE("ChannelDriverPARLIO - WS2813 and WS2814 lanes share one frame") {
    resetMockFull();
    fl::ChannelDriverPARLIO parlioDriver;
    auto enqueue = [&](int pin, const fl::ChipsetTimingConfig& timing) {
        fl::vector_psram<u8> bytes(12);
        parlioDriver.enqueue(fl::ChannelData::create(pin, timing, fl::move(bytes)));
    };
    enqueue(1, fl::makeTimingConfig<fl::TIMING_WS2813>());
    enqueue(2, fl::makeTimingConfig<fl::TIMING_WS2814>());
    parlioDriver.show();
    waitForDriverReady(parlioDriver);

    auto& mock = ParlioPeripheralMock::instance();
    FL_REQUIRE_EQ(mock.getTransmissionHistory().size(), 1);
    FL_CHECK_EQ(mock.getConfig().data_width, 2);
    FL_CHECK_EQ(mock.getConfig().clock_freq_hz, (u32)6250000); // wave8
}

// Each timing group is its own bus transfer, so each needs its own bus width.
// Choosing the width from the whole frame dropped every group (#5769).
FL_TEST_CASE("ChannelDriverPARLIO - lanes with different timings are all sent") {
    struct Case { int slowLanes; int fastLanes; size_t lastWidth; };
    // 3 + 1 lanes: the first group fits the whole frame's width, the second does not.
    for (const Case& c : {Case{1, 1, 1}, Case{3, 1, 4}, Case{1, 3, 1}}) {
        resetMockFull();
        fl::ChannelDriverPARLIO parlioDriver;
        fl::vector<fl::ChannelDataPtr> lanes;
        auto enqueue = [&](const fl::ChipsetTimingConfig& timing, size_t leds) {
            fl::vector_psram<u8> bytes(leds * 3, 0xAA);
            const int pin = static_cast<int>(lanes.size()) + 1;
            lanes.push_back(fl::ChannelData::create(pin, timing, fl::move(bytes)));
            parlioDriver.enqueue(lanes.back());
        };
        // The longer group is sent last, so the mock's final config is its own.
        for (int i = 0; i < c.slowLanes; ++i) enqueue(fl::makeTimingConfig<fl::TIMING_WS2813>(), 8);
        for (int i = 0; i < c.fastLanes; ++i) enqueue(fl::makeTimingConfig<fl::TIMING_WS2812B_V5>(), 4);

        for (int frame = 1; frame <= 2; ++frame) {
            if (frame == 2) {
                for (const auto& lane : lanes) parlioDriver.enqueue(lane);
            }
            parlioDriver.show();
            waitForDriverReady(parlioDriver);
            auto& mock = ParlioPeripheralMock::instance();
            FL_REQUIRE_EQ(mock.getTransmissionHistory().size(), static_cast<size_t>(2 * frame));
            FL_CHECK_EQ(mock.getConfig().data_width, c.lastWidth);
            for (const auto& lane : lanes) FL_CHECK_FALSE(lane->isInUse());
        }
    }
}

// A lane that cannot be sent used to look like a finished frame (#5769).
// The error is reported once, so wait loops that poll for READY still end.
FL_TEST_CASE("ChannelDriverPARLIO - an unsendable group is an error for that frame only") {
    const auto ws2813 = fl::makeTimingConfig<fl::TIMING_WS2813>();
    const auto ws2812 = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();
    const int kBadPin = 1000;
    auto lane = [](int pin, const fl::ChipsetTimingConfig& timing, size_t leds) {
        return fl::ChannelData::create(pin, timing, fl::vector_psram<u8>(leds * 3, 0xAA));
    };
    auto spiLane = []() {
        SpiChipsetConfig config{5, 18, SpiEncoder::apa102(6000000)};
        return fl::ChannelData::create(config, fl::vector_psram<u8>(16, 0xFF));
    };
    // Polls the frame to its end, then checks how often it reported ERROR.
    auto finish = [](fl::IChannelDriver& driver, int expectedErrors) {
        int errors = 0;
        bool ready = false;
        for (int i = 0; i < 20 && !ready; ++i) {
            const auto state = driver.poll();
            if (state == fl::IChannelDriver::DriverState::ERROR) {
                ++errors;
                FL_CHECK_NE(state.error[0], '\0');
            }
            ready = state == fl::IChannelDriver::DriverState::READY;
        }
        FL_CHECK(ready);
        FL_CHECK_EQ(errors, expectedErrors);
    };
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;

    FL_SUBCASE("the other groups are still sent, whichever one fails") {
        for (size_t badLeds : {size_t(4), size_t(8)}) { // sent first, sent last
            mock.clearTransmissionHistory();
            auto good = lane(1, ws2813, 6);
            auto bad = lane(kBadPin, ws2812, badLeds);
            driver.enqueue(good);
            driver.enqueue(bad);
            driver.show();
            finish(driver, 1);
            FL_CHECK_EQ(mock.getTransmissionHistory().size(), size_t(1));
            FL_CHECK_FALSE(good->isInUse());
            FL_CHECK_FALSE(bad->isInUse());
        }
    }
    FL_SUBCASE("SPI strips in the same frame are still sent") {
        driver.enqueue(lane(kBadPin, ws2812, 4));
        driver.enqueue(spiLane());
        driver.show();
        finish(driver, 1);
        FL_CHECK_GT(mock.getTransmissionHistory().size(), size_t(0));
    }
    FL_SUBCASE("clockless and SPI strips both fail") {
        mock.setInitializeFailure(true);
        driver.enqueue(lane(1, ws2812, 4));
        driver.enqueue(spiLane());
        driver.show();
        finish(driver, 1);
        finish(driver, 0); // nothing left over for the next poll
        mock.setInitializeFailure(false);
    }
    FL_SUBCASE("too many lanes for the bus") {
        for (int pin = 1; pin <= 17; ++pin) driver.enqueue(lane(pin, ws2812, 1));
        driver.show();
        finish(driver, 1);
        FL_CHECK_EQ(mock.getTransmissionHistory().size(), size_t(0));
    }
    FL_SUBCASE("peripheral setup failure") {
        mock.setInitializeFailure(true);
        driver.enqueue(lane(1, ws2812, 4));
        driver.show();
        finish(driver, 1);
        mock.setInitializeFailure(false);
    }
    FL_SUBCASE("a strip with no LEDs is not an error") {
        driver.enqueue(lane(1, ws2812, 0));
        driver.show();
        finish(driver, 0);
    }
    FL_SUBCASE("waiting on a failed frame returns") {
        driver.enqueue(lane(kBadPin, ws2812, 4));
        driver.show();
        FL_CHECK(driver.waitForReady(1000));
    }

    // Whatever happened above, the next good frame is sent without an error.
    mock.clearTransmissionHistory();
    driver.enqueue(lane(1, ws2813, 4));
    driver.enqueue(lane(2, ws2812, 4));
    driver.show();
    finish(driver, 0);
    FL_CHECK_EQ(mock.getTransmissionHistory().size(), size_t(2));
}

FL_TEST_CASE("ChannelDriverPARLIO - capabilities support both clockless and SPI") {
    fl::ChannelDriverPARLIO parlioDriver;
    auto caps = parlioDriver.getCapabilities();
    FL_CHECK(caps.supportsClockless);
    FL_CHECK(caps.supportsSpi);
}

FL_TEST_CASE("ChannelDriverPARLIO - SPI enqueue/show/poll sends data to PARLIO mock") {
    resetMockHistory();

    fl::ChannelDriverPARLIO parlioDriver;

    SpiEncoder encoder = SpiEncoder::apa102(6000000);
    SpiChipsetConfig spiConfig{5, 18, encoder};

    // 16 input bytes with varied patterns to exercise all encoding paths
    const u8 inputBytes[] = {
        0x00, 0x00, 0x00, 0x00,
        0xFF, 0x00, 0xFF, 0x00,
        0xFF, 0xAA, 0x55, 0xCC,
        0xFF, 0xFF, 0xFF, 0xFF
    };
    const size_t inputLen = sizeof(inputBytes);

    fl::vector_psram<u8> spiBytes(inputBytes, inputBytes + inputLen);
    auto channelData = fl::ChannelData::create(spiConfig, fl::move(spiBytes));
    FL_REQUIRE(channelData != nullptr);
    FL_REQUIRE(channelData->isSpi());

    parlioDriver.enqueue(channelData);
    parlioDriver.show();
    waitForDriverReady(parlioDriver);

    // Collect all DMA bytes across all transmission chunks
    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);

    fl::vector<u8> allDmaBytes;
    for (const auto& tx : history) {
        for (size_t i = 0; i < tx.buffer_copy.size(); i++) {
            allDmaBytes.push_back(tx.buffer_copy[i]);
        }
    }

    // Each input byte produces 4 DMA bytes → 16 * 4 = 64 minimum
    FL_REQUIRE(allDmaBytes.size() >= inputLen * 4);

    // Verify EVERY input byte is correctly encoded in the DMA output
    for (size_t i = 0; i < inputLen; i++) {
        u8 expected[4];
        ParlioEngine::encodeSpiByteForTest(inputBytes[i], expected);
        size_t dmaOffset = i * 4;
        FL_CHECK_EQ(allDmaBytes[dmaOffset + 0], expected[0]);
        FL_CHECK_EQ(allDmaBytes[dmaOffset + 1], expected[1]);
        FL_CHECK_EQ(allDmaBytes[dmaOffset + 2], expected[2]);
        FL_CHECK_EQ(allDmaBytes[dmaOffset + 3], expected[3]);
    }
}

FL_TEST_CASE("ChannelDriverPARLIO - SPI uses clock and data pins from config") {
    resetMockHistory();

    fl::ChannelDriverPARLIO parlioDriver;

    const int CLOCK_PIN = 7;
    const int DATA_PIN = 8;
    SpiEncoder encoder = SpiEncoder::apa102(6000000);
    SpiChipsetConfig spiConfig{DATA_PIN, CLOCK_PIN, encoder};

    fl::vector_psram<u8> spiBytes = {0xFF, 0x00, 0xAA, 0x55};
    auto channelData = fl::ChannelData::create(spiConfig, fl::move(spiBytes));

    parlioDriver.enqueue(channelData);
    parlioDriver.show();
    waitForDriverReady(parlioDriver);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK(mock.isInitialized());

    const auto& config = mock.getConfig();
    FL_CHECK_EQ(config.data_width, (size_t)2);
    FL_CHECK_EQ(config.gpio_pins[0], CLOCK_PIN);
    FL_CHECK_EQ(config.gpio_pins[1], DATA_PIN);
}

namespace {

/// Level of a pin at every clock cycle of the last transfer.
static bool pinLevel(fl::span<const u8> waveform, size_t cycle) {
    return (waveform[cycle / 8] >> (cycle % 8)) & 1;
}

} // anonymous namespace

// APA102 and similar chips read the data line on the rising clock edge, so the
// bit has to be there one tick earlier (#5803).
FL_TEST_CASE("ChannelDriverPARLIO - SPI data is stable before every rising clock edge") {
    resetMockFull();
    const int CLOCK_PIN = 10;
    const int DATA_PIN = 11;
    SpiChipsetConfig config{DATA_PIN, CLOCK_PIN, SpiEncoder::apa102(6000000)};
    fl::vector_psram<u8> bytes = {0xFF, 0x00, 0xA5, 0x5A, 0x0F, 0xC3, 0x80, 0x01};
    fl::ChannelDriverPARLIO driver;
    driver.enqueue(fl::ChannelData::create(config, fl::vector_psram<u8>(bytes)));
    driver.show();
    waitForDriverReady(driver);

    auto& mock = ParlioPeripheralMock::instance();
    FL_REQUIRE_EQ(mock.getTransmissionHistory().size(), size_t(1));
    const fl::span<const u8> clock = mock.getTransmissionDataForPin(CLOCK_PIN);
    const fl::span<const u8> data = mock.getTransmissionDataForPin(DATA_PIN);
    FL_REQUIRE_EQ(clock.size(), bytes.size() * 2);
    FL_REQUIRE_EQ(data.size(), clock.size());

    FL_CHECK_FALSE(pinLevel(clock, 0)); // no edge before the first bit is set up
    size_t bits = 0;
    for (size_t cycle = 1; cycle < clock.size() * 8; ++cycle) {
        if (!pinLevel(clock, cycle) || pinLevel(clock, cycle - 1)) continue;
        const bool want = (bytes[bits / 8] >> (7 - bits % 8)) & 1;
        FL_CHECK_EQ(pinLevel(data, cycle - 1), want);
        FL_CHECK_EQ(pinLevel(data, cycle), want);
        ++bits;
    }
    FL_CHECK_EQ(bits, bytes.size() * 8);
}

// With the mock's line order matching the hardware, each strip's data has to
// come out on its own pin at every bus width.
FL_TEST_CASE("ParlioEngine mock - every lane reaches its own pin") {
    const auto timing = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>(); // wave8
    for (size_t width : {1u, 2u, 4u, 8u, 16u}) {
        FL_CAPTURE(width);
        resetMockFull();
        fl::vector<int> pins;
        fl::vector<u8> scratch(width * 3);
        for (size_t lane = 0; lane < width; ++lane) {
            pins.push_back(static_cast<int>(lane) + 1);
            for (size_t i = 0; i < 3; ++i) scratch[lane * 3 + i] = static_cast<u8>(lane * 37 + i * 101 + 1);
        }
        auto& engine = ParlioEngine::getInstance();
        FL_REQUIRE(engine.initialize(width, pins, timing, 1));
        FL_REQUIRE(engine.beginTransmission(scratch.data(), scratch.size(), width, 3));
        const size_t lead = width == 16 ? 64 : 0; // idle cycles before the first bit
        for (size_t lane = 0; lane < width; ++lane) {
            const auto wave = ParlioPeripheralMock::instance().getTransmissionDataForPin(pins[lane]);
            FL_REQUIRE_GE(wave.size() * 8, lead + 24 * 8);
            for (size_t bit = 0; bit < 24; ++bit) {
                size_t high = 0;
                for (size_t tick = 0; tick < 8; ++tick) high += pinLevel(wave, lead + bit * 8 + tick);
                const bool want = (scratch[lane * 3 + bit / 8] >> (7 - bit % 8)) & 1;
                FL_CHECK_EQ(high >= 4, want); // T0H is 1-2 ticks, T1H is 4
            }
        }
    }
}

// Four DMA bytes per data byte, in one buffer while the frame fits a transfer.
FL_TEST_CASE("ChannelDriverPARLIO - SPI frames use one buffer of four times the data") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    SpiChipsetConfig config{11, 10, SpiEncoder::apa102(6000000)};
    auto send = [&](size_t dataBytes) {
        mock.clearTransmissionHistory();
        driver.enqueue(fl::ChannelData::create(config, fl::vector_psram<u8>(dataBytes, 0xA5)));
        driver.show();
        waitForDriverReady(driver);
        size_t sent = 0;
        for (const auto& record : mock.getTransmissionHistory()) sent += record.buffer_copy.size();
        FL_CHECK_EQ(sent, dataBytes * 4);
        return mock.getTransmissionHistory().size();
    };
    // Start, 4 bytes per LED, end: 256 and 1,000 APA102 LEDs. The second frame
    // is longer on the same strip, so the buffer has to grow.
    for (size_t leds : {size_t(256), size_t(1000)}) {
        const size_t dataBytes = 4 + leds * 4 + leds / 16 + 1;
        FL_CHECK_EQ(send(dataBytes), size_t(1));
        FL_CHECK_EQ(mock.getActiveDmaAllocationCount(), size_t(1));
        FL_CHECK_GE(mock.getConfig().max_transfer_size, dataBytes * 4);
        FL_CHECK_LE(mock.getConfig().max_transfer_size, dataBytes * 4 + 192);
    }
    // 65,534 / 4 data bytes is the most one transfer carries.
    FL_CHECK_EQ(send(16383), size_t(1));
    FL_CHECK_GT(send(16384), size_t(1));

    // A fragmented heap still gets the frame out.
    resetMockFull();
    mock.setDmaAllocationLimit(8 * 1024);
    FL_CHECK_GT(send(4096), size_t(1));
}

// APA102 waits while the clock rests. WS2801 latches then, so the rest of the
// frame would start again at LED 0.
FL_TEST_CASE("ChannelDriverPARLIO - a late piece pauses APA102 but ends a WS2801 frame") {
    auto& mock = ParlioPeripheralMock::instance();
    fl::vector_psram<u8> bytes(20000);
    for (size_t i = 0; i < bytes.size(); ++i) bytes[i] = static_cast<u8>(i * 7 + i / 256);
    const struct {
        SpiEncoder encoder;
        bool waits;
    } cases[] = {{SpiEncoder::apa102(6000000), true}, {SpiEncoder::ws2801(6000000), false},
                 {SpiEncoder::sk9822(6000000), true}, {SpiEncoder::ws2803(6000000), false}};
    for (const auto& c : cases) {
        FL_CAPTURE(static_cast<int>(c.encoder.chipset));
        resetMockFull();
        fl::ChannelDriverPARLIO driver;
        mock.setDmaAllocationLimit(8 * 1024);
        mock.setRefillStall(true);
        driver.enqueue(fl::ChannelData::create(SpiChipsetConfig{11, 10, c.encoder},
                                               fl::vector_psram<u8>(bytes)));
        driver.show();
        bool failed = false;
        for (int i = 0; i < 100; ++i) {
            const auto state = driver.poll();
            failed = failed || state == fl::IChannelDriver::DriverState::ERROR;
            if (state == fl::IChannelDriver::DriverState::READY) break;
        }

        FL_CHECK_EQ(mock.getStarvedCount() > 0, c.waits); // the other frame is over by then
        size_t at = 0;
        size_t wrong = 0;
        for (const auto& record : mock.getTransmissionHistory()) {
            for (size_t i = 0; i + 4 <= record.buffer_copy.size(); i += 4, ++at) {
                FL_REQUIRE_LT(at, bytes.size());
                u8 want[4];
                ParlioEngine::encodeSpiByteForTest(bytes[at], want);
                for (size_t k = 0; k < 4; ++k) wrong += record.buffer_copy[i + k] != want[k];
            }
        }
        FL_CHECK_EQ(wrong, size_t(0));
        FL_CHECK_EQ(at == bytes.size(), c.waits);
        FL_CHECK_EQ(failed, !c.waits);
    }
    resetMockFull();
}

FL_TEST_CASE("ChannelDriverPARLIO - mixed clockless and SPI channels") {
    resetMockHistory();

    fl::ChannelDriverPARLIO parlioDriver;

    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::vector_psram<u8> clocklessBytes = {0xFF, 0x00, 0xAA};
    auto clocklessData = fl::ChannelData::create(1, timing, fl::move(clocklessBytes));

    SpiEncoder encoder = SpiEncoder::apa102(6000000);
    SpiChipsetConfig spiConfig{5, 18, encoder};
    const u8 spiInputBytes[] = {0x00, 0x00, 0x00, 0x00, 0xFF, 0xAA, 0x55, 0xCC};
    const size_t spiInputLen = sizeof(spiInputBytes);
    fl::vector_psram<u8> spiBytes(spiInputBytes, spiInputBytes + spiInputLen);
    auto spiData = fl::ChannelData::create(spiConfig, fl::move(spiBytes));

    parlioDriver.enqueue(clocklessData);
    parlioDriver.enqueue(spiData);
    parlioDriver.show();
    waitForDriverReady(parlioDriver);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();

    // Must have at least 2 transmission groups (clockless then SPI)
    FL_REQUIRE(history.size() >= 2);

    // The SPI transmission is the last group. Collect its DMA bytes.
    // Clockless transmission uses wider data width, SPI uses data_width=2.
    // The SPI group starts after the clockless group completes.
    // The mock records per-pin data only for the last transmit() call,
    // so verify the mock config switched to 2-bit SPI mode.
    const auto& config = mock.getConfig();
    FL_CHECK_EQ(config.data_width, (size_t)2);

    // Verify the SPI encoded bytes in the last transmission group.
    // After the clockless group completes, the engine re-initializes for SPI.
    // Find the SPI transmission(s) — they come after clockless ones.
    // SPI transmission data width is 2 (encoded as 4 DMA bytes per input byte).
    // Collect all DMA bytes from the last transmission (the SPI one).
    const auto& spiTx = history[history.size() - 1];
    FL_REQUIRE(spiTx.buffer_copy.size() >= spiInputLen * 4);

    for (size_t i = 0; i < spiInputLen; i++) {
        u8 expected[4];
        ParlioEngine::encodeSpiByteForTest(spiInputBytes[i], expected);
        size_t dmaOffset = i * 4;
        FL_CHECK_EQ(spiTx.buffer_copy[dmaOffset + 0], expected[0]);
        FL_CHECK_EQ(spiTx.buffer_copy[dmaOffset + 1], expected[1]);
        FL_CHECK_EQ(spiTx.buffer_copy[dmaOffset + 2], expected[2]);
        FL_CHECK_EQ(spiTx.buffer_copy[dmaOffset + 3], expected[3]);
    }
}

FL_TEST_CASE("ChannelDriverPARLIO - SPI poll returns READY after completion") {
    resetMockHistory();

    fl::ChannelDriverPARLIO parlioDriver;

    FL_CHECK(parlioDriver.poll() == fl::IChannelDriver::DriverState::READY);

    SpiEncoder encoder = SpiEncoder::apa102(6000000);
    SpiChipsetConfig spiConfig{5, 18, encoder};
    fl::vector_psram<u8> spiBytes = {0xFF, 0x00};
    auto channelData = fl::ChannelData::create(spiConfig, fl::move(spiBytes));

    parlioDriver.enqueue(channelData);
    parlioDriver.show();

    waitForDriverReady(parlioDriver);

    FL_CHECK(parlioDriver.poll() == fl::IChannelDriver::DriverState::READY);
}

//=============================================================================
// ParlioBufferCalculator - DMA Buffer Size Math
//=============================================================================

FL_TEST_CASE("ParlioBufferCalculator - outputBytesPerInputByte for all data widths") {
    FL_SUBCASE("data_width = 1 (single lane)") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.outputBytesPerInputByte() == 8);
    }

    FL_SUBCASE("data_width = 2 (two lanes)") {
        ParlioBufferCalculator calc{2};
        FL_CHECK(calc.outputBytesPerInputByte() == 16);
    }

    FL_SUBCASE("data_width = 4 (four lanes)") {
        ParlioBufferCalculator calc{4};
        FL_CHECK(calc.outputBytesPerInputByte() == 32);
    }

    FL_SUBCASE("data_width = 8 (eight lanes)") {
        ParlioBufferCalculator calc{8};
        FL_CHECK(calc.outputBytesPerInputByte() == 64);
    }

    FL_SUBCASE("data_width = 16 (sixteen lanes)") {
        ParlioBufferCalculator calc{16};
        FL_CHECK(calc.outputBytesPerInputByte() == 128);
    }
}

FL_TEST_CASE("ParlioBufferCalculator - boundaryPaddingBytes for all data widths") {
    FL_SUBCASE("data_width = 1") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.boundaryPaddingBytes() == 8);
    }

    FL_SUBCASE("data_width = 2") {
        ParlioBufferCalculator calc{2};
        FL_CHECK(calc.boundaryPaddingBytes() == 16);
    }

    FL_SUBCASE("data_width = 4") {
        ParlioBufferCalculator calc{4};
        FL_CHECK(calc.boundaryPaddingBytes() == 32);
    }

    FL_SUBCASE("data_width = 8") {
        ParlioBufferCalculator calc{8};
        FL_CHECK(calc.boundaryPaddingBytes() == 64);
    }

    FL_SUBCASE("data_width = 16") {
        ParlioBufferCalculator calc{16};
        FL_CHECK(calc.boundaryPaddingBytes() == 256); // 128 lead-in + 128 trailer
    }
}

FL_TEST_CASE("ParlioBufferCalculator - transposeBlockSize matches outputBytesPerInputByte") {
    FL_SUBCASE("data_width = 1") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.transposeBlockSize() == 8);
        FL_CHECK(calc.transposeBlockSize() == calc.outputBytesPerInputByte());
    }

    FL_SUBCASE("data_width = 2") {
        ParlioBufferCalculator calc{2};
        FL_CHECK(calc.transposeBlockSize() == 16);
        FL_CHECK(calc.transposeBlockSize() == calc.outputBytesPerInputByte());
    }

    FL_SUBCASE("data_width = 4") {
        ParlioBufferCalculator calc{4};
        FL_CHECK(calc.transposeBlockSize() == 32);
        FL_CHECK(calc.transposeBlockSize() == calc.outputBytesPerInputByte());
    }

    FL_SUBCASE("data_width = 8") {
        ParlioBufferCalculator calc{8};
        FL_CHECK(calc.transposeBlockSize() == 64);
        FL_CHECK(calc.transposeBlockSize() == calc.outputBytesPerInputByte());
    }

    FL_SUBCASE("data_width = 16") {
        ParlioBufferCalculator calc{16};
        FL_CHECK(calc.transposeBlockSize() == 128);
        FL_CHECK(calc.transposeBlockSize() == calc.outputBytesPerInputByte());
    }
}

FL_TEST_CASE("ParlioBufferCalculator - resetPaddingBytes") {
    ParlioBufferCalculator calc{1};

    FL_SUBCASE("zero reset time") {
        FL_CHECK(calc.resetPaddingBytes(0) == 0);
    }

    FL_SUBCASE("1us reset time") {
        FL_CHECK(calc.resetPaddingBytes(1) == 8);
    }

    FL_SUBCASE("8us reset time (exactly 1 Wave8Byte)") {
        FL_CHECK(calc.resetPaddingBytes(8) == 8);
    }

    FL_SUBCASE("9us reset time") {
        FL_CHECK(calc.resetPaddingBytes(9) == 16);
    }

    FL_SUBCASE("80us reset time (WS2812 typical)") {
        FL_CHECK(calc.resetPaddingBytes(80) == 80);
    }

    FL_SUBCASE("280us reset time (SK6812 typical)") {
        FL_CHECK(calc.resetPaddingBytes(280) == 280);
    }

    FL_SUBCASE("300us reset time") {
        FL_CHECK(calc.resetPaddingBytes(300) == 304);
    }
}

FL_TEST_CASE("ParlioBufferCalculator - dmaBufferSize basic calculations") {
    FL_SUBCASE("single lane, single LED, no reset") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.dmaBufferSize(3, 0) == 32);
    }

    FL_SUBCASE("single lane, single LED, 80us reset") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.dmaBufferSize(3, 80) == 112);
    }

    FL_SUBCASE("single lane, 10 LEDs, no reset") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.dmaBufferSize(30, 0) == 248);
    }

    FL_SUBCASE("four lanes, 10 LEDs per lane, no reset") {
        ParlioBufferCalculator calc{4};
        FL_CHECK(calc.dmaBufferSize(120, 0) == 3872);
    }

    FL_SUBCASE("four lanes, 5 LEDs per lane (15 bytes), 280us reset") {
        ParlioBufferCalculator calc{4};
        FL_CHECK(calc.dmaBufferSize(60, 280) == 2232);
    }

    FL_SUBCASE("16 lanes, 1 LED per lane, no reset") {
        ParlioBufferCalculator calc{16};
        FL_CHECK(calc.dmaBufferSize(48, 0) == 6400);
    }
}

FL_TEST_CASE("ParlioBufferCalculator - dmaBufferSize edge cases") {
    FL_SUBCASE("zero input bytes") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.dmaBufferSize(0, 0) == 8);
    }

    FL_SUBCASE("zero input bytes with reset") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.dmaBufferSize(0, 80) == 88);
    }

    FL_SUBCASE("large input (1000 LEDs, single lane)") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.dmaBufferSize(3000, 0) == 24008);
    }
}

FL_TEST_CASE("ParlioBufferCalculator - calculateRingBufferCapacity") {
    FL_SUBCASE("100 LEDs, single lane, 3 ring buffers, 80us reset") {
        ParlioBufferCalculator calc{1};
        size_t capacity = calc.calculateRingBufferCapacity(100 * 3, 80, 3);
        // Full frame fits in one buffer: dmaBufferSize(300, 80) + 128
        // = (8 + 300*8 + 80) + 128 = 2488 + 128 = 2616
        FL_CHECK(capacity == 2616);
    }

    FL_SUBCASE("10 LEDs, 4 lanes, 3 ring buffers, no reset") {
        ParlioBufferCalculator calc{4};
        size_t capacity = calc.calculateRingBufferCapacity(10 * 3, 0, 3);
        // Full frame fits in one buffer: dmaBufferSize(30, 0) + 128
        // = (32 + 30*32 + 0) + 128 = 992 + 128 = 1120
        FL_CHECK(capacity == 1120);
    }

    FL_SUBCASE("single LED, single lane, 3 ring buffers") {
        ParlioBufferCalculator calc{1};
        size_t capacity = calc.calculateRingBufferCapacity(1 * 3, 0, 3);
        FL_CHECK(capacity == 160);
    }

    FL_SUBCASE("2700 LEDs, single lane, 3 ring buffers, 280us reset") {
        ParlioBufferCalculator calc{1};
        size_t capacity = calc.calculateRingBufferCapacity(2700 * 3, 280, 3);
        // Full frame fits in one buffer: dmaBufferSize(8100, 280) + 128
        // = (8 + 8100*8 + 280) + 128 = 65088 + 128 = 65216
        FL_CHECK_EQ(capacity, size_t(65216));
    }

    FL_SUBCASE("3000 LEDs, single lane: above one transfer, so 300-LED ring buffers") {
        ParlioBufferCalculator calc{1};
        size_t capacity = calc.calculateRingBufferCapacity(3000 * 3, 280, 3);
        // dmaBufferSize(900, 280) + 128 = (8 + 900*8 + 280) + 128 = 7616
        FL_CHECK_EQ(capacity, size_t(7616));
    }

    FL_SUBCASE("256 LEDs, 16-lane Wave3, 280us reset") {
        ParlioBufferCalculator calc(16, true, 2400000);
        size_t capacity = calc.calculateRingBufferCapacity(256 * 3, 280, 3,
                                                           FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES_PSRAM);
        // Full frame fits in one buffer using per-lane input bytes:
        // dmaBufferSize(768, 280) + 128
        // = (48 + 48 + 768*48 + 84) + 128 = 37044 + 128 = 37172
        FL_CHECK(capacity == 37172);
    }
}

// FastLED#5161: a frame that fits in one ring buffer is sent from slot 0
// alone, so only one DMA buffer may be allocated for it.
FL_TEST_CASE("ParlioBufferCalculator - ringBufferCount") {
    FL_SUBCASE("12 LEDs, single lane, WS2812 reset: one buffer") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.ringBufferCount(12 * 3, 280, 3) == 1);
    }

    FL_SUBCASE("single lane: one buffer up to the transfer limit") {
        ParlioBufferCalculator calc{1};
        FL_CHECK(calc.ringBufferCount(2700 * 3, 280, 3) == 1);
        FL_CHECK(calc.ringBufferCount(3000 * 3, 280, 3) == 3);
    }

    FL_SUBCASE("frame larger than one buffer: full ring") {
        ParlioBufferCalculator calc{1};
        // 4000 LEDs: dmaBufferSize(12000, 280) + 128 = 96416 > 12 KB / 3.
        FL_CHECK(calc.ringBufferCount(4000 * 3, 280, 3, 12UL * 1024UL) == 3);
        // Exactly at the fit boundary the capacity rule and the count agree.
        const size_t perBufferCap = (12UL * 1024UL) / 3;
        for (size_t leds = 1; leds < 400; ++leds) {
            const size_t full = calc.dmaBufferSize(leds * 3, 280) + 128;
            const size_t expected = (full <= perBufferCap) ? 1 : 3;
            FL_CHECK(calc.ringBufferCount(leds * 3, 280, 3, 12UL * 1024UL) == expected);
            if (expected == 1) {
                FL_CHECK(calc.calculateRingBufferCapacity(leds * 3, 280, 3, 12UL * 1024UL) == full);
            }
        }
    }
}

// Growing past the single-buffer fit must allocate the full ring, even though
// the streaming per-buffer capacity is smaller than the old full-frame one.
FL_TEST_CASE("ParlioEngine mock - grow from single buffer to streaming ring") {
    resetMockFull();
    auto& driver = ParlioEngine::getInstance();
    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    auto transmit = [&](size_t num_leds) {
        FL_REQUIRE(driver.initialize(1, pins, timing, num_leds));
        fl::vector<uint8_t> scratch(num_leds * 3);
        for (size_t i = 0; i < scratch.size(); i++) {
            scratch[i] = static_cast<uint8_t>(i & 0xFF);
        }
        FL_REQUIRE(driver.beginTransmission(scratch.data(), scratch.size(), 1, scratch.size()));
        ParlioEngineState state = ParlioEngineState::DRAINING;
        for (int i = 0; i < 2000 && state != ParlioEngineState::READY; i++) {
            state = driver.poll();
            if (state == ParlioEngineState::ERROR) break;
            if (state == ParlioEngineState::DRAINING) delay(1);
        }
        FL_CHECK(state == ParlioEngineState::READY);
    };

    transmit(12);  // one ring slot
    auto& mock = ParlioPeripheralMock::instance();
    // The TX unit's max_transfer_size tracks the one-buffer frame, not the
    // 65534-byte ceiling (IDF sizes DMA descriptors from it).
    FL_CHECK(mock.getConfig().max_transfer_size < 1024);
    FL_CHECK(mock.getConfig().max_transfer_size % 64 == 0);
    // Larger than one transfer at 1 lane with either encoding, so it must stream through all three slots.
    transmit(40000);
    FL_CHECK(mock.getTransmitCount() >= 3);
    FL_CHECK(mock.getConfig().max_transfer_size <= 65534);
}

// ChannelDriverPARLIO sizes the ring from a capped LED count
// (FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL), so a frame longer than the size the
// engine was initialized for must still stream instead of hitting a
// missing ring slot.
FL_TEST_CASE("ParlioEngine mock - frame longer than sized ring still streams") {
    resetMockFull();
    auto& driver = ParlioEngine::getInstance();
    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    FL_REQUIRE(driver.initialize(1, pins, timing, 12));  // one ring slot

    const size_t num_leds = 40000;
    fl::vector<uint8_t> scratch(num_leds * 3);
    for (size_t i = 0; i < scratch.size(); i++) {
        scratch[i] = static_cast<uint8_t>(i & 0xFF);
    }
    FL_REQUIRE(driver.beginTransmission(scratch.data(), scratch.size(), 1, scratch.size()));
    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 2000 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) break;
        if (state == ParlioEngineState::DRAINING) delay(1);
    }
    FL_CHECK(state == ParlioEngineState::READY);
}

//=============================================================================
// Long strips: one DMA transfer whenever the frame fits one (#5803)
//=============================================================================

namespace {

struct FrameResult {
    size_t transfers = 0;
    size_t bytes = 0;
    int errors = 0;
    bool ready = false; ///< the driver finished the frame
};

/// Send one frame through the channel driver.
static FrameResult sendFrame(fl::ChannelDriverPARLIO& driver, size_t lanes,
                             size_t laneBytes, ChipsetTimingConfig timing =
                                 fl::makeTimingConfig<fl::TIMING_WS2812B_V5>()) {
    auto& mock = ParlioPeripheralMock::instance();
    mock.clearTransmissionHistory();
    for (size_t i = 0; i < lanes; ++i) {
        driver.enqueue(fl::ChannelData::create(
            static_cast<int>(i) + 1, timing, fl::vector_psram<u8>(laneBytes, 0xA5)));
    }
    driver.show();
    FrameResult result;
    for (int i = 0; i < 20; ++i) {
        const auto state = driver.poll();
        if (state == fl::IChannelDriver::DriverState::ERROR) ++result.errors;
        if (state == fl::IChannelDriver::DriverState::READY) {
            result.ready = true;
            break;
        }
    }
    for (const auto& record : mock.getTransmissionHistory()) {
        ++result.transfers;
        result.bytes += record.buffer_copy.size();
    }
    return result;
}

/// Bytes on the wire for a complete frame, however many transfers carry it.
static size_t wireBytes(size_t width, size_t laneBytes) {
    const u32 clockHz = ParlioPeripheralMock::instance().getConfig().clock_freq_hz;
    return ParlioBufferCalculator(width, false, clockHz).dmaBufferSize(laneBytes, 280);
}

} // anonymous namespace

FL_TEST_CASE("ChannelDriverPARLIO - a frame that fits one transfer is sent as one") {
    struct Case { size_t lanes; size_t width; size_t laneBytes; bool oneTransfer; };
    const Case cases[] = {
        {1, 1, 300 * 3, true},    {1, 1, 308 * 3, true},   {1, 1, 512 * 3, true},
        {1, 1, 1000 * 3, true},   {1, 1, 2720 * 3, true},  {1, 1, 2721 * 3, false},
        {1, 1, 2040 * 4, true},   {1, 1, 2041 * 4, false},
        {2, 2, 1360 * 3, true},
        {4, 4, 679 * 3, true},
        {8, 8, 339 * 3, true},
        {9, 16, 169 * 3, true},   {16, 16, 169 * 3, true}, {16, 16, 127 * 4, true},
    };
    for (const Case& c : cases) {
        FL_CAPTURE(c.lanes);
        FL_CAPTURE(c.laneBytes);
        resetMockFull();
        fl::ChannelDriverPARLIO driver;
        const FrameResult frame = sendFrame(driver, c.lanes, c.laneBytes);
        FL_CHECK_EQ(frame.errors, 0);
        FL_CHECK_EQ(frame.bytes, wireBytes(c.width, c.laneBytes));
        if (c.oneTransfer) {
            FL_CHECK_EQ(frame.transfers, size_t(1));
        } else {
            FL_CHECK_GT(frame.transfers, size_t(1));
        }
    }
}

namespace {

struct Strip { int pin; size_t bytes; };

static u8 stripByte(const Strip& strip, size_t i) {
    return static_cast<u8>(i * 37 + i / 256 + static_cast<size_t>(strip.pin) * 91);
}

/// LED bytes one pin carried in a transfer. WS2812B-V5 uses the 8-sample
/// encoding; four or more HIGH samples are a 1.
static fl::vector<u8> bytesOnPin(const ParlioPeripheralMock::TransmissionRecord& record, int pin) {
    fl::vector<u8> out;
    const size_t width = record.config.data_width;
    size_t line = width;
    for (size_t i = 0; i < width; ++i) {
        if (record.config.gpio_pins[i] == pin) line = i;
    }
    if (line == width) return out;
    size_t high = 0;
    size_t bits = 0;
    for (size_t sample = 0; (sample + 1) * width <= record.bit_count; ++sample) {
        // Samples are packed from the top of a byte; line L is bit L of its
        // sample. A 16-line sample is two bytes, lines 0-7 first.
        const size_t byte = sample * width / 8 + line / 8;
        const size_t shift = width < 8 ? 8 - width - sample * width % 8 + line : line % 8;
        if ((record.buffer_copy[byte] >> shift) & 1) {
            ++high;
        } else if (high > 0) {
            if (bits % 8 == 0) out.push_back(0);
            out.back() = static_cast<u8>((out.back() << 1) | (high >= 4 ? 1 : 0));
            ++bits;
            high = 0;
        }
    }
    return out;
}

/// Sends one frame. Every strip must get exactly its own bytes on its own
/// pin, in one transfer. Returns the strips per transfer, in sending order.
static fl::vector<size_t> sendStrips(fl::ChannelDriverPARLIO& driver, fl::span<const Strip> strips,
                                     const ChipsetTimingConfig* timings = nullptr) {
    auto& mock = ParlioPeripheralMock::instance();
    mock.clearTransmissionHistory();
    const ChipsetTimingConfig v5 = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();
    for (size_t s = 0; s < strips.size(); ++s) {
        fl::vector_psram<u8> data(strips[s].bytes);
        for (size_t i = 0; i < data.size(); ++i) data[i] = stripByte(strips[s], i);
        driver.enqueue(fl::ChannelData::create(strips[s].pin, timings ? timings[s] : v5, fl::move(data)));
    }
    driver.show();
    for (int i = 0; i < 100; ++i) {
        const auto state = driver.poll();
        FL_CHECK(state != fl::IChannelDriver::DriverState::ERROR);
        if (state == fl::IChannelDriver::DriverState::READY) break;
    }
    fl::vector<size_t> groups;
    fl::vector<size_t> seen(strips.size());
    for (const auto& record : mock.getTransmissionHistory()) {
        size_t count = 0;
        for (size_t s = 0; s < strips.size(); ++s) {
            const fl::vector<u8> got = bytesOnPin(record, strips[s].pin);
            if (got.empty()) continue;
            ++count;
            ++seen[s];
            FL_CAPTURE(strips[s].pin);
            // A strip shorter than its group is followed by black LEDs.
            bool same = got.size() >= strips[s].bytes;
            for (size_t i = 0; same && i < got.size(); ++i) {
                same = got[i] == (i < strips[s].bytes ? stripByte(strips[s], i) : 0);
            }
            FL_CHECK(same);
        }
        groups.push_back(count);
    }
    for (size_t s = 0; s < strips.size(); ++s) FL_CHECK_EQ(seen[s], size_t(1));
    return groups;
}

static fl::vector<Strip> equalStrips(size_t count, size_t leds) {
    fl::vector<Strip> strips;
    for (size_t i = 0; i < count; ++i) strips.push_back({static_cast<int>(i) + 1, leds * 3});
    return strips;
}

static size_t largestTransfer() {
    size_t largest = 0;
    for (const auto& record : ParlioPeripheralMock::instance().getTransmissionHistory()) {
        largest = fl::max(largest, record.buffer_copy.size());
    }
    return largest;
}

} // anonymous namespace

FL_TEST_CASE("ChannelDriverPARLIO - strips that do not fit one transfer are sent in groups") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    struct Case { size_t strips; size_t leds; size_t groups; };
    const Case cases[] = {{9, 169, 1}, {9, 170, 2}, {9, 230, 2}, {16, 200, 2}, {16, 339, 2},
                          {16, 340, 4}, {8, 339, 1}, {8, 340, 2}, {4, 679, 1}, {4, 1000, 2},
                          {2, 1360, 1}, {2, 1361, 2}};
    for (const Case& c : cases) {
        FL_CAPTURE(c.strips);
        FL_CAPTURE(c.leds);
        const fl::vector<Strip> strips = equalStrips(c.strips, c.leds);
        for (int frame = 0; frame < 2; ++frame) {
            const fl::vector<size_t> groups = sendStrips(driver, strips);
            FL_CHECK_EQ(groups.size(), c.groups);
            // One buffer serves all groups of a frame, and stays.
            FL_CHECK_EQ(ParlioPeripheralMock::instance().getActiveDmaAllocationCount(), size_t(1));
        }
    }
}

FL_TEST_CASE("ChannelDriverPARLIO - a long strip is sent on its own to save memory") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    fl::vector<Strip> strips = equalStrips(8, 100);
    strips[3].bytes = 1000 * 3;
    const fl::vector<size_t> groups = sendStrips(driver, strips);
    FL_REQUIRE_EQ(groups.size(), size_t(2));
    FL_CHECK_EQ(groups[0], size_t(7));
    FL_CHECK_EQ(groups[1], size_t(1));
    // 24 KB for the long strip; next to one short strip it would take 48 KB.
    FL_CHECK_EQ(largestTransfer(), wireBytes(1, 1000 * 3));
}

FL_TEST_CASE("ChannelDriverPARLIO - unsorted strips on shuffled pins keep their own data") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    const Strip strips[] = {{17, 900 * 3}, {4, 12 * 3}, {21, 300 * 3}, {2, 700 * 3},
                            {13, 33 * 3},  {7, 301 * 3}, {30, 150 * 3}, {1, 1500 * 3},
                            {26, 64 * 3},  {9, 299 * 3}};
    const fl::vector<size_t> first = sendStrips(driver, strips);
    FL_CHECK_GT(first.size(), size_t(1));
    // Within a group the pins stay in ascending order.
    for (const auto& record : ParlioPeripheralMock::instance().getTransmissionHistory()) {
        for (size_t i = 1; i < record.config.data_width; ++i) {
            const int pin = record.config.gpio_pins[i];
            if (pin >= 0) FL_CHECK_GT(pin, record.config.gpio_pins[i - 1]);
        }
    }
    for (int frame = 0; frame < 3; ++frame) {
        FL_CHECK(sendStrips(driver, strips) == first);
    }
}

FL_TEST_CASE("ChannelDriverPARLIO - strips are split further when memory is short") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    const fl::vector<Strip> strips = equalStrips(8, 300); // 58 KB as one group
    mock.setDmaAllocationLimit(32 * 1024);
    for (int frame = 0; frame < 3; ++frame) {
        FL_CHECK_EQ(sendStrips(driver, strips).size(), size_t(2));
        FL_CHECK_EQ(mock.getActiveDmaAllocationCount(), size_t(1));
    }
    mock.setDmaAllocationLimit(9 * 1024);
    FL_CHECK_EQ(sendStrips(driver, equalStrips(9, 300)).size(), size_t(9));
    // Other strips: the memory is tried again.
    mock.setDmaAllocationLimit(0);
    FL_CHECK_EQ(sendStrips(driver, equalStrips(8, 299)).size(), size_t(1));
}

FL_TEST_CASE("ChannelDriverPARLIO - groups by timing are split one by one") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    ChipsetTimingConfig other = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();
    other.reset_us += 20;
    fl::vector<Strip> strips = equalStrips(12, 200);
    ChipsetTimingConfig timings[12];
    for (size_t i = 0; i < 12; ++i) {
        timings[i] = i % 4 == 0 ? other : fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();
        if (i % 4 == 0) strips[i].bytes = 1100 * 3;
    }
    // 9 x 200 in two groups; 3 x 1100 in two.
    for (int frame = 0; frame < 2; ++frame) {
        FL_CHECK_EQ(sendStrips(driver, strips, timings).size(), size_t(4));
    }
}

FL_TEST_CASE("ChannelDriverPARLIO - only a strip too long for one transfer is sent in pieces") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    auto& mock = ParlioPeripheralMock::instance();
    const auto timing = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();
    for (int frame = 0; frame < 2; ++frame) {
        mock.clearTransmissionHistory();
        for (int pin = 1; pin <= 4; ++pin) {
            driver.enqueue(fl::ChannelData::create(
                pin, timing, fl::vector_psram<u8>((pin == 2 ? 3000 : 100) * 3, 0xA5)));
        }
        driver.show();
        waitForDriverReady(driver);
        size_t alone = 0;
        size_t together = 0;
        for (const auto& record : mock.getTransmissionHistory()) {
            (record.config.data_width == 1 ? alone : together) += 1;
        }
        FL_CHECK_EQ(together, size_t(1)); // pins 1, 3 and 4
        FL_CHECK_GT(alone, size_t(3));
    }
}

FL_TEST_CASE("ChannelDriverPARLIO - the ring sends the frame when one big buffer is not free") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    const size_t laneBytes = 1000 * 3; // 24 KB as one transfer

    mock.setDmaAllocationLimit(16 * 1024);
    for (int i = 0; i < 2; ++i) {
        const FrameResult frame = sendFrame(driver, 1, laneBytes);
        FL_CHECK_EQ(frame.errors, 0);
        FL_CHECK_GT(frame.transfers, size_t(1));
        FL_CHECK_EQ(frame.bytes, wireBytes(1, laneBytes));
        FL_CHECK_EQ(mock.getActiveDmaAllocationCount(), size_t(3));
    }

    // No room for the ring either: report it, leak nothing, recover later.
    mock.setDmaAllocationLimit(64);
    FL_CHECK_EQ(sendFrame(driver, 1, 1500 * 3).errors, 1);
    FL_CHECK_EQ(mock.getActiveDmaAllocationCount(), size_t(0));
    mock.setDmaAllocationLimit(0);
    FL_CHECK_EQ(sendFrame(driver, 1, laneBytes).transfers, size_t(1));
}

// digitalWrite() or another driver on the same pin disconnects it from PARLIO.
// The next frame used to be "sent" without a pulse on the wire.
FL_TEST_CASE("ChannelDriverPARLIO - a pin that other code used is taken back") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    FL_CHECK_EQ(sendFrame(driver, 1, 300 * 3).errors, 0);
    mock.takePins();
    FL_CHECK_EQ(sendFrame(driver, 1, 300 * 3).errors, 0);
    FL_CHECK(mock.ownsPins());
}

FL_TEST_CASE("ChannelDriverPARLIO - TM1812 must fit one transfer") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    const auto timing = fl::makeTimingConfig<fl::TIMING_TM1812_RGBWW_800KHZ>();
    size_t bytes = 120000;
    FL_SUBCASE("same waveform on a chip that tolerates pauses") {
        auto longer = timing;
        longer.reset_us = 50;
        longer.allow_gaps = true;
        FL_CHECK_GT(sendFrame(driver, 1, bytes, longer).transfers, size_t(1));
    }
    FL_SUBCASE("no contiguous DMA block") {
        bytes = 5400;
        mock.setDmaAllocationLimit(5 * 1024);
    }
    const auto rejected = sendFrame(driver, 1, bytes, timing);
    mock.setDmaAllocationLimit(0);
    FL_CHECK_EQ(rejected.transfers, size_t(0));
    FL_CHECK_EQ(rejected.errors, 1);

    const auto small = sendFrame(driver, 1, 120, timing);
    FL_CHECK_EQ(small.transfers, size_t(1));
    FL_CHECK_EQ(small.errors, 0);
}

// allow_gaps alone must reconfigure the engine: two timings that differ in
// nothing else may not share a cached setting.
FL_TEST_CASE("ChannelDriverPARLIO - a change of allow_gaps alone is applied") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    const auto gapless = fl::makeTimingConfig<fl::TIMING_TM1809_800KHZ>();
    auto tolerant = gapless;
    tolerant.allow_gaps = true;
    FL_CHECK_GT(sendFrame(driver, 1, 120000, tolerant).transfers, size_t(1));

    const auto rejected = sendFrame(driver, 1, 120000, gapless);
    FL_CHECK_EQ(rejected.transfers, size_t(0));
    FL_CHECK_EQ(rejected.errors, 1);
}

// A reset time of 0 means that the chip's value is not specified. Such a strip
// must be sent, not refused as if it latched at once.
FL_TEST_CASE("ChannelDriverPARLIO - an unspecified reset time may use several transfers") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    const auto timing = fl::makeTimingConfig<fl::TIMING_WS2815>();
    FL_REQUIRE_EQ(timing.reset_us, fl::u32(0));
    const auto frame = sendFrame(driver, 1, 120000, timing);
    FL_CHECK_GT(frame.transfers, size_t(1));
    FL_CHECK_EQ(frame.errors, 0);
    FL_CHECK(frame.ready);
    FL_CHECK_EQ(frame.bytes, fl::detail::ParlioEngine::calculatorFor(1, timing)
                                 .dmaBufferSize(120000, timing.reset_us));
}

// addLeds<TM1809/TM1812/TM1804> raises the reset time to its 280 us WAIT_TIME,
// but these chips latch after a pause of a few us (#5956).
struct Tm1809DriverTraits {
    static fl::IChannelDriver& instance() {
        static fl::ChannelDriverPARLIO driver;
        return driver;
    }
    static void registerWithManager() {}
};

FL_TEST_CASE("ChannelDriverPARLIO - addLeds TM1809 timing must fit one transfer") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    static fl::SlimBridgeController<1, fl::TIMING_TM1809_800KHZ, RGB, 280,
                                    Tm1809DriverTraits> controller;
    const auto timing = controller.channelData()->getTiming();
    FL_REQUIRE_EQ(timing.reset_us, fl::u32(280));

    const auto rejected = sendFrame(driver, 1, 120000, timing);
    FL_CHECK_EQ(rejected.transfers, size_t(0));
    FL_CHECK_EQ(rejected.errors, 1);

    const auto small = sendFrame(driver, 1, 120, timing);
    FL_CHECK_EQ(small.transfers, size_t(1));
    FL_CHECK_EQ(small.errors, 0);
}

FL_TEST_CASE("ChannelDriverPARLIO - smaller pieces are used when the usual ones are not free") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    mock.setDmaAllocationLimit(5 * 1024); // the usual pieces take 7.7 KB
    for (size_t leds : {1800, 3000}) {    // 3000 never fits one transfer
        FL_CAPTURE(leds);
        const FrameResult frame = sendFrame(driver, 1, leds * 3);
        FL_CHECK_EQ(frame.errors, 0);
        FL_CHECK_EQ(frame.bytes, wireBytes(1, leds * 3));
        FL_CHECK_EQ(mock.getStarvedCount(), size_t(0));
    }
    mock.setDmaAllocationLimit(0);
}

FL_TEST_CASE("ChannelDriverPARLIO - a driver can be destroyed after a frame without memory") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    mock.setDmaAllocationLimit(1024); // pieces that short are not tried
    {
        fl::ChannelDriverPARLIO driver;
        FL_CHECK_EQ(sendFrame(driver, 1, 2000 * 3).errors, 1);
    }
    mock.setDmaAllocationLimit(0);
}

// The line stays LOW from the end of a piece until the next one starts, so the
// next one has to be queued already (#5805).
FL_TEST_CASE("ChannelDriverPARLIO - the next piece is queued before the last one ends") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    mock.setDmaAllocationLimit(16 * 1024);
    for (size_t leds : {1000, 1800, 2720}) {
        FL_CAPTURE(leds);
        const FrameResult frame = sendFrame(driver, 1, leds * 3);
        FL_CHECK_EQ(frame.errors, 0);
        FL_CHECK_GT(frame.transfers, size_t(3));
        FL_CHECK_EQ(frame.bytes, wireBytes(1, leds * 3));
        FL_CHECK_EQ(mock.getStarvedCount(), size_t(0));
    }
    mock.setDmaAllocationLimit(0);
}

FL_TEST_CASE("ChannelDriverPARLIO - a frame whose next piece is late ends with an error") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    mock.setDmaAllocationLimit(16 * 1024);
    mock.setRefillStall(true);
    const FrameResult late = sendFrame(driver, 1, 2720 * 3);
    FL_CHECK_EQ(late.errors, 1);
    FL_CHECK_EQ(late.transfers, size_t(3)); // nothing after the gap
    mock.setRefillStall(false);
    const FrameResult next = sendFrame(driver, 1, 2720 * 3);
    FL_CHECK_EQ(next.errors, 0);
    FL_CHECK_EQ(next.bytes, wireBytes(1, 2720 * 3));
    mock.setDmaAllocationLimit(0);
}

// The queue can also run empty while the next piece is already encoded.
FL_TEST_CASE("ChannelDriverPARLIO - a piece that is encoded but not queued does not hide a pause") {
    auto& mock = ParlioPeripheralMock::instance();
    struct Case { int transmit; u32 us; bool itself; int errors; };
    const Case cases[] = {
        {1, 0, true, 1},     // the queue is empty before the next transmit()
        {4, 10, false, 0},   // it runs empty in transmit(), which returns in time
        {4, 50, false, 0},
        {4, 51, false, 1},   // or not
        {4, 5000, false, 1},
    };
    for (const Case& c : cases) {
        FL_CAPTURE(c.transmit);
        FL_CAPTURE(c.us);
        resetMockFull();
        fl::ChannelDriverPARLIO driver;
        mock.setDmaAllocationLimit(16 * 1024);
        mock.setQueueEndsInTransmit(c.transmit, c.us, c.itself);
        const FrameResult frame = sendFrame(driver, 1, 2720 * 3);
        FL_CHECK_EQ(frame.errors, c.errors);
        if (c.errors == 0) {
            FL_CHECK_EQ(frame.bytes, wireBytes(1, 2720 * 3));
        } else {
            FL_CHECK_EQ(frame.transfers, static_cast<size_t>(c.transmit)); // nothing after the pause
        }
        const FrameResult next = sendFrame(driver, 1, 2720 * 3);
        FL_CHECK_EQ(next.errors, 0);
        FL_CHECK_EQ(next.bytes, wireBytes(1, 2720 * 3));
    }
    resetMockFull();
}

FL_TEST_CASE("ChannelDriverPARLIO - pieces of the shortest length are tried before giving up") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::ChannelDriverPARLIO driver;
    mock.setDmaAllocationLimit(1792); // halving 7,616 bytes goes from 1,920 to 960
    const FrameResult frame = sendFrame(driver, 1, 2720 * 3);
    FL_CHECK_EQ(frame.errors, 0);
    FL_CHECK_EQ(frame.bytes, wireBytes(1, 2720 * 3));
    resetMockFull();
}

// On an ESP32-C6 a frame of more than three ring buffers used to hang: poll()
// encoded the next piece into the buffer the DMA was still sending. A frame of
// exactly three was credited with the wrong piece's size, so it could hang too.
FL_TEST_CASE("ParlioEngine - a streamed frame survives polling while it is sent") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    auto& engine = ParlioEngine::getInstance();
    const auto timing = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();

    struct Case { size_t width; size_t leds; };
    const Case cases[] = {{1, 2721}, {1, 3000}, {4, 700}, {8, 340}, {8, 354},
                          {8, 400}, {8, 450}, {8, 2000}};
    for (const Case& c : cases) {
        FL_CAPTURE(c.width);
        FL_CAPTURE(c.leds);
        const size_t laneBytes = c.leds * 3;
        fl::vector<int> pins;
        for (size_t i = 0; i < c.width; ++i) pins.push_back(static_cast<int>(i) + 1);
        fl::vector<u8> scratch(laneBytes * c.width);
        for (size_t i = 0; i < scratch.size(); ++i) scratch[i] = static_cast<u8>(i * 31 + i / 256);

        auto waveform = [&](bool holdTransfers) {
            mock.clearTransmissionHistory();
            mock.setHoldTransfers(holdTransfers);
            FL_REQUIRE(engine.initialize(c.width, pins, timing, c.leds));
            // The stub build polls and delays in here until the frame is out.
            FL_REQUIRE(engine.beginTransmission(scratch.data(), scratch.size(), c.width, laneBytes));
            FL_REQUIRE(engine.poll() == ParlioEngineState::READY);
            fl::vector<u8> out;
            for (const auto& record : mock.getTransmissionHistory()) {
                out.insert(out.end(), record.buffer_copy.begin(), record.buffer_copy.end());
            }
            return out;
        };
        const fl::vector<u8> expected = waveform(false);
        FL_CHECK_GT(mock.getTransmissionHistory().size(), size_t(1));
        const fl::vector<u8> polled = waveform(true);
        FL_CHECK_EQ(polled.size(), expected.size());
        FL_CHECK(polled == expected);
    }
    mock.setHoldTransfers(false);
}

FL_TEST_CASE("ChannelDriverPARLIO - a strip shortened to one transfer leaves the ring") {
    resetMockFull();
    fl::ChannelDriverPARLIO driver;
    FL_CHECK_GT(sendFrame(driver, 1, 3000 * 3).transfers, size_t(1));
    FL_CHECK_EQ(sendFrame(driver, 1, 1000 * 3).transfers, size_t(1));
    // A shorter frame reuses the larger buffer.
    FL_CHECK_EQ(sendFrame(driver, 1, 100 * 3).transfers, size_t(1));
    FL_CHECK_EQ(ParlioPeripheralMock::instance().getActiveDmaAllocationCount(), size_t(1));
}

FL_TEST_CASE("ParlioBufferCalculator - consistency across data widths") {
    size_t input_bytes = 30;
    uint32_t reset_us = 80;

    ParlioBufferCalculator calc1{1};
    ParlioBufferCalculator calc2{2};
    ParlioBufferCalculator calc4{4};
    ParlioBufferCalculator calc8{8};
    ParlioBufferCalculator calc16{16};

    size_t size1 = calc1.dmaBufferSize(input_bytes, reset_us);
    size_t size2 = calc2.dmaBufferSize(input_bytes, reset_us);
    size_t size4 = calc4.dmaBufferSize(input_bytes, reset_us);
    size_t size8 = calc8.dmaBufferSize(input_bytes, reset_us);
    size_t size16 = calc16.dmaBufferSize(input_bytes, reset_us);

    FL_CHECK(size1 < size2);
    FL_CHECK(size2 < size4);
    FL_CHECK(size4 < size8);
    FL_CHECK(size8 < size16);

    FL_CHECK(size2 > size1 * 1.5);
    FL_CHECK(size4 > size2 * 1.5);
    FL_CHECK(size8 > size4 * 1.5);
    FL_CHECK(size16 > size8 * 1.5);
}

FL_TEST_CASE("ParlioBufferCalculator - buffer overflow scenario from BUG-006") {
    ParlioBufferCalculator calc{4};

    size_t num_leds_per_lane = 5;
    size_t num_lanes = 4;
    size_t bytes_per_led = 3;
    size_t lane_stride = num_leds_per_lane * bytes_per_led;
    size_t total_bytes = lane_stride * num_lanes;

    FL_CHECK(lane_stride == 15);
    FL_CHECK(total_bytes == 60);

    size_t dma_size = calc.dmaBufferSize(total_bytes, 0);
    FL_CHECK(dma_size == 1952);

    FL_CHECK(lane_stride == 15);
    FL_CHECK(total_bytes == 60);
}

FL_TEST_CASE("ParlioBufferCalculator - buffer overflow scenario from BUG-007") {
    ParlioBufferCalculator calc{2};

    size_t num_leds_per_lane = 5;
    size_t num_lanes = 2;
    size_t bytes_per_led = 3;
    size_t lane_stride = num_leds_per_lane * bytes_per_led;
    size_t total_bytes = lane_stride * num_lanes;

    FL_CHECK(lane_stride == 15);
    FL_CHECK(total_bytes == 30);

    size_t dma_size = calc.dmaBufferSize(total_bytes, 0);
    FL_CHECK(dma_size == 496);
}

//=============================================================================
// Timing Config Change Reinitialization
// Verifies that switching between different clockless timing configs
// (the !config_matches path in ParlioEngine::initialize) properly frees
// old ring buffers before allocating new ones, preventing peak memory
// doubling that would fail on memory-constrained devices like ESP32-C6.
//=============================================================================

FL_TEST_CASE("ParlioEngine - reinitialize with different timing config") {
    resetMockHistory();

    auto& engine = ParlioEngine::getInstance();

    // Timing A: WS2812-800KHZ (T1=250, T2=625, T3=375)
    auto timingA = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    // Timing B: WS2812B-V5 (T1=225, T2=355, T3=645) — different T values
    auto timingB = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();

    // Confirm the timings actually differ (the test is meaningless if they match)
    FL_REQUIRE(timingA.t1_ns != timingB.t1_ns);

    fl::vector<int> pins = {1};

    // First init with timing A
    bool ok = engine.initialize(1, pins, timingA, 10);
    FL_REQUIRE(ok);

    // Transmit with timing A
    u8 data[3] = {0xFF, 0x00, 0xAA};
    ok = engine.beginTransmission(data, 3, 1, 3);
    FL_REQUIRE(ok);

    resetMockHistory();

    // Re-init with timing B (triggers !config_matches path)
    ok = engine.initialize(1, pins, timingB, 10);
    FL_REQUIRE(ok);

    // Transmit again — should succeed with new timing
    ok = engine.beginTransmission(data, 3, 1, 3);
    FL_REQUIRE(ok);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_CHECK(history.size() > 0);
    FL_CHECK(history[0].buffer_copy.size() > 0);
}

FL_TEST_CASE("ParlioEngine - 4-lane timing config switch succeeds") {
    resetMockHistory();

    auto& engine = ParlioEngine::getInstance();

    auto timingA = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    auto timingB = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();

    fl::vector<int> pins = {1, 2, 3, 4};
    const size_t maxLeds = 100;
    const size_t bytesPerLane = maxLeds * 3;
    const size_t totalBytes = bytesPerLane * 4;

    // Allocate scratch buffer (4 lanes × 100 LEDs × 3 bytes)
    fl::vector<u8> scratch(totalBytes, 0xAA);

    // Init and transmit with timing A
    bool ok = engine.initialize(4, pins, timingA, maxLeds);
    FL_REQUIRE(ok);
    ok = engine.beginTransmission(scratch.data(), totalBytes, 4, bytesPerLane);
    FL_REQUIRE(ok);

    resetMockHistory();

    // Switch to timing B (different config — triggers full reinitialization)
    ok = engine.initialize(4, pins, timingB, maxLeds);
    FL_REQUIRE(ok);

    // Transmit with new timing — must succeed (old ring buffers freed first)
    ok = engine.beginTransmission(scratch.data(), totalBytes, 4, bytesPerLane);
    FL_REQUIRE(ok);

    auto& mock = ParlioPeripheralMock::instance();
    const auto& history = mock.getTransmissionHistory();
    FL_CHECK(history.size() > 0);
}

FL_TEST_CASE("ParlioEngine - repeated timing switches all succeed") {
    resetMockHistory();

    auto& engine = ParlioEngine::getInstance();

    auto timingA = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    auto timingB = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();

    fl::vector<int> pins = {1, 2, 3, 4};
    const size_t maxLeds = 50;
    const size_t bytesPerLane = maxLeds * 3;
    const size_t totalBytes = bytesPerLane * 4;
    fl::vector<u8> scratch(totalBytes, 0x55);

    // Switch back and forth 4 times (A→B→A→B)
    ChipsetTimingConfig timings[] = {timingA, timingB, timingA, timingB};
    for (int i = 0; i < 4; i++) {
        bool ok = engine.initialize(4, pins, timings[i], maxLeds);
        FL_REQUIRE(ok);

        resetMockHistory();
        ok = engine.beginTransmission(scratch.data(), totalBytes, 4, bytesPerLane);
        FL_REQUIRE(ok);

        auto& mock = ParlioPeripheralMock::instance();
        const auto& history = mock.getTransmissionHistory();
        FL_CHECK(history.size() > 0);
    }
}

FL_TEST_CASE("ParlioEngine - LED count growth reallocates ring buffers") {
    resetMockHistory();

    auto& engine = ParlioEngine::getInstance();
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();
    fl::vector<int> pins = {1, 2, 3, 4};

    // Init with small LED count
    bool ok = engine.initialize(4, pins, timing, 10);
    FL_REQUIRE(ok);

    fl::vector<u8> smallScratch(10 * 3 * 4, 0xCC);
    ok = engine.beginTransmission(smallScratch.data(), smallScratch.size(), 4, 10 * 3);
    FL_REQUIRE(ok);

    resetMockHistory();

    // Re-init with larger LED count (same timing — config_matches=true,
    // but maxLedsPerChannel > mMaxLedsPerChannel triggers reallocation)
    ok = engine.initialize(4, pins, timing, 100);
    FL_REQUIRE(ok);

    fl::vector<u8> largeScratch(100 * 3 * 4, 0xDD);
    ok = engine.beginTransmission(largeScratch.data(), largeScratch.size(), 4, 100 * 3);
    FL_REQUIRE(ok);

    auto& mock5 = ParlioPeripheralMock::instance();
    const auto& history5 = mock5.getTransmissionHistory();
    FL_CHECK(history5.size() > 0);
}

//=============================================================================
// Wave3 Encoding Tests
//=============================================================================

// --- Eligibility tests ---

FL_TEST_CASE("Wave3 eligibility - WS2812 eligible") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    FL_CHECK(fl::canUseWave3(timing));
}

FL_TEST_CASE("Wave3 eligibility - SK6812 eligible") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_SK6812>();
    FL_CHECK(fl::canUseWave3(timing));
}

FL_TEST_CASE("Wave3 eligibility - WS2812B Mini V3 NOT eligible") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812B_MINI_V3>();
    FL_CHECK(!fl::canUseWave3(timing));
}

FL_TEST_CASE("Wave3 eligibility - WS2811 400KHz NOT eligible") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2811_400KHZ>();
    FL_CHECK(!fl::canUseWave3(timing));
}

FL_TEST_CASE("Wave3 eligibility - WS2815 NOT eligible") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2815>();
    FL_CHECK(!fl::canUseWave3(timing));
}

FL_TEST_CASE("Wave3 eligibility - SM16824E eligible") {
    // With the datasheet-aligned timing (300/600/300, see issue #3203),
    // SM16824E shares the WS2811-800kHz Wave3-eligible profile.
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_SM16824E>();
    FL_CHECK(fl::canUseWave3(timing));
}

FL_TEST_CASE("Wave3 eligibility - GW6205 800KHz eligible") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_GW6205_800KHZ>();
    FL_CHECK(fl::canUseWave3(timing));
}

FL_TEST_CASE("Wave3 eligibility - WS2813 eligible") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2813>();
    FL_CHECK(fl::canUseWave3(timing));
}

FL_TEST_CASE("Wave3 eligibility - TM1814 eligible") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_TM1814>();
    FL_CHECK(fl::canUseWave3(timing));
}

// --- Clock frequency tests ---

FL_TEST_CASE("Wave3 clock frequency - WS2812") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    u32 freq = fl::wave3ClockFrequencyHz(timing);
    FL_CHECK_EQ(freq, (u32)2400000);
}

FL_TEST_CASE("Wave3 clock frequency - SK6812") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_SK6812>();
    u32 freq = fl::wave3ClockFrequencyHz(timing);
    FL_CHECK_EQ(freq, (u32)2500000);
}

FL_TEST_CASE("Wave3 clock frequency - GW6205 800KHz") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_GW6205_800KHZ>();
    u32 freq = fl::wave3ClockFrequencyHz(timing);
    FL_CHECK_EQ(freq, (u32)2500000);
}

// --- LUT tests ---

FL_TEST_CASE("Wave3 LUT - nibble 0b0000 encodes to 100_100_100_100") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);
    // 0b0000: all bit-0 patterns -> 100_100_100_100 = 0x924
    FL_CHECK_EQ(lut.lut[0x0], (u16)0x924);
}

FL_TEST_CASE("Wave3 LUT - nibble 0b1111 encodes to 110_110_110_110") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);
    // 0b1111: all bit-1 patterns -> 110_110_110_110 = 0xDB6
    FL_CHECK_EQ(lut.lut[0xF], (u16)0xDB6);
}

FL_TEST_CASE("Wave3 LUT - nibble 0b1010 mixed pattern") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);
    // 0b1010: bit3=1->110, bit2=0->100, bit1=1->110, bit0=0->100
    // Binary: 110 100 110 100 = 0xD34
    FL_CHECK_EQ(lut.lut[0xA], (u16)0xD34);
}

// --- Single-byte encoding tests ---

FL_TEST_CASE("Wave3 encoding - byte 0xFF all ones") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);

    u8 output[sizeof(fl::Wave3Byte)];
    fl::wave3(0xFF, lut, output);

    // 0xFF: high nibble=0xF->0xDB6, low nibble=0xF->0xDB6
    // 24 bits = high[11:0] low[11:0] = 0xDB6_DB6
    // byte[0] = high[11:4] = 0xDB
    // byte[1] = high[3:0] low[11:8] = 0x6D
    // byte[2] = low[7:0] = 0xB6
    FL_CHECK_EQ(output[0], (u8)0xDB);
    FL_CHECK_EQ(output[1], (u8)0x6D);
    FL_CHECK_EQ(output[2], (u8)0xB6);
}

FL_TEST_CASE("Wave3 encoding - byte 0x00 all zeros") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);

    u8 output[sizeof(fl::Wave3Byte)];
    fl::wave3(0x00, lut, output);

    // 0x00: high nibble=0x0->0x924, low nibble=0x0->0x924
    // 24 bits = 0x924_924
    // byte[0] = 0x92
    // byte[1] = 0x49
    // byte[2] = 0x24
    FL_CHECK_EQ(output[0], (u8)0x92);
    FL_CHECK_EQ(output[1], (u8)0x49);
    FL_CHECK_EQ(output[2], (u8)0x24);
}

FL_TEST_CASE("Wave3 encoding - byte 0xAA alternating") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);

    u8 output[sizeof(fl::Wave3Byte)];
    fl::wave3(0xAA, lut, output);

    // 0xAA: high nibble=0xA->0xD34, low nibble=0xA->0xD34
    // byte[0] = 0xD3
    // byte[1] = 0x4D
    // byte[2] = 0x34
    FL_CHECK_EQ(output[0], (u8)0xD3);
    FL_CHECK_EQ(output[1], (u8)0x4D);
    FL_CHECK_EQ(output[2], (u8)0x34);
}

// --- Transpose roundtrip tests ---

FL_TEST_CASE("Wave3 transpose roundtrip - 2 lanes") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);

    u8 lanes[2] = {0xAB, 0xCD};
    u8 transposed[2 * sizeof(fl::Wave3Byte)];
    fl::wave3Transpose_2(reinterpret_cast<const u8(&)[2]>(lanes), lut,
                         reinterpret_cast<u8(&)[2 * sizeof(fl::Wave3Byte)]>(transposed));

    u8 untransposed[2 * sizeof(fl::Wave3Byte)];
    fl::wave3Untranspose_2(
        reinterpret_cast<const u8(&)[2 * sizeof(fl::Wave3Byte)]>(transposed),
        reinterpret_cast<u8(&)[2 * sizeof(fl::Wave3Byte)]>(untransposed));

    u8 expected_lane0[sizeof(fl::Wave3Byte)];
    u8 expected_lane1[sizeof(fl::Wave3Byte)];
    fl::wave3(0xAB, lut, expected_lane0);
    fl::wave3(0xCD, lut, expected_lane1);

    for (size_t i = 0; i < sizeof(fl::Wave3Byte); i++) {
        FL_CHECK_EQ(untransposed[i], expected_lane0[i]);
        FL_CHECK_EQ(untransposed[sizeof(fl::Wave3Byte) + i], expected_lane1[i]);
    }
}

FL_TEST_CASE("Wave3 transpose roundtrip - 4 lanes") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);

    u8 lanes[4] = {0x11, 0x22, 0x33, 0x44};
    u8 transposed[4 * sizeof(fl::Wave3Byte)];
    fl::wave3Transpose_4(reinterpret_cast<const u8(&)[4]>(lanes), lut,
                         reinterpret_cast<u8(&)[4 * sizeof(fl::Wave3Byte)]>(transposed));

    u8 untransposed[4 * sizeof(fl::Wave3Byte)];
    fl::wave3Untranspose_4(
        reinterpret_cast<const u8(&)[4 * sizeof(fl::Wave3Byte)]>(transposed),
        reinterpret_cast<u8(&)[4 * sizeof(fl::Wave3Byte)]>(untransposed));

    for (int lane = 0; lane < 4; lane++) {
        u8 expected[sizeof(fl::Wave3Byte)];
        fl::wave3(lanes[lane], lut, expected);
        for (size_t i = 0; i < sizeof(fl::Wave3Byte); i++) {
            FL_CHECK_EQ(untransposed[lane * sizeof(fl::Wave3Byte) + i], expected[i]);
        }
    }
}

FL_TEST_CASE("Wave3 transpose roundtrip - 8 lanes") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);

    u8 lanes[8] = {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB, 0xCD, 0xEF};
    u8 transposed[8 * sizeof(fl::Wave3Byte)];
    fl::wave3Transpose_8(reinterpret_cast<const u8(&)[8]>(lanes), lut,
                         reinterpret_cast<u8(&)[8 * sizeof(fl::Wave3Byte)]>(transposed));

    u8 untransposed[8 * sizeof(fl::Wave3Byte)];
    fl::wave3Untranspose_8(
        reinterpret_cast<const u8(&)[8 * sizeof(fl::Wave3Byte)]>(transposed),
        reinterpret_cast<u8(&)[8 * sizeof(fl::Wave3Byte)]>(untransposed));

    for (int lane = 0; lane < 8; lane++) {
        u8 expected[sizeof(fl::Wave3Byte)];
        fl::wave3(lanes[lane], lut, expected);
        for (size_t i = 0; i < sizeof(fl::Wave3Byte); i++) {
            FL_CHECK_EQ(untransposed[lane * sizeof(fl::Wave3Byte) + i], expected[i]);
        }
    }
}

FL_TEST_CASE("Wave3 transpose roundtrip - 16 lanes") {
    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);

    u8 lanes[16] = {0x00, 0x11, 0x22, 0x33, 0x44, 0x55, 0x66, 0x77,
                    0x88, 0x99, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF};
    u8 transposed[16 * sizeof(fl::Wave3Byte)];
    fl::wave3Transpose_16(reinterpret_cast<const u8(&)[16]>(lanes), lut,
                          reinterpret_cast<u8(&)[16 * sizeof(fl::Wave3Byte)]>(transposed));

    u8 untransposed[16 * sizeof(fl::Wave3Byte)];
    fl::wave3Untranspose_16(
        reinterpret_cast<const u8(&)[16 * sizeof(fl::Wave3Byte)]>(transposed),
        reinterpret_cast<u8(&)[16 * sizeof(fl::Wave3Byte)]>(untransposed));

    for (int lane = 0; lane < 16; lane++) {
        u8 expected[sizeof(fl::Wave3Byte)];
        fl::wave3(lanes[lane], lut, expected);
        for (size_t i = 0; i < sizeof(fl::Wave3Byte); i++) {
            FL_CHECK_EQ(untransposed[lane * sizeof(fl::Wave3Byte) + i], expected[i]);
        }
    }
}

// --- Output size tests ---

FL_TEST_CASE("Wave3 output sizes match expected") {
    FL_CHECK_EQ(sizeof(fl::Wave3Byte), (size_t)3);
    FL_CHECK_EQ(2 * sizeof(fl::Wave3Byte), (size_t)6);
    FL_CHECK_EQ(4 * sizeof(fl::Wave3Byte), (size_t)12);
    FL_CHECK_EQ(8 * sizeof(fl::Wave3Byte), (size_t)24);
    FL_CHECK_EQ(16 * sizeof(fl::Wave3Byte), (size_t)48);
}

//=============================================================================
// Wave3 Integration Tests (Engine + Mock)
//=============================================================================

FL_TEST_CASE("Wave3 integration - WS2812 selects wave3 mode") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();
    bool init_ok = driver.initialize(1, pins, timing, 10);
    FL_REQUIRE(init_ok);

    // Verify clock frequency is wave3 clock (2.4 MHz for WS2812)
    auto& mock6 = ParlioPeripheralMock::instance();
    const auto& config6 = mock6.getConfig();
    // WS2812: period = 350 + 800 + 450 = 1600ns, clock = 3e9/1600 = 1875000
    FL_CHECK(config6.clock_freq_hz != 8000000);  // NOT wave8 clock
    FL_CHECK(config6.clock_freq_hz > 0);
}

FL_TEST_CASE("Wave3 integration - WS2812B_V5 falls back to wave8") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    // WS2812B-V5: T1=225, T2=355, T3=645 — NOT wave3 eligible
    ChipsetTimingConfig timing(225, 355, 645, 280, "WS2812B_V5");
    bool init_ok = driver.initialize(1, pins, timing, 10);
    FL_REQUIRE(init_ok);

    // Verify clock frequency is wave8 clock (8 MHz)
    auto& mock7 = ParlioPeripheralMock::instance();
    const auto& config7 = mock7.getConfig();
    FL_CHECK_EQ(config7.clock_freq_hz, (u32)6530612);  // wave8 clock derived from WS2812B_V5 timing: 8e9 / 1225 ns (FastLED#3586)
}

FL_TEST_CASE("Wave8 integration - WS2811 400KHz derives 3.2MHz clock") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing =
        fl::makeTimingConfig<fl::TIMING_WS2811_400KHZ>();
    bool init_ok = driver.initialize(1, pins, timing, 10);
    FL_REQUIRE(init_ok);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK_EQ(mock.getConfig().clock_freq_hz, (u32)3200000);
}

FL_TEST_CASE("Wave3 integration - transmit produces correct output size") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();  // wave3 eligible
    size_t num_leds = 5;
    size_t num_bytes = num_leds * 3;
    bool init_ok = driver.initialize(1, pins, timing, num_leds);
    FL_REQUIRE(init_ok);

    fl::vector<uint8_t> scratch(num_bytes);
    for (size_t i = 0; i < num_bytes; i++) {
        scratch[i] = static_cast<uint8_t>(i & 0xFF);
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), num_bytes, 1, num_bytes);
    FL_REQUIRE(tx_ok);

    auto& mock8 = ParlioPeripheralMock::instance();
    const auto& history8 = mock8.getTransmissionHistory();
    FL_CHECK(history8.size() > 0);

    // Total bits should reflect wave3 expansion (3 ticks per bit, not 8)
    size_t total_bits = 0;
    for (const auto& tx : history8) {
        total_bits += tx.bit_count;
    }
    // Minimum: num_bytes × 8 bits × 3 ticks/bit = num_bytes × 24
    size_t expected_min_bits = num_bytes * 8 * 3;
    FL_CHECK(total_bits >= expected_min_bits);
}

//=============================================================================
// Wave3/Wave8 Mode Switch Corner Cases
//=============================================================================

FL_TEST_CASE("PARLIO mode switches preserve the encoded waveform") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();
    auto& mock = ParlioPeripheralMock::instance();
    fl::vector<int> pins = {1};
    u8 source[] = {0x00, 0x96, 0xff};

    for (unsigned pass = 0; pass < 4; ++pass) {
        const bool wave3 = (pass % 2) == 0;
        ChipsetTimingConfig timing = wave3 ? getWS2812Timing()
            : ChipsetTimingConfig(225, 355, 645, 280, "WS2812B_V5");
        FL_REQUIRE(driver.initialize(1, pins, timing, 1));
        mock.clearTransmissionHistory();
        FL_REQUIRE(driver.beginTransmission(source, sizeof(source), 1, sizeof(source)));

        ChipsetTiming reference = {};
        reference.T1 = timing.t1_ns;
        reference.T2 = timing.t2_ns;
        reference.T3 = timing.t3_ns;
        reference.RESET = timing.reset_us;
        fl::vector<u8> expected;
        for (u8 byte : source) {
            if (wave3) {
                const auto lut = buildWave3ExpansionLUT(reference);
                Wave3Byte encoded;
                wave3_convert_byte_to_wave3byte(byte, lut, &encoded);
                for (u8 value : encoded.data) expected.push_back(value);
            } else {
                const auto lut = buildWave8ByteExpansionLUT(buildWave8ExpansionLUT(reference));
                Wave8Byte encoded;
                wave8_expand_byte(byte, lut, &encoded);
                for (const auto& symbol : encoded.symbols) expected.push_back(symbol.data);
            }
        }
        const auto& history = mock.getTransmissionHistory();
        FL_REQUIRE_FALSE(history.empty());
        const auto& bytes = history.front().buffer_copy;
        FL_REQUIRE_GE(bytes.size(), expected.size());
        for (fl::size i = 0; i < expected.size(); ++i) {
            FL_CHECK_EQ(bytes[i], expected[i]);
        }
        FL_CHECK_EQ(driver.poll(), ParlioEngineState::READY);
    }
}

// WS2813 and WS2814 request the same T1/T2/T3, but only the WS2813 datasheet
// accepts the pulses wave3 makes of it (FastLED#5764).
FL_TEST_CASE("Wave3 integration - datasheet limits choose the encoding") {
    resetMockHistory();
    auto& engine = ParlioEngine::getInstance();
    auto& mock = ParlioPeripheralMock::instance();
    fl::vector<int> pins = {1};

    FL_REQUIRE(engine.initialize(1, pins, fl::makeTimingConfig<fl::TIMING_WS2813>(), 1));
    FL_CHECK_EQ(mock.getConfig().clock_freq_hz, (u32)2343750); // 3 ticks per 1280 ns

    FL_REQUIRE(engine.initialize(1, pins, fl::makeTimingConfig<fl::TIMING_WS2814>(), 1));
    FL_CHECK_EQ(mock.getConfig().clock_freq_hz, (u32)6250000); // 8 ticks per 1280 ns

    FL_REQUIRE(engine.initialize(1, pins, fl::makeTimingConfig<fl::TIMING_WS2813>(), 1));
    FL_CHECK_EQ(mock.getConfig().clock_freq_hz, (u32)2343750);
}

FL_TEST_CASE("Wave3 corner case - mode switch wave3 to wave8") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};

    // First: init with WS2812 (wave3)
    ChipsetTimingConfig timing_ws2812 = getWS2812Timing();
    bool init_ok = driver.initialize(1, pins, timing_ws2812, 10);
    FL_REQUIRE(init_ok);

    auto& mock9 = ParlioPeripheralMock::instance();
    u32 wave3_clock = mock9.getConfig().clock_freq_hz;
    FL_CHECK(wave3_clock != 8000000);  // Should be wave3 clock

    // Second: reinit with WS2812B_V5 (wave8) — different timing forces reinit
    ChipsetTimingConfig timing_v5(225, 355, 645, 280, "WS2812B_V5");
    init_ok = driver.initialize(1, pins, timing_v5, 10);
    FL_REQUIRE(init_ok);

    u32 wave8_clock = mock9.getConfig().clock_freq_hz;
    FL_CHECK_EQ(wave8_clock, (u32)6530612);  // wave8 clock derived from WS2812B_V5 timing: 8e9 / 1225 ns (FastLED#3586)  // Should be wave8 clock

    // Verify transmission works in wave8 mode
    uint8_t scratch[15] = {0xFF, 0xAA, 0x55, 0xF0, 0x0F,
                           0xC3, 0x3C, 0x99, 0x66, 0x11,
                           0x22, 0x33, 0x44, 0x55, 0x66};
    bool tx_ok = driver.beginTransmission(scratch, 15, 1, 15);
    FL_CHECK(tx_ok);
}

FL_TEST_CASE("Wave3 corner case - mode switch wave8 to wave3") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};

    // First: init with WS2812B_V5 (wave8)
    ChipsetTimingConfig timing_v5(225, 355, 645, 280, "WS2812B_V5");
    bool init_ok = driver.initialize(1, pins, timing_v5, 10);
    FL_REQUIRE(init_ok);

    auto& mock10 = ParlioPeripheralMock::instance();
    FL_CHECK_EQ(mock10.getConfig().clock_freq_hz, (u32)6530612);  // wave8 clock derived from WS2812B_V5 timing: 8e9 / 1225 ns (FastLED#3586)

    // Second: reinit with WS2812 (wave3) — different timing forces reinit
    ChipsetTimingConfig timing_ws2812 = getWS2812Timing();
    init_ok = driver.initialize(1, pins, timing_ws2812, 10);
    FL_REQUIRE(init_ok);

    u32 wave3_clock = mock10.getConfig().clock_freq_hz;
    FL_CHECK(wave3_clock != 8000000);  // Should now be wave3 clock

    // Verify transmission works in wave3 mode
    uint8_t scratch[15] = {0xFF, 0xAA, 0x55, 0xF0, 0x0F,
                           0xC3, 0x3C, 0x99, 0x66, 0x11,
                           0x22, 0x33, 0x44, 0x55, 0x66};
    bool tx_ok = driver.beginTransmission(scratch, 15, 1, 15);
    FL_CHECK(tx_ok);
}

FL_TEST_CASE("Wave3 corner case - same timing reinit no reallocation") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    // Init twice with same timing — should not trigger full reinit
    bool init_ok1 = driver.initialize(1, pins, timing, 10);
    FL_REQUIRE(init_ok1);

    bool init_ok2 = driver.initialize(1, pins, timing, 10);
    FL_REQUIRE(init_ok2);

    // Verify engine is functional
    uint8_t scratch[15] = {0xFF, 0xAA, 0x55, 0xF0, 0x0F,
                           0xC3, 0x3C, 0x99, 0x66, 0x11,
                           0x22, 0x33, 0x44, 0x55, 0x66};
    bool tx_ok = driver.beginTransmission(scratch, 15, 1, 15);
    FL_CHECK(tx_ok);
}

FL_TEST_CASE("Wave3 corner case - ring buffer reallocation on LED increase") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1};
    ChipsetTimingConfig timing = getWS2812Timing();

    // Init with small LED count
    bool init_ok1 = driver.initialize(1, pins, timing, 10);
    FL_REQUIRE(init_ok1);

    // Reinit with larger LED count — should reallocate ring buffers
    bool init_ok2 = driver.initialize(1, pins, timing, 100);
    FL_REQUIRE(init_ok2);

    // Verify larger transmission works
    size_t num_bytes = 100 * 3;
    fl::vector<uint8_t> scratch(num_bytes);
    for (size_t i = 0; i < num_bytes; i++) {
        scratch[i] = static_cast<uint8_t>(i & 0xFF);
    }
    bool tx_ok = driver.beginTransmission(scratch.data(), num_bytes, 1, num_bytes);
    FL_CHECK(tx_ok);
}

FL_TEST_CASE("Wave3 corner case - mock reset between modes") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();
    auto& mock11 = ParlioPeripheralMock::instance();

    fl::vector<int> pins = {1};

    // Init wave3 mode
    ChipsetTimingConfig timing_ws2812 = getWS2812Timing();
    bool init_ok = driver.initialize(1, pins, timing_ws2812, 10);
    FL_REQUIRE(init_ok);
    FL_CHECK(mock11.getConfig().clock_freq_hz != 8000000);

    // Reset mock — simulates hardware reset
    mock11.reset();

    // Reinit with wave8 mode
    ChipsetTimingConfig timing_v5(225, 355, 645, 280, "WS2812B_V5");
    init_ok = driver.initialize(1, pins, timing_v5, 10);
    FL_REQUIRE(init_ok);
    FL_CHECK_EQ(mock11.getConfig().clock_freq_hz, (u32)6530612);  // wave8 clock derived from WS2812B_V5 timing: 8e9 / 1225 ns (FastLED#3586)

    // Verify transmission works after reset+reinit
    uint8_t scratch[15] = {0xFF, 0xAA, 0x55, 0xF0, 0x0F,
                           0xC3, 0x3C, 0x99, 0x66, 0x11,
                           0x22, 0x33, 0x44, 0x55, 0x66};
    bool tx_ok = driver.beginTransmission(scratch, 15, 1, 15);
    FL_CHECK(tx_ok);
}

FL_TEST_CASE("Wave3 integration - multi-lane wave3 transmission") {
    resetMockHistory();
    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2, 3, 4};
    ChipsetTimingConfig timing = getWS2812Timing();  // wave3 eligible

    size_t num_leds = 10;
    size_t num_bytes_per_lane = num_leds * 3;
    bool init_ok = driver.initialize(4, pins, timing, num_leds);
    FL_REQUIRE(init_ok);

    // Verify wave3 clock is used
    auto& mock12 = ParlioPeripheralMock::instance();
    FL_CHECK(mock12.getConfig().clock_freq_hz != 8000000);

    // Create multi-lane scratch buffer
    fl::vector<uint8_t> scratch(num_bytes_per_lane * 4);
    for (size_t i = 0; i < scratch.size(); i++) {
        scratch[i] = static_cast<uint8_t>((i * 7 + 13) & 0xFF);
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), num_bytes_per_lane * 4,
                                           4, num_bytes_per_lane);
    FL_CHECK(tx_ok);
}

//=============================================================================
// Issue #2204: PARLIO 5-8 lane bug tests
//=============================================================================

FL_TEST_CASE("ParlioEngine - 6 lanes pads to 8 with dummy pins and mActualChannels=6") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    // 6 real pins → selectDataWidth returns 8 → 2 dummy pins padded with -1
    fl::vector<int> pins = {1, 2, 3, 4, 5, 6, -1, -1};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_leds = 5;
    bool init_ok = driver.initialize(8, pins, timing, num_leds);
    FL_REQUIRE(init_ok);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK_EQ(mock.getConfig().data_width, (size_t)8);

    // The engine should count only 6 real channels, not 8
    // Verify by transmitting: only 6 lanes of LED data, dummy lanes get zeros
    size_t lane_stride = num_leds * 3;
    size_t total_bytes = 8 * lane_stride; // 8 lanes in buffer (including dummies)
    fl::vector<uint8_t> scratch(total_bytes, 0);

    // Fill only the 6 real lanes with known data
    for (size_t lane = 0; lane < 6; lane++) {
        for (size_t i = 0; i < lane_stride; i++) {
            scratch[lane * lane_stride + i] = static_cast<uint8_t>((lane + 1) * 0x11);
        }
    }
    // Lanes 6-7 remain zero (dummy)

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, 8, lane_stride);
    FL_REQUIRE(tx_ok);

    // Complete transmission
    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 200 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) break;
        if (state == ParlioEngineState::DRAINING) delay(1);
    }
    FL_CHECK(state == ParlioEngineState::READY);

    // Verify we got DMA output without crash (the old bug would read past buffer)
    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);
    FL_CHECK(history[0].buffer_copy.size() > 0);
    FL_CHECK(history[0].bit_count > 0);
}

FL_TEST_CASE("ParlioEngine - 5 lanes pads to 8 with 3 dummy pins") {
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {10, 11, 12, 13, 14, -1, -1, -1};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_leds = 3;
    bool init_ok = driver.initialize(8, pins, timing, num_leds);
    FL_REQUIRE(init_ok);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK_EQ(mock.getConfig().data_width, (size_t)8);

    size_t lane_stride = num_leds * 3;
    size_t total_bytes = 8 * lane_stride;
    fl::vector<uint8_t> scratch(total_bytes, 0);

    for (size_t lane = 0; lane < 5; lane++) {
        for (size_t i = 0; i < lane_stride; i++) {
            scratch[lane * lane_stride + i] = 0xFF;
        }
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, 8, lane_stride);
    FL_REQUIRE(tx_ok);

    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 200 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) break;
        if (state == ParlioEngineState::DRAINING) delay(1);
    }
    FL_CHECK(state == ParlioEngineState::READY);

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);
    FL_CHECK(history[0].buffer_copy.size() > 0);
}

FL_TEST_CASE("Wave8 transpose 8 lanes - byte order produces correct temporal waveform") {
    // Issue #2204 Bug 2: Without byte reversal in wave8_transpose_8,
    // the Hacker's Delight transpose puts bit 0 (last pulse) at output[0]
    // and bit 7 (first pulse) at output[7]. Since PARLIO sends output[0]
    // first, this time-reverses the waveform. The fix reverses bytes within
    // each symbol block so output[0] = bit 7 (first pulse).

    ChipsetTiming timing;
    timing.T1 = 1;
    timing.T2 = 999;
    timing.T3 = 1;

    Wave8BitExpansionLut lut = buildWave8ExpansionLUT(timing);

    // Set up 8 lanes with distinct known values
    uint8_t lanes[8] = {0xFF, 0x00, 0xAA, 0x55, 0x0F, 0xF0, 0xC3, 0x3C};
    uint8_t transposed[8 * sizeof(Wave8Byte)];

    wave8Transpose_8(lanes, lut, transposed);

    // Untranspose should recover original waveforms
    u8 untransposed[8 * sizeof(Wave8Byte)];
    wave8Untranspose_8(
        reinterpret_cast<const u8(&)[8 * sizeof(Wave8Byte)]>(transposed),
        reinterpret_cast<u8(&)[8 * sizeof(Wave8Byte)]>(untransposed));

    // Verify roundtrip: each lane's untransposed waveform must match
    // the wave8 encoding of the original byte
    for (int lane = 0; lane < 8; lane++) {
        u8 expected[sizeof(Wave8Byte)];
        wave8(lanes[lane], lut, expected);
        for (size_t i = 0; i < sizeof(Wave8Byte); i++) {
            FL_CHECK_EQ(untransposed[lane * sizeof(Wave8Byte) + i], expected[i]);
        }
    }
}

FL_TEST_CASE("Wave8 transpose 8 lanes - first byte is MSB pulse (temporal order)") {
    // Verify that after transpose, the first byte in each symbol block
    // corresponds to the MSB (bit 7) of each lane — the first pulse sent.
    // This is the key invariant that the byte reversal fix ensures.

    ChipsetTiming timing;
    timing.T1 = 1;
    timing.T2 = 999;
    timing.T3 = 1;

    Wave8BitExpansionLut lut = buildWave8ExpansionLUT(timing);

    // Lane 0 = 0x80 (only bit 7 set), all other lanes = 0x00
    // After expansion: lane 0's bit 7 symbol = 0xFF (all high ticks), rest = 0x00
    // After transpose: the first output byte (symbol 0, pulse 0 = bit 7)
    // should have lane 0's bit set (0x01), and the remaining 7 bytes should
    // be 0x00 (since lane 0's bits 6-0 are all zero).
    uint8_t lanes[8] = {0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    uint8_t transposed[8 * sizeof(Wave8Byte)];

    wave8Transpose_8(lanes, lut, transposed);

    // Symbol 0 (first symbol): lane 0 has bit 7 set
    // After byte reversal, output[0] should contain the MSB pulse
    // Lane 0 is in bit position 0 (LSB of each interleaved byte)
    // The "1" wave for T1=1,T2=999,T3=1: symbol = 0xFF
    // The "0" wave: symbol = 0x80
    // So for bit 7 (=1 in 0x80): wave symbol = 0xFF, all 8 pulses are 1
    // For bits 6-0 (=0): wave symbol = 0x80, only MSB pulse is 1
    // After transpose, lane 0 bit 0 contributes to each output byte.
    // The first output byte (pulse = bit 7) should have lane 0's
    // bit 7 wave pulse. This is a sanity check that reversal is correct.
    FL_CHECK(transposed[0] != 0); // First byte of symbol 0 must be non-zero
}

FL_TEST_CASE("Wave3 transpose 8 lanes - roundtrip with byte reversal") {
    // Issue #2204 Bug 2 also affects wave3_transpose_8.
    // Verify the byte reversal fix produces correct roundtrip.

    fl::ChipsetTiming timing = fl::to_runtime_timing<fl::TIMING_WS2812_800KHZ>();
    fl::Wave3BitExpansionLut lut = fl::buildWave3ExpansionLUT(timing);

    uint8_t lanes[8] = {0xFF, 0x00, 0xAA, 0x55, 0x0F, 0xF0, 0xC3, 0x3C};
    u8 transposed[8 * sizeof(fl::Wave3Byte)];

    fl::wave3Transpose_8(reinterpret_cast<const u8(&)[8]>(lanes), lut,
                         reinterpret_cast<u8(&)[8 * sizeof(fl::Wave3Byte)]>(transposed));

    u8 untransposed[8 * sizeof(fl::Wave3Byte)];
    fl::wave3Untranspose_8(
        reinterpret_cast<const u8(&)[8 * sizeof(fl::Wave3Byte)]>(transposed),
        reinterpret_cast<u8(&)[8 * sizeof(fl::Wave3Byte)]>(untransposed));

    for (int lane = 0; lane < 8; lane++) {
        u8 expected[sizeof(fl::Wave3Byte)];
        fl::wave3(lanes[lane], lut, expected);
        for (size_t i = 0; i < sizeof(fl::Wave3Byte); i++) {
            FL_CHECK_EQ(untransposed[lane * sizeof(fl::Wave3Byte) + i], expected[i]);
        }
    }
}

FL_TEST_CASE("ParlioEngine - 8-lane transmission completes without crash") {
    // End-to-end test: 8 lanes through ParlioEngine + mock peripheral
    // Verifies the mActualChannels fix: with 8 real pins the driver should
    // encode and transmit all lanes successfully without reading past buffer.
    resetMockFull();

    auto& driver = ParlioEngine::getInstance();

    fl::vector<int> pins = {1, 2, 3, 4, 5, 6, 7, 8};
    ChipsetTimingConfig timing = getWS2812Timing();

    size_t num_leds = 5;
    bool init_ok = driver.initialize(8, pins, timing, num_leds);
    FL_REQUIRE(init_ok);

    auto& mock = ParlioPeripheralMock::instance();
    FL_CHECK_EQ(mock.getConfig().data_width, (size_t)8);

    size_t lane_stride = num_leds * 3;
    size_t total_bytes = 8 * lane_stride;
    fl::vector<uint8_t> scratch(total_bytes);

    // Fill each lane with distinct data
    for (size_t lane = 0; lane < 8; lane++) {
        for (size_t i = 0; i < lane_stride; i++) {
            scratch[lane * lane_stride + i] = static_cast<uint8_t>((lane + 1) * 0x11 + i);
        }
    }

    bool tx_ok = driver.beginTransmission(scratch.data(), total_bytes, 8, lane_stride);
    FL_REQUIRE(tx_ok);

    ParlioEngineState state = ParlioEngineState::DRAINING;
    for (int i = 0; i < 200 && state != ParlioEngineState::READY; i++) {
        state = driver.poll();
        if (state == ParlioEngineState::ERROR) break;
        if (state == ParlioEngineState::DRAINING) delay(1);
    }
    FL_CHECK(state == ParlioEngineState::READY);

    const auto& history = mock.getTransmissionHistory();
    FL_REQUIRE(history.size() > 0);
    FL_CHECK(history[0].buffer_copy.size() > 0);
    FL_CHECK(history[0].bit_count > 0);
}

FL_TEST_CASE("ParlioEngine releases ring buffers on failed TX reinstall (#5491)") {
    resetMockFull();
    auto& driver = ParlioEngine::getInstance();
    auto& mock = ParlioPeripheralMock::instance();

    ChipsetTimingConfig timing = getWS2812Timing();
    FL_REQUIRE(driver.initialize(1, {1}, timing, 10));
    const size_t initialAllocations = mock.getActiveDmaAllocationCount();
    FL_REQUIRE(initialAllocations > 0);

    // Pin change triggers TX unit reinstall while config_matches is true.
    mock.setInitializeFailure(true);
    FL_CHECK_FALSE(driver.initialize(1, {2}, timing, 10));
    FL_CHECK_EQ(mock.getActiveDmaAllocationCount(), static_cast<size_t>(0));

    mock.setInitializeFailure(false);
    FL_REQUIRE(driver.initialize(1, {2}, timing, 10));
    FL_CHECK_EQ(mock.getActiveDmaAllocationCount(), initialAllocations);

    // Callback re-registration failure must also release the ring buffer.
    mock.setRegisterCallbackFailure(true);
    FL_CHECK_FALSE(driver.initialize(1, {3}, timing, 10));
    FL_CHECK_EQ(mock.getActiveDmaAllocationCount(), static_cast<size_t>(0));

    mock.setRegisterCallbackFailure(false);
    FL_REQUIRE(driver.initialize(1, {3}, timing, 10));
    FL_CHECK_EQ(mock.getActiveDmaAllocationCount(), initialAllocations);
}

FL_TEST_CASE("ParlioEngine - a kept buffer is measured by its own size (#5805)") {
    resetMockFull();
    auto& engine = ParlioEngine::getInstance();
    auto& mock = ParlioPeripheralMock::instance();
    const auto timing = fl::makeTimingConfig<fl::TIMING_WS2812B_V5>();

    FL_REQUIRE(engine.initialize(1, {1}, timing, 10));
    engine.setBufferReserve(20000);
    mock.setInitializeFailure(true);
    FL_CHECK_FALSE(engine.initialize(2, {1, 2}, timing, 10));
    mock.setInitializeFailure(false);

    // The old buffer is far smaller than the reserve, so a new one is needed.
    mock.setDmaAllocationLimit(64);
    FL_CHECK_FALSE(engine.initialize(2, {1, 2}, timing, 10));
    mock.setDmaAllocationLimit(0);
    FL_CHECK(engine.initialize(2, {1, 2}, timing, 10));
    engine.setBufferReserve(0);
}

FL_TEST_CASE("ParlioPeripheralMock - a held transfer ends once and keeps to its own record") {
    resetMockFull();
    auto& mock = ParlioPeripheralMock::instance();
    fl::vector<int> pins;
    pins.push_back(1);
    FL_REQUIRE(mock.initialize(ParlioPeripheralConfig(
        pins, 8000000, 4, 64, ParlioBitPackOrder::FL_PARLIO_MSB, false)));
    int done = 0;
    auto count = +[](void*, const void*, void* ctx) FL_NO_EXCEPT {
        ++*static_cast<int*>(ctx);
        return false;
    };
    FL_REQUIRE(mock.registerTxDoneCallback(reinterpret_cast<void*>(count), &done)); // ok reinterpret cast
    FL_REQUIRE(mock.enable());
    mock.setHoldTransfers(true);

    u8 first[4] = {1, 1, 1, 1};
    FL_REQUIRE(mock.transmit(first, 32, 0));
    mock.simulateTransmitComplete();
    FL_CHECK_EQ(done, 1);
    first[0] = 9; // free to reuse now
    mock.delay(1);
    FL_CHECK_EQ(done, 1);
    FL_CHECK_EQ(int(mock.getTransmissionHistory()[0].buffer_copy[0]), 1);

    // Clearing the records must not let an old transfer write into a new one.
    u8 second[4] = {2, 2, 2, 2};
    FL_REQUIRE(mock.transmit(first, 32, 0));
    mock.clearTransmissionHistory();
    FL_REQUIRE(mock.transmit(second, 32, 0));
    mock.delay(1);
    FL_CHECK_EQ(int(mock.getTransmissionHistory()[0].buffer_copy[0]), 2);
    FL_CHECK_FALSE(mock.waitAllDone(0)); // the second one is still held
    mock.delay(1);
    FL_CHECK_EQ(done, 3);
    FL_CHECK(mock.waitAllDone(0));
    mock.setHoldTransfers(false);
    mock.registerTxDoneCallback(nullptr, nullptr);
    resetMockFull();
}

FL_TEST_CASE("ChannelDriverPARLIOImpl - 3 timing groups stay DRAINING until all groups complete") {
    resetMockFull();

    ChannelDriverPARLIOImpl impl;
    ChipsetTimingConfig t1(300, 600, 300, 50, "GRP1");
    ChipsetTimingConfig t2(350, 800, 450, 50, "GRP2");
    ChipsetTimingConfig t3(400, 900, 600, 80, "GRP3");

    fl::vector_psram<u8> b1 = {0x11, 0x22, 0x33};
    fl::vector_psram<u8> b2 = {0x44, 0x55, 0x66};
    fl::vector_psram<u8> b3 = {0x77, 0x88, 0x99};
    auto ch1 = ChannelData::create(1, t1, fl::move(b1));
    auto ch2 = ChannelData::create(2, t2, fl::move(b2));
    auto ch3 = ChannelData::create(3, t3, fl::move(b3));

    impl.enqueue(ch1);
    impl.enqueue(ch2);
    impl.enqueue(ch3);
    impl.show();

    // All channels remain marked in-use while groups are draining.
    FL_CHECK(ch1->isInUse());
    FL_CHECK(ch2->isInUse());
    FL_CHECK(ch3->isInUse());

    // First poll finishes group 0 and starts group 1 (middle group) -> must NOT return READY.
    auto s1 = impl.poll();
    FL_CHECK(s1 == IChannelDriver::DriverState::DRAINING);
    FL_CHECK(ch3->isInUse());

    // Second poll finishes group 1 and starts group 2 (last group) -> must return DRAINING.
    auto s2 = impl.poll();
    FL_CHECK(s2 == IChannelDriver::DriverState::DRAINING);
    FL_CHECK(ch3->isInUse());

    // Third poll finishes group 2 -> READY and all channels released.
    auto s3 = impl.poll();
    FL_CHECK(s3 == IChannelDriver::DriverState::READY);
    FL_CHECK_FALSE(ch1->isInUse());
    FL_CHECK_FALSE(ch2->isInUse());
    FL_CHECK_FALSE(ch3->isInUse());
}

FL_TEST_CASE("ChannelDriverPARLIO - enqueue during active frame is preserved and error clears SPI inUse") {
    resetMockFull();

    fl::ChannelDriverPARLIO parlioDriver;
    auto timing = fl::makeTimingConfig<fl::TIMING_WS2812_800KHZ>();

    fl::vector_psram<u8> c1 = {0xAA, 0xBB, 0xCC};
    auto clockless1 = ChannelData::create(1, timing, fl::move(c1));

    SpiEncoder encoder = SpiEncoder::apa102(6000000);
    SpiChipsetConfig spiConfig{5, 18, encoder};
    fl::vector_psram<u8> s1 = {0x00, 0x00, 0x00, 0x00, 0xFF, 0x11, 0x22, 0x33};
    auto spi1 = ChannelData::create(spiConfig, fl::move(s1));

    parlioDriver.enqueue(clockless1);
    parlioDriver.enqueue(spi1);
    parlioDriver.show();

    // Enqueue a next-frame channel while the current mixed frame is still in CLOCKLESS phase.
    fl::vector_psram<u8> c2 = {0x10, 0x20, 0x30};
    auto nextFrame = ChannelData::create(2, timing, fl::move(c2));
    parlioDriver.enqueue(nextFrame);
    FL_CHECK_FALSE(nextFrame->isInUse());

    // Drain current frame completely.
    waitForDriverReady(parlioDriver);
    FL_CHECK_FALSE(clockless1->isInUse());
    FL_CHECK_FALSE(spi1->isInUse());

    // The channel enqueued during the previous frame must still be queued for show().
    auto& mock = ParlioPeripheralMock::instance();
    mock.clearTransmissionHistory();
    parlioDriver.show();
    waitForDriverReady(parlioDriver);
    FL_CHECK(mock.getTransmissionHistory().size() > 0);
    FL_CHECK_FALSE(nextFrame->isInUse());

    // Verify SPI channel inUse is cleared if transmission fails (e.g. transmit failure).
    mock.setTransmitFailure(true);
    fl::vector_psram<u8> c3 = {0x01, 0x02, 0x03};
    auto clocklessFail = ChannelData::create(1, timing, fl::move(c3));
    fl::vector_psram<u8> s2 = {0x00, 0x00, 0x00, 0x00, 0xFF, 0x44, 0x55, 0x66};
    auto spiFail = ChannelData::create(spiConfig, fl::move(s2));
    parlioDriver.enqueue(clocklessFail);
    parlioDriver.enqueue(spiFail);
    parlioDriver.show();
    waitForDriverReady(parlioDriver);
    FL_CHECK_FALSE(clocklessFail->isInUse());
    FL_CHECK_FALSE(spiFail->isInUse());
    mock.setTransmitFailure(false);
}

} // FL_TEST_FILE
