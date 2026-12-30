/// @file rx.cpp.hpp
/// @brief Implementation of RxDevice factory
// ok no header (RxDevice class is declared in fl/channels/rx.h)

#include "platforms/is_platform.h"
#include "fl/channels/rx.h"
// IWYU pragma: begin_keep
#include "platforms/shared/rx_device_dummy.h"  // ok platform headers
// IWYU pragma: end_keep // ok platform headers
#include "fl/chipsets/led_timing.h"
#include "fl/stl/string.h"

#ifdef FL_IS_ESP32
// IWYU pragma: begin_keep
#include "platforms/esp/32/drivers/i2s_rx/i2s_rx_sampler.h"  // ok platform headers
#include "platforms/esp/32/drivers/parlio_rx/parlio_rx_sampler.h"  // ok platform headers
#include "platforms/esp/32/drivers/rmt_rx/rmt_rx_channel.h" // ok platform headers
#include "platforms/esp/32/drivers/gpio_isr_rx/gpio_isr_rx.h" // ok platform headers
#include "platforms/esp/32/feature_flags/enabled.h" // ok platform headers
#endif
// IWYU pragma: end_keep

#ifdef FL_IS_TEENSY_4X
// IWYU pragma: begin_keep
#include "platforms/arm/teensy/teensy4_common/rx_flexio_channel.h"  // ok platform headers
#include "platforms/arm/teensy/teensy4_common/rx_flexpwm_channel.h" // ok platform headers
// IWYU pragma: end_keep
#endif

#ifdef FL_IS_STUB
// IWYU pragma: begin_keep
#include "platforms/shared/rx_device_native.h"  // ok platform headers
#include "fl/stl/noexcept.h"
// IWYU pragma: end_keep
#endif

#ifdef FL_IS_ARM_LPC
// IWYU pragma: begin_keep
#include "platforms/arm/lpc/rx_sct_capture.h"  // ok platform headers
// IWYU pragma: end_keep
#endif

#ifdef FL_IS_RP
// IWYU pragma: begin_keep
#include "platforms/arm/rp/rpcommon/rx_pio_channel.h"  // ok platform headers
// IWYU pragma: end_keep
#endif

#ifdef FL_IS_ESP8266
// IWYU pragma: begin_keep
#include "platforms/esp/8266/rx_device_i2s_rx.h"  // ok platform headers
// IWYU pragma: end_keep
#endif

#ifdef FL_IS_NRF52
// IWYU pragma: begin_keep
#include "platforms/arm/nrf52/rx_device_nrf52.h"  // ok platform headers
// IWYU pragma: end_keep
#endif

namespace fl {

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PIO>(int pin) FL_NO_EXCEPT {
#ifdef FL_IS_RP
    return RpPioRxDevice::create(pin);
#elif defined(FL_IS_STUB)
    return NativeRxDevice::create(pin);
#else
    (void)pin;
    return createDummy();
#endif
}

// Private static helper - creates dummy device (singleton pattern)
fl::shared_ptr<RxDevice> RxDevice::createDummy() FL_NO_EXCEPT {
    static fl::shared_ptr<RxDevice> dummy = fl::make_shared<DummyRxDevice>( // okay static in header
        "RX devices not supported on this platform"
    );
    return dummy;
}

// Implementation of make4PhaseTiming function
ChipsetTiming4Phase make4PhaseTiming(const ChipsetTiming& timing_3phase,
                                      u32 tolerance_ns) FL_NO_EXCEPT {
    // Calculate derived values from 3-phase timing
    // The encoder uses:
    //   Bit 0: T1 high + (T2+T3) low
    //   Bit 1: (T1+T2) high + T3 low
    u32 t0h = timing_3phase.T1;                    // Bit 0 high time
    u32 t0l = timing_3phase.T2 + timing_3phase.T3; // Bit 0 low time
    u32 t1h = timing_3phase.T1 + timing_3phase.T2; // Bit 1 high time
    u32 t1l = timing_3phase.T3;                    // Bit 1 low time

    ChipsetTiming4Phase result;

    // Bit 0 timing thresholds
    result.t0h_min_ns = (t0h > tolerance_ns) ? (t0h - tolerance_ns) : 0;
    result.t0h_max_ns = t0h + tolerance_ns;
    result.t0l_min_ns = (t0l > tolerance_ns) ? (t0l - tolerance_ns) : 0;
    result.t0l_max_ns = t0l + tolerance_ns;

    // Bit 1 timing thresholds
    result.t1h_min_ns = (t1h > tolerance_ns) ? (t1h - tolerance_ns) : 0;
    result.t1h_max_ns = t1h + tolerance_ns;
    result.t1l_min_ns = (t1l > tolerance_ns) ? (t1l - tolerance_ns) : 0;
    result.t1l_max_ns = t1l + tolerance_ns;

    // Reset pulse threshold
    result.reset_min_us = timing_3phase.RESET;

    // gap_tolerance_ns retains its default value of 0

    return result;
}

} // namespace fl



