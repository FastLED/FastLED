#pragma once

// IWYU pragma: private

/// @file platforms/arm/nrf52/spi_detranspose_nrf52.h
/// @brief Pure bit-deinterleaving helpers reversing SPITransposer::transpose2/4
///        for independent Nordic nRF52 SPIM peripherals (#5919).

#include "fl/stl/noexcept.h"
#include "fl/stl/stddef.h"
#include "fl/stl/stdint.h"

namespace fl {
namespace platforms {

/// @brief De-interleave SPITransposer::transpose2 output back into 2 lane streams.
void nrf52Detranspose2Lanes(const u8* src, u8* lane0, u8* lane1,
                            size_t bytes_per_lane) FL_NO_EXCEPT;

/// @brief De-interleave SPITransposer::transpose4 output back into 4 lane streams.
void nrf52Detranspose4Lanes(const u8* src, u8* lane0, u8* lane1,
                            u8* lane2, u8* lane3,
                            size_t bytes_per_lane) FL_NO_EXCEPT;

}  // namespace platforms
}  // namespace fl
