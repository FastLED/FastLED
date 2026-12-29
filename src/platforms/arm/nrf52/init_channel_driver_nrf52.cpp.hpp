// IWYU pragma: private

/// @file init_channel_driver_nrf52.cpp.hpp
/// @brief NRF52-specific channel driver initialization
///
/// This file provides lazy initialization of NRF52-specific channel drivers
/// (SPI hardware) in priority order. Engines are registered on first access
/// to ChannelManager::instance().
///
/// Priority Order:
/// - SPI_UNIFIED (6-7): True SPI hardware (quad/dual-lane via Timer/PPI)
///
/// Clockless strips are NOT registered here. The legacy `addLeds<>()`
/// `ClocklessController` (clockless_arm_nrf52.h) is a `SlimBridgeController`
/// whose per-specialization `ClocklessNrf52Driver` self-registers through
/// `ChannelManager::registry()` from the controller constructor, so a sketch
/// with no clockless strip never links the clockless driver (#4595, #4630).

#include "fl/stl/compiler_control.h"
#include "platforms/arm/nrf52/is_nrf52.h"

#if defined(FL_IS_NRF52)

#include "fl/channels/data.h"
#include "fl/channels/driver.h"
#include "fl/channels/manager.h"
#include "fl/channels/adapters/spi_channel_adapter.h"
#include "fl/log/log.h"
#include "fl/stl/chrono.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/string.h"
#include "fl/stl/vector.h"
#include "fl/system/delay.h"
#include "fl/system/yield.h"
#include "platforms/shared/spi_hw_2.h"
#include "platforms/shared/spi_hw_4.h"
#include "platforms/arm/nrf52/arbiter_nrf52.h"
#include "platforms/arm/nrf52/init_channel_driver.h"
#include "platforms/arm/nrf52/pin_map_nrf52.h"

FL_EXTERN_C_BEGIN
#include <nrf_gpio.h>  // IWYU pragma: keep
#include <nrf_pwm.h>   // IWYU pragma: keep
FL_EXTERN_C_END

namespace fl {

namespace detail {

/// @brief Runtime pin-agnostic nRF52 PWM EasyDMA clockless channel driver ("PWM").
///
/// Shares `Nrf52PwmSequenceState<FL_NRF52_PWM_ID>` and `PWM_Arbiter<FL_NRF52_PWM_ID>`
/// with the legacy `ClocklessNrf52Driver` so modern `FastLED.add(ChannelConfig)`
/// clockless strips and AutoResearch work on any valid nRF52 pin with zero extra
/// static `.bss` overhead (#5916).
class Nrf52PwmChannelDriver : public IChannelDriver {
  public:
    using SharedSeq = Nrf52PwmSequenceState<FL_NRF52_PWM_ID>;

    bool canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT override {
        if (!data || !data->isClockless()) {
            return false;
        }
        u32 hw_pin = 0;
        return platforms::nrf52ResolvePin(data->getPin(), hw_pin);
    }

    void enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT override {
        if (channelData) {
            mEnqueued.push_back(fl::move(channelData));
        }
    }

    void show() FL_NO_EXCEPT override {
        if (mEnqueued.empty()) {
            return;
        }
        for (fl::size i = 0; i < mEnqueued.size(); ++i) {
            const ChannelDataPtr& ch = mEnqueued[i];
            if (!ch) {
                continue;
            }
            u32 hw_pin = 0;
            if (!platforms::nrf52ResolvePin(ch->getPin(), hw_pin)) {
                continue;
            }

            const ChipsetTimingConfig& timing = ch->getTiming();
            const u32 t1 = (timing.t1_ns * 16u + 500u) / 1000u;
            const u32 t2 = (timing.t2_ns * 16u + 500u) / 1000u;
            const u32 t3 = (timing.t3_ns * 16u + 500u) / 1000u;
            const u16 t0h = static_cast<u16>(t1 > 0 ? t1 : 1u);
            const u16 t1h = static_cast<u16>((t1 + t2) > t0h ? (t1 + t2) : (t0h + 1u));
            const u16 top = static_cast<u16>((t1 + t2 + t3) > t1h ? (t1 + t2 + t3) : (t1h + 1u));
            const u8 xtra0 = ch->getExtraZeroBitsPerByte();
            const u16 bits_per_byte = static_cast<u16>(8u + static_cast<u16>(xtra0));
            const u32 reset_us = (timing.reset_us > 0) ? timing.reset_us : 50u;

            ch->setInUse(true);
            if (!spinAcquireSequenceBuffer()) {
                ch->setInUse(false);
                continue;
            }

            const fl::vector_psram<u8>& bytes = ch->getData();
            SharedSeq::sValidElements = 0;
            u16* out = SharedSeq::sBuffer;
            i32 rem = SharedSeq::kMaxBufferCount;
            for (fl::size b = 0; b < bytes.size() && rem >= bits_per_byte; ++b) {
                const u8 v = bytes[b];
                for (int bit = 7; bit >= 0; --bit) {
                    *out++ = static_cast<u16>(0x8000u | (((v & (1u << bit)) != 0u) ? t1h : t0h));
                }
                for (u8 z = 0; z < xtra0; ++z) {
                    *out++ = static_cast<u16>(0x8000u | t0h);
                }
                SharedSeq::sValidElements = static_cast<u16>(SharedSeq::sValidElements + bits_per_byte);
                rem -= bits_per_byte;
            }
            ch->setInUse(false);

            if (SharedSeq::sValidElements == 0) {
                releaseSequenceBuffer();
                continue;
            }

            // Configure pin output low with high drive before enabling PWM and
            // hold low for reset_us so even the first frame after a high idle
            // sees a valid latch/reset interval.
            nrf_gpio_cfg(hw_pin,
                         NRF_GPIO_PIN_DIR_OUTPUT,
                         NRF_GPIO_PIN_INPUT_DISCONNECT,
                         NRF_GPIO_PIN_NOPULL,
                         NRF_GPIO_PIN_H0H1,
                         NRF_GPIO_PIN_NOSENSE);
            nrf_gpio_pin_clear(hw_pin);
            fl::delayMicroseconds(reset_us);

            startPlayback(hw_pin, top);
        }
        mEnqueued.clear();
    }