// ESP32-specific explicit template specializations
namespace fl {

#ifdef FL_IS_ESP32

// RMT device specialization for ESP32.
//
// The `RmtRxChannel::create` impl only exists on chips that actually have RMT
// silicon: the IDF 4.x impl in `rmt_rx_4/` gates on
// `FASTLED_ESP32_HAS_RMT && !FASTLED_ESP32_RMT5_ONLY_PLATFORM && !FASTLED_RMT5`
// and the IDF 5.x impl in `rmt_rx_5/` gates on `FASTLED_RMT5`. On ESP32-C2
// the SoC has no RMT peripheral (`SOC_RMT_SUPPORTED == 0`, so
// `FASTLED_ESP32_HAS_RMT == 0`), and the workflow forces
// `FASTLED_RMT5 = 0` for that chip — so both impls skip and the specialisation
// link-fails with `undefined reference to fl::RmtRxChannel::create(int)`.
// Mirror the exact gates the impls use here so the specialisation collapses
// to a DummyRxDevice on RMT-less chips.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::RMT>(int pin) FL_NO_EXCEPT {
#if (FASTLED_ESP32_HAS_RMT && !FASTLED_ESP32_RMT5_ONLY_PLATFORM && !FASTLED_RMT5) || FASTLED_RMT5
    auto device = RmtRxChannel::create(pin);
    if (!device) {
        return fl::make_shared<DummyRxDevice>("RMT RX channel creation failed");
    }
    return device;
#else
    (void)pin;
    return fl::make_shared<DummyRxDevice>("RMT RX not supported on this ESP32 SoC");
#endif
}

// ISR device specialization for ESP32
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::ISR>(int pin) FL_NO_EXCEPT {
    auto device = GpioIsrRx::create(pin);
    if (!device) {
        return fl::make_shared<DummyRxDevice>("GPIO ISR RX creation failed");
    }
    return device;
}

// FLEXPWM not available on ESP32
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXPWM>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("FLEXPWM RX not supported on ESP32");
}

// FLEXIO not available on ESP32 (Teensy 4.x peripheral). See FastLED#2764.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXIO>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("FLEXIO RX not supported on ESP32");
}

// LPC_SCT_CAPTURE not available on ESP32 (LPC8xx peripheral). See FastLED#3015.
// FastLED#3576 Phase 3 — I2S-RX oversampling backend (classic ESP32).
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::I2S_RX>(int pin) FL_NO_EXCEPT {
#if FASTLED_ESP32_HAS_I2S
    auto device = createI2sRxSampler(pin);
    if (device) {
        return device;
    }
#endif
    (void)pin;
    return fl::make_shared<DummyRxDevice>("I2S_RX not supported on this chip");
}

// FastLED#3586 — PARLIO-RX oversampling backend (ESP32-C6 et al).
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PARLIO_RX>(int pin) FL_NO_EXCEPT {
    auto device = createParlioRxSampler(pin);
    if (device) {
        return device;
    }
    return fl::make_shared<DummyRxDevice>("PARLIO_RX not supported on this chip");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::LPC_SCT_CAPTURE>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("LPC_SCT_CAPTURE RX not supported on ESP32");
}

