#pragma once

// IWYU pragma: private

/// @file platforms/arm/nrf52/channel_drivers_nrf52.impl.hpp
/// @brief nRF52 platform fragment for `fl::enableAllDrivers()` (#5916).

#include "platforms/arm/nrf52/is_nrf52.h"
#include "platforms/arm/nrf52/init_channel_driver.h"

namespace fl {
namespace platforms {

inline void enableAllChannelDrivers() FL_NO_EXCEPT {
#if defined(FL_IS_NRF52)
    initChannelDrivers();
#endif
}

}  // namespace platforms
}  // namespace fl