    DriverState poll() FL_NO_EXCEPT override {
        return (SharedSeq::sInUse != 0u) ? DriverState(DriverState::DRAINING)
                                         : DriverState(DriverState::READY);
    }

    fl::string getName() const FL_NO_EXCEPT override {
        return fl::string::from_literal("PWM");
    }

    Capabilities getCapabilities() const FL_NO_EXCEPT override {
        return Capabilities(true, false);
    }

  private:
    fl::vector<ChannelDataPtr> mEnqueued;

    static bool spinAcquireSequenceBuffer(u32 timeout_ms = 1000u) FL_NO_EXCEPT {
        const u32 start_ms = fl::millis();
        while (!__sync_bool_compare_and_swap(&SharedSeq::sInUse, 0u, 1u)) {
            if (static_cast<u32>(fl::millis() - start_ms) >= timeout_ms) {
                return false;
            }
            fl::yield();
        }
        return true;
    }

    static void releaseSequenceBuffer() FL_NO_EXCEPT {
        (void)__sync_val_compare_and_swap(&SharedSeq::sInUse, 1u, 0u);
    }

    static void isrHandler() FL_NO_EXCEPT {
        NRF_PWM_Type* pwm = PWM_Arbiter<FL_NRF52_PWM_ID>::getPWM();
        if (nrf_pwm_event_check(pwm, NRF_PWM_EVENT_STOPPED)) {
            nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_STOPPED);
            nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQEND0);
            nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQEND1);
            nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_LOOPSDONE);
            releaseSequenceBuffer();
            nrf_pwm_int_set(pwm, 0);
#if FL_NRF52_USE_PWM_INTERRUPTS
            IRQn_Type irqn = PWM_Arbiter<FL_NRF52_PWM_ID>::getIRQn();
            sd_nvic_DisableIRQ(irqn);
#endif
            nrf_pwm_disable(pwm);
            asm __volatile__("NOP; NOP; NOP; NOP;");
            PWM_Arbiter<FL_NRF52_PWM_ID>::releaseFromIsr();
        }
    }

    static void startPlayback(u32 hw_pin, u16 top) FL_NO_EXCEPT {
        PWM_Arbiter<FL_NRF52_PWM_ID>::acquire(isrHandler);
        NRF_PWM_Type* pwm = PWM_Arbiter<FL_NRF52_PWM_ID>::getPWM();

        pwm->PSEL.OUT[0] = hw_pin;
        pwm->PSEL.OUT[1] = NRF_PWM_PIN_NOT_CONNECTED;
        pwm->PSEL.OUT[2] = NRF_PWM_PIN_NOT_CONNECTED;
        pwm->PSEL.OUT[3] = NRF_PWM_PIN_NOT_CONNECTED;
        nrf_pwm_enable(pwm);
        nrf_pwm_configure(pwm, NRF_PWM_CLK_16MHz, NRF_PWM_MODE_UP, top);
        nrf_pwm_decoder_set(pwm, NRF_PWM_LOAD_COMMON, NRF_PWM_STEP_AUTO);
        nrf_pwm_shorts_set(pwm, 0);
        nrf_pwm_int_set(pwm, 0);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_STOPPED);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQSTARTED0);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQSTARTED1);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQEND0);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQEND1);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_PWMPERIODEND);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_LOOPSDONE);

        nrf_pwm_sequence_t seq;
        seq.values.p_common = &(SharedSeq::sBuffer[0]);
        seq.length = SharedSeq::sValidElements;
        seq.repeats = 0;
        seq.end_delay = 0;
        nrf_pwm_sequence_set(pwm, 0, &seq);
        nrf_pwm_sequence_set(pwm, 1, &seq);
        nrf_pwm_loop_set(pwm, 0);