// DEFAULT maps to RMT on ESP32
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PLATFORM_DEFAULT>(int pin) FL_NO_EXCEPT {
    return RxDevice::create<RxDeviceType::RMT>(pin);
}

#elif defined(FL_IS_TEENSY_4X)

// FLEXPWM device specialization for Teensy 4.x
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXPWM>(int pin) FL_NO_EXCEPT {
    auto device = FlexPwmRxChannel::create(pin);
    if (!device) {
        return fl::make_shared<DummyRxDevice>("FlexPWM RX channel creation failed");
    }
    return device;
}

// FLEXIO device specialization for Teensy 4.x — Phase 1A skeleton (FastLED#2764).
// Returns a real FlexIoRxChannel object whose methods report inactive until
// Phase 1B lands the FLEXIO1 register programming.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXIO>(int pin) FL_NO_EXCEPT {
    auto device = FlexIoRxChannel::create(pin);
    if (!device) {
        return fl::make_shared<DummyRxDevice>("FlexIO RX channel creation failed");
    }
    return device;
}

// RMT not available on Teensy
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::RMT>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("RMT RX not supported on Teensy");
}

// ISR not available on Teensy
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::ISR>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("ISR RX not supported on Teensy");
}

// LPC_SCT_CAPTURE not available on Teensy (LPC8xx peripheral). See FastLED#3015.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::I2S_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("I2S_RX not supported on this platform");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PARLIO_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("PARLIO_RX not supported on this platform");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::LPC_SCT_CAPTURE>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("LPC_SCT_CAPTURE RX not supported on Teensy");
}

// DEFAULT maps to FLEXPWM on Teensy 4.x (intentionally NOT switched to FLEXIO yet
// — that ships in a separate PR after Phase 3 verification per FastLED#2764).
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PLATFORM_DEFAULT>(int pin) FL_NO_EXCEPT {
    return RxDevice::create<RxDeviceType::FLEXPWM>(pin);
}

#elif defined(FL_IS_ARM_LPC)

// LPC8xx SCT input-capture + DMA receiver. See FastLED#3015.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::I2S_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("I2S_RX not supported on this platform");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PARLIO_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("PARLIO_RX not supported on this platform");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::LPC_SCT_CAPTURE>(int pin) FL_NO_EXCEPT {
    auto device = LpcSctRxChannel::create(pin);
    if (!device) {
        return fl::make_shared<DummyRxDevice>("LPC SCT-capture RX channel creation failed");
    }
    return device;
}

// RMT not available on LPC
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::RMT>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("RMT RX not supported on LPC");
}

// ISR not available on LPC (Cortex-M0+ ISR latency cannot decode 800 kHz). See #3015.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::ISR>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("ISR RX not feasible on LPC Cortex-M0+ (use LPC_SCT_CAPTURE)");
}

// FLEXPWM not available on LPC
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXPWM>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("FLEXPWM RX not supported on LPC");
}

// FLEXIO not available on LPC
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXIO>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("FLEXIO RX not supported on LPC");
}

// DEFAULT maps to LPC_SCT_CAPTURE on LPC.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PLATFORM_DEFAULT>(int pin) FL_NO_EXCEPT {
    return RxDevice::create<RxDeviceType::LPC_SCT_CAPTURE>(pin);
}

#elif defined(FL_IS_STUB)

// RMT device specialization (native stub for host/desktop testing)
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::RMT>(int pin) FL_NO_EXCEPT {
    return NativeRxDevice::create(pin);
}

// ISR device specialization (native stub for host/desktop testing)
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::ISR>(int pin) FL_NO_EXCEPT {
    return NativeRxDevice::create(pin);
}

// FLEXPWM device specialization (native stub for host/desktop testing)
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXPWM>(int pin) FL_NO_EXCEPT {
    return NativeRxDevice::create(pin);
}

// FLEXIO device specialization (native stub for host/desktop testing). Same
// NativeRxDevice fallback as the other backends so host-stub tests can exercise
// `RxBackend::FLEXIO` against the synthetic capture buffer.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXIO>(int pin) FL_NO_EXCEPT {
    return NativeRxDevice::create(pin);
}

