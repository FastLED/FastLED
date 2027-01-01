/// @file parlio_peripheral_mock.cpp
/// @brief Forced allocation failure in ParlioPeripheralMock::transmit() (#5942).
/// A file of its own: the per-pin map must not have grown before this test.

#ifdef FASTLED_STUB_IMPL

#include "platforms/esp/32/drivers/parlio/parlio_peripheral_mock.h"
#include "fl/stl/stdint.h"
#include "fl/stl/vector.h"
#include "test.h"
#include "test_malloc_budget.h"

FL_TEST_FILE(FL_FILEPATH) {

using namespace fl;
using namespace fl::detail;

FL_TEST_CASE("ParlioPeripheralMock - refused transmit records no partial frame #5942") {
    auto &mock = ParlioPeripheralMock::instance();
    mock.reset();
    fl::vector_fixed<int, 16> pins;
    for (int pin = 1; pin <= 8; ++pin) pins.push_back(pin);
    FL_REQUIRE(mock.initialize(ParlioPeripheralConfig(pins, 8000000, 4, 256)));
    FL_REQUIRE(mock.enable());
    u8 frame[16] = {0xFF, 0x0F, 0x33, 0x55, 0xFF, 0x0F, 0x33, 0x55};

    int refusals = 0;
    bool sent = false;
    for (int allowed = 0; allowed < 64 && !sent; ++allowed) {
        {
            fl_test::MallocBudget budget(allowed);
            sent = mock.transmit(frame, sizeof(frame) * 8, 0);
        }
        if (sent) break;
        ++refusals;
        FL_CHECK_EQ(mock.getTransmitCount(), 0u);
        FL_CHECK_EQ(mock.getTransmissionHistory().size(), 0u);
        for (int pin = 1; pin <= 8; ++pin) {
            FL_CHECK_EQ(mock.getTransmissionDataForPin(pin).size(), 0u);
        }
    }
    FL_CHECK_GT(refusals, 0);
    FL_REQUIRE(sent);
    FL_CHECK_EQ(mock.getTransmitCount(), 1u);
    for (int pin = 1; pin <= 8; ++pin) {
        FL_CHECK_GT(mock.getTransmissionDataForPin(pin).size(), 0u);
    }
    mock.reset();
    FL_CHECK_EQ(mock.getTransmissionDataForPin(1).size(), 0u);
}

} // FL_TEST_FILE

#endif // FASTLED_STUB_IMPL
