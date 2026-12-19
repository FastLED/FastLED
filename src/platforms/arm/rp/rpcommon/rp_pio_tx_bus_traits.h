#pragma once

// IWYU pragma: private

#include "platforms/arm/rp/is_rp.h"

#if defined(FL_IS_RP2040) || defined(FL_IS_RP2350)

#include "fl/channels/bus.h"
#include "fl/channels/bus_priorities.h"
#include "fl/channels/bus_traits.h"
#include "fl/channels/manager.h"
#include "fl/stl/shared_ptr.h"
#include "platforms/stub/is_stub.h"
#include "platforms/win/is_win.h"
#if defined(FL_IS_STUB) || defined(FL_IS_WIN)
#include "fl/stl/singleton.h"
#endif
#include "fl/stl/type_traits.h"
#include "platforms/arm/rp/rpcommon/channel_engine_rp_pio.h"
#include "platforms/arm/rp/rpcommon/rp_pio_spi_peripheral.h"
#include "platforms/arm/rp/rpcommon/rp_pio_tx_peripheral.h"

namespace fl {
namespace detail {

template<u8 Which>
inline const char* rpPioDriverName() FL_NO_EXCEPT {
    return Which == 0 ? "PIO0" : Which == 1 ? "PIO1" : "PIO2";
}

template<u8 Which>
struct RpPioTxBusHolder {
    fl::shared_ptr<RpPioTxPeripheral> peripheral;
    fl::shared_ptr<RpPioSpiPeripheral> spiPeripheral;
    fl::shared_ptr<ChannelEngineRpPio> driver;
    RpPioTxBusHolder() FL_NO_EXCEPT
        : peripheral(fl::make_shared<RpPioTxPeripheral>(Which)),
          spiPeripheral(fl::make_shared<RpPioSpiPeripheral>(Which)),
          driver(fl::make_shared<ChannelEngineRpPio>(
              peripheral, spiPeripheral, rpPioDriverName<Which>(),
              // Extra TX state machines let independent strips transmit
              // concurrently (#4620); each claims PIO/DMA only while sending
              // and stays on this engine's own PIO block.
              []() -> fl::shared_ptr<IRpPioTxPeripheral> {
                  return fl::make_shared<RpPioTxPeripheral>(Which, false);
              })) {}
};

#if defined(FL_IS_STUB) || defined(FL_IS_WIN)
// Host tests can access the same bus from different DLLs.
template<u8 Which>
inline fl::shared_ptr<ChannelEngineRpPio> rpPioTxInstancePtr() FL_NO_EXCEPT {
    return SingletonShared<RpPioTxBusHolder<Which>>::instance().driver;
}
#else
template<u8 Which>
fl::shared_ptr<ChannelEngineRpPio> rpPioTxInstancePtr() FL_NO_EXCEPT;
#endif

}  // namespace detail

template<> struct BusTraits<Bus::FLEX_IO, 0> {
    using Driver = ChannelEngineRpPio;
    static fl::shared_ptr<Driver> instancePtr() FL_NO_EXCEPT { return detail::rpPioTxInstancePtr<0>(); }
    static Driver& instance() FL_NO_EXCEPT { return *instancePtr(); }
    static void registerWithManager() FL_NO_EXCEPT {
        ChannelManager::registry().addDriver(default_bus_priority(Bus::FLEX_IO, 0), instancePtr());
    }
};

template<> struct BusTraits<Bus::FLEX_IO, 1> {
    using Driver = ChannelEngineRpPio;
    static fl::shared_ptr<Driver> instancePtr() FL_NO_EXCEPT { return detail::rpPioTxInstancePtr<1>(); }
    static Driver& instance() FL_NO_EXCEPT { return *instancePtr(); }
    static void registerWithManager() FL_NO_EXCEPT {
        ChannelManager::registry().addDriver(default_bus_priority(Bus::FLEX_IO, 1), instancePtr());
    }
};

#if defined(FL_IS_RP2350)
template<> struct BusTraits<Bus::FLEX_IO, 2> {
    using Driver = ChannelEngineRpPio;
    static fl::shared_ptr<Driver> instancePtr() FL_NO_EXCEPT { return detail::rpPioTxInstancePtr<2>(); }
    static Driver& instance() FL_NO_EXCEPT { return *instancePtr(); }
    static void registerWithManager() FL_NO_EXCEPT {
        ChannelManager::registry().addDriver(default_bus_priority(Bus::FLEX_IO, 2), instancePtr());
    }
};
#endif

template<> struct BusSupports<Bus::FLEX_IO, ClocklessChipset, 0> : fl::true_type {};
template<> struct BusSupports<Bus::FLEX_IO, ClocklessChipset, 1> : fl::true_type {};
template<> struct BusSupports<Bus::FLEX_IO, SpiChipsetConfig, 0> : fl::true_type {};
template<> struct BusSupports<Bus::FLEX_IO, SpiChipsetConfig, 1> : fl::true_type {};
#if defined(FL_IS_RP2350)
template<> struct BusSupports<Bus::FLEX_IO, ClocklessChipset, 2> : fl::true_type {};
template<> struct BusSupports<Bus::FLEX_IO, SpiChipsetConfig, 2> : fl::true_type {};
#endif

}  // namespace fl

#endif
