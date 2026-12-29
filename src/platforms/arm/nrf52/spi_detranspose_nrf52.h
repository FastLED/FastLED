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
inline void nrf52Detranspose2Lanes(const u8* src, u8* lane0, u8* lane1,
                                   size_t bytes_per_lane) FL_NO_EXCEPT {
    for (size_t i = 0; i < bytes_per_lane; ++i) {
        const u8 s0 = src[i * 2 + 0];
        const u8 s1 = src[i * 2 + 1];
        lane0[i] = static_cast<u8>(
            (((s0 >> 0) & 1u) << 7) | (((s0 >> 2) & 1u) << 6) |
            (((s0 >> 4) & 1u) << 5) | (((s0 >> 6) & 1u) << 4) |
            (((s1 >> 0) & 1u) << 3) | (((s1 >> 2) & 1u) << 2) |
            (((s1 >> 4) & 1u) << 1) | (((s1 >> 6) & 1u) << 0));
        lane1[i] = static_cast<u8>(
            (((s0 >> 1) & 1u) << 7) | (((s0 >> 3) & 1u) << 6) |
            (((s0 >> 5) & 1u) << 5) | (((s0 >> 7) & 1u) << 4) |
            (((s1 >> 1) & 1u) << 3) | (((s1 >> 3) & 1u) << 2) |
            (((s1 >> 5) & 1u) << 1) | (((s1 >> 7) & 1u) << 0));
    }
}

/// @brief De-interleave SPITransposer::transpose4 output back into 4 lane streams.
inline void nrf52Detranspose4Lanes(const u8* src, u8* lane0, u8* lane1,
                                   u8* lane2, u8* lane3,
                                   size_t bytes_per_lane) FL_NO_EXCEPT {
    u8* lanes[4] = {lane0, lane1, lane2, lane3};
    for (size_t i = 0; i < bytes_per_lane; ++i) {
        const u8* s = src + i * 4;
        for (int l = 0; l < 4; ++l) {
            u8 val = 0;
            for (int k = 0; k < 4; ++k) {
                val |= static_cast<u8>(((s[k] >> l) & 1u) << (7 - 2 * k));
                val |= static_cast<u8>(((s[k] >> (4 + l)) & 1u) << (6 - 2 * k));
            }
            lanes[l][i] = val;
        }
    }
}

}  // namespace platforms
}  // namespace fl