// LPC_SCT_CAPTURE device specialization (native stub). Same NativeRxDevice
// fallback so host-stub tests can exercise `RxBackend::LPC_SCT_CAPTURE`
// against the synthetic capture buffer.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::I2S_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("I2S_RX not supported on this platform");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PARLIO_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("PARLIO_RX not supported on this platform");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::LPC_SCT_CAPTURE>(int pin) FL_NO_EXCEPT {
    return NativeRxDevice::create(pin);
}

// DEFAULT maps to RMT on stub (same as ESP32 default)
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PLATFORM_DEFAULT>(int pin) FL_NO_EXCEPT {
    return RxDevice::create<RxDeviceType::RMT>(pin);
}

#elif defined(FL_IS_ESP8266)

// ESP8266 has exactly one hardware receiver: the I2S peripheral's RX path
// (#4945). PLATFORM_DEFAULT and I2S_RX both map to it. A per-edge GPIO ISR is
// not feasible here (interrupt latency ~1 us >> the ~350 ns T0H), which is why
// the AutoResearch benches hand-rolled a synchronous IRAM poll instead.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::I2S_RX>(int pin) FL_NO_EXCEPT {
    return Esp8266I2sRxDevice::create(pin);
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::ISR>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>(
        "ESP8266 has no fast GPIO-ISR RX (see #4945); use RxBackend::I2S_RX");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::RMT>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("RMT RX not supported on ESP8266");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXPWM>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("FLEXPWM RX not supported on ESP8266");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXIO>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("FLEXIO RX not supported on ESP8266");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::LPC_SCT_CAPTURE>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("LPC_SCT_CAPTURE RX not supported on ESP8266");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PARLIO_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("PARLIO_RX not supported on ESP8266");
}

// DEFAULT maps to the I2S RX engine on ESP8266.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PLATFORM_DEFAULT>(int pin) FL_NO_EXCEPT {
    return RxDevice::create<RxDeviceType::I2S_RX>(pin);
}

#else
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::RMT>(int pin) FL_NO_EXCEPT {
    (void)pin;  // Suppress unused parameter warning
    return RxDevice::createDummy();
}

// ISR device specialization (dummy for non-ESP32, non-stub)
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::ISR>(int pin) FL_NO_EXCEPT {
    (void)pin;  // Suppress unused parameter warning
    return RxDevice::createDummy();
}

// FLEXPWM device specialization (dummy for unsupported platforms)
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXPWM>(int pin) FL_NO_EXCEPT {
    (void)pin;  // Suppress unused parameter warning
    return RxDevice::createDummy();
}

// FLEXIO device specialization (dummy for unsupported platforms)
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::FLEXIO>(int pin) FL_NO_EXCEPT {
    (void)pin;  // Suppress unused parameter warning
    return RxDevice::createDummy();
}

// LPC_SCT_CAPTURE device specialization (dummy for unsupported platforms)
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::I2S_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("I2S_RX not supported on this platform");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PARLIO_RX>(int pin) FL_NO_EXCEPT {
    (void)pin;
    return fl::make_shared<DummyRxDevice>("PARLIO_RX not supported on this platform");
}

template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::LPC_SCT_CAPTURE>(int pin) FL_NO_EXCEPT {
    (void)pin;  // Suppress unused parameter warning
    return RxDevice::createDummy();
}

// DEFAULT maps to PIO on RP, SPIM EasyDMA on nRF52, and RMT elsewhere.
template <>
fl::shared_ptr<RxDevice> RxDevice::create<RxDeviceType::PLATFORM_DEFAULT>(int pin) FL_NO_EXCEPT {
#ifdef FL_IS_RP
    return RxDevice::create<RxDeviceType::PIO>(pin);
#elif defined(FL_IS_NRF52)
    return Nrf52SpimRxDevice::create(pin);
#else
    return RxDevice::create<RxDeviceType::RMT>(pin);
#endif
}

#endif // FL_IS_ESP32 / FL_IS_TEENSY_4X / FL_IS_ARM_LPC / FL_IS_STUB

} // namespace fl