#if FL_NRF52_USE_PWM_INTERRUPTS
        IRQn_Type irqn = PWM_Arbiter<FL_NRF52_PWM_ID>::getIRQn();
        (void)sd_nvic_SetPriority(irqn, FL_NRF52_PWM_INTERRUPT_PRIORITY);
        (void)sd_nvic_EnableIRQ(irqn);
#endif
        nrf_pwm_shorts_set(pwm,
                           NRF_PWM_SHORT_SEQEND0_STOP_MASK |
                           NRF_PWM_SHORT_SEQEND1_STOP_MASK |
                           NRF_PWM_SHORT_LOOPSDONE_STOP_MASK);
#if FL_NRF52_USE_PWM_INTERRUPTS
        nrf_pwm_int_set(pwm, NRF_PWM_INT_STOPPED_MASK);
#else
        nrf_pwm_int_set(pwm, 0);
#endif
        nrf_pwm_task_trigger(pwm, NRF_PWM_TASK_SEQSTART0);
#if !FL_NRF52_USE_PWM_INTERRUPTS
        const u32 start_ms = fl::millis();
        while (!nrf_pwm_event_check(pwm, NRF_PWM_EVENT_STOPPED)) {
            if (static_cast<u32>(fl::millis() - start_ms) > 100u) {
                nrf_pwm_task_trigger(pwm, NRF_PWM_TASK_STOP);
                nrf_pwm_disable(pwm);
                releaseSequenceBuffer();
                PWM_Arbiter<FL_NRF52_PWM_ID>::releaseFromIsr();
                return;
            }
            fl::yield();
        }
        isrHandler();
#endif
    }
};

static void addPwmClocklessIfPossible(ChannelManager& manager) {
    if (!manager.findDriverByName("PWM")) {
        static auto pwm_driver = fl::make_shared<Nrf52PwmChannelDriver>();
        manager.addDriver(5, pwm_driver);
        FL_DBG("NRF52: Registered runtime PWM EasyDMA clockless driver (priority 5)");
    }
}

/// @brief Add HW SPI drivers if supported by platform (UNIFIED VERSION)
static void addSpiHardwareIfPossible(ChannelManager& manager) {
    FL_DBG("NRF52: Registering unified HW SPI channel driver");

    fl::vector<fl::shared_ptr<SpiHwBase>> controllers;
    fl::vector<int> priorities;
    fl::vector<const char*> names;

    // ========================================================================
    // Collect SpiHw4 controllers (higher priority: 7)
    // ========================================================================
    const auto& hw4Controllers = SpiHw4::getAll();
    FL_DBG("NRF52: Found " << hw4Controllers.size() << " SpiHw4 controllers");

    for (const auto& ctrl : hw4Controllers) {
        if (ctrl) {
            controllers.push_back(ctrl);
            priorities.push_back(7);
            names.push_back(ctrl->getName());  // "SPI0" or "SPI1"
        }
    }

    // ========================================================================
    // Collect SpiHw2 controllers (lower priority: 6)
    // ========================================================================
    const auto& hw2Controllers = SpiHw2::getAll();
    FL_DBG("NRF52: Found " << hw2Controllers.size() << " SpiHw2 controllers");

    for (const auto& ctrl : hw2Controllers) {
        if (ctrl) {
            controllers.push_back(ctrl);
            priorities.push_back(6);
            names.push_back(ctrl->getName());  // "SPI0" or "SPI1"
        }
    }

    // ========================================================================
    // Create unified adapter with all controllers
    // ========================================================================
    if (!controllers.empty()) {
        auto adapter = SpiChannelEngineAdapter::create(
            controllers,
            priorities,
            names,
            "SPI_UNIFIED"
        );

        if (adapter) {
            // Register with highest priority found
            int maxPriority = priorities[0];
            for (size_t i = 1; i < priorities.size(); i++) {
                if (priorities[i] > maxPriority) {
                    maxPriority = priorities[i];
                }
            }

            manager.addDriver(maxPriority, adapter);

            FL_DBG("NRF52: Registered unified SPI driver with " << controllers.size() << " controllers (priority " << maxPriority << ")");
        } else {
            FL_WARN("NRF52: Failed to create unified SPI adapter");
        }
    } else {
        FL_DBG("NRF52: No SPI hardware controllers available");
    }
}

} // namespace detail

namespace platforms {

/// @brief Initialize channel drivers for NRF52
///
/// Called lazily on first access to ChannelManager::instance().
/// Registers platform-specific drivers (SPI hardware) with the bus manager.
void initChannelDrivers() {
    FL_DBG("NRF52: Lazy initialization of channel drivers");

    auto& manager = channelManager();

    // Register runtime PWM EasyDMA clockless driver (priority 5)
    detail::addPwmClocklessIfPossible(manager);

    // Register true SPI hardware (priority 6-7)
    detail::addSpiHardwareIfPossible(manager);

    FL_DBG("NRF52: Channel drivers initialized");
}

} // namespace platforms

} // namespace fl

#endif // FL_IS_NRF52
