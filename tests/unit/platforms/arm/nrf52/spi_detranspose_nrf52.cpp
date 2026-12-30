/// @file spi_detranspose_nrf52.cpp
/// @brief Host unit tests for nRF52 SPI dual/quad detransposition (#5919).

#include "test.h"

#include "fl/math/transposition.h"
#include "fl/stl/optional.h"
#include "fl/stl/span.h"
#include "platforms/arm/nrf52/spi_detranspose_nrf52.h"

FL_TEST_CASE("nRF52 SPI dual detranspose round-trips SPITransposer::transpose2") {
    const fl::u8 src0[6] = {0x00, 0xFF, 0xF0, 0x0F, 0xAA, 0x55};
    const fl::u8 src1[6] = {0x12, 0x34, 0x56, 0x78, 0x9A, 0xBC};
    fl::u8 interleaved[12] = {};
    fl::u8 out0[6] = {};
    fl::u8 out1[6] = {};

    fl::optional<fl::SPITransposer::LaneData> l0 =
        fl::SPITransposer::LaneData{fl::span<const fl::u8>(src0, 6), {}};
    fl::optional<fl::SPITransposer::LaneData> l1 =
        fl::SPITransposer::LaneData{fl::span<const fl::u8>(src1, 6), {}};
    const char* err = nullptr;
    FL_REQUIRE(fl::SPITransposer::transpose2(l0, l1, fl::span<fl::u8>(interleaved, 12), &err));

    fl::platforms::nrf52Detranspose2Lanes(interleaved, out0, out1, 6);
    for (fl::size i = 0; i < 6; ++i) {
        FL_CHECK_EQ(out0[i], src0[i]);
        FL_CHECK_EQ(out1[i], src1[i]);
    }
}

FL_TEST_CASE("nRF52 SPI quad detranspose round-trips SPITransposer::transpose4") {
    const fl::u8 src0[6] = {0xFF, 0xF0, 0x0F, 0xAA, 0x55, 0x01};
    const fl::u8 src1[6] = {0x00, 0x80, 0x40, 0x20, 0x10, 0x08};
    const fl::u8 src2[6] = {0xDE, 0xAD, 0xBE, 0xEF, 0xCA, 0xFE};
    const fl::u8 src3[6] = {0x13, 0x37, 0x42, 0x99, 0xC3, 0x3C};
    fl::u8 interleaved[24] = {};
    fl::u8 out0[6] = {}, out1[6] = {}, out2[6] = {}, out3[6] = {};

    fl::optional<fl::SPITransposer::LaneData> l0 =
        fl::SPITransposer::LaneData{fl::span<const fl::u8>(src0, 6), {}};
    fl::optional<fl::SPITransposer::LaneData> l1 =
        fl::SPITransposer::LaneData{fl::span<const fl::u8>(src1, 6), {}};
    fl::optional<fl::SPITransposer::LaneData> l2 =
        fl::SPITransposer::LaneData{fl::span<const fl::u8>(src2, 6), {}};
    fl::optional<fl::SPITransposer::LaneData> l3 =
        fl::SPITransposer::LaneData{fl::span<const fl::u8>(src3, 6), {}};
    const char* err = nullptr;
    FL_REQUIRE(fl::SPITransposer::transpose4(
        l0, l1, l2, l3, fl::span<fl::u8>(interleaved, 24), &err));

    fl::platforms::nrf52Detranspose4Lanes(interleaved, out0, out1, out2, out3, 6);
    for (fl::size i = 0; i < 6; ++i) {
        FL_CHECK_EQ(out0[i], src0[i]);
        FL_CHECK_EQ(out1[i], src1[i]);
        FL_CHECK_EQ(out2[i], src2[i]);
        FL_CHECK_EQ(out3[i], src3[i]);
    }

    // Single-lane mode (lanes 1..3 absent, as SpiChannelEngineAdapter passes for 1 SPI strip)
    fl::u8 single_interleaved[24] = {};
    fl::optional<fl::SPITransposer::LaneData> empty;
    FL_REQUIRE(fl::SPITransposer::transpose4(
        l0, empty, empty, empty, fl::span<fl::u8>(single_interleaved, 24), &err));
    fl::platforms::nrf52Detranspose4Lanes(single_interleaved, out0, out1, out2, out3, 6);
    for (fl::size i = 0; i < 6; ++i) {
        FL_CHECK_EQ(out0[i], src0[i]);
        FL_CHECK_EQ(out1[i], 0u);
        FL_CHECK_EQ(out2[i], 0u);
        FL_CHECK_EQ(out3[i], 0u);
    }
}
