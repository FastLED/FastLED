// IWYU pragma: private

#ifndef __INC_CLOCKLESS_ARM_NRF52
#define __INC_CLOCKLESS_ARM_NRF52

/// @file clockless_arm_nrf52.h
/// @brief nRF52 legacy clockless controller routed through the slim bridge.
///
/// `ClocklessController` is a `fl::SlimBridgeController` (issue #4595): the
/// legacy `addLeds<>()` path encodes pixels into a `ChannelData` buffer and
/// hands it to a per-specialization `ClocklessNrf52Driver`. That driver keeps
/// the PWM EasyDMA sequence engine as the byte emitter: each already
/// colour-ordered, scaled and dithered byte is expanded into PWM duty values
/// (8 + XTRA0 entries per byte, MSB first) and played back through the PWM
/// arbiter exactly as before.
///
/// The driver registers itself with `ChannelManager::registry()` from the
/// bridge constructor, so it is linked only when a sketch instantiates a
/// clockless controller (#4630 used-driver-only linking).

#include "platforms/arm/nrf52/is_nrf52.h"

#if defined(FL_IS_NRF52)

#include "fl/chipsets/timing_traits.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/channels/data.h"
#include "fl/channels/driver.h"
#include "fl/channels/manager.h"
#include "fl/channels/slim_bridge_controller.h"
#include "fl/stl/bit_cast.h"
#include "fl/stl/shared_ptr.h"
#include "fl/stl/string.h"
#include "fl/stl/vector.h"

#include "fastled_delay.h"

#include "eorder.h"
#include "fl/system/yield.h"
#include "fl/stl/noexcept.h"
#include "fl/stl/static_assert.h"
namespace fl {

#define FL_CLOCKLESS_CONTROLLER_DEFINED 1
#define FASTLED_NRF52_MAXIMUM_PIXELS_PER_STRING 144 // TODO: Figure out how to safely let this be calller-defined....

// nRF52810 has a single PWM peripheral (PWM0)
// nRF52832 has three PWM peripherals (PWM0, PWM1, PWM2)
// nRF52840 has four PWM peripherals (PWM0, PWM1, PWM2, PWM3)
// NOTE: Update platforms.cpp in root of FastLED library if this changes

extern u32 isrCount;

/// @brief Single-pin clockless driver for nRF52 (PWM EasyDMA sequence engine).
///
/// The input buffer is already colour-ordered, scaled and dithered by the
/// bridge's `PixelIterator`, so `show()` only expands each byte into the PWM
/// sequence buffer and starts playback.
template <u8 _DATA_PIN, typename TIMING, int _XTRA0, bool _FLIP, int _WAIT_TIME_MICROSECONDS>
class ClocklessNrf52Driver : public IChannelDriver {
    // Convert nanoseconds to PWM cycles at 16MHz (CLOCKLESS_FREQUENCY)
    // Formula: cycles = (nanoseconds * PWM_MHz + 500) / 1000
    // The +500 provides rounding to nearest integer
    static constexpr int _T1 = (TIMING::T1 * (CLOCKLESS_FREQUENCY / 1000000UL) + 500) / 1000;
    static constexpr int _T2 = (TIMING::T2 * (CLOCKLESS_FREQUENCY / 1000000UL) + 500) / 1000;
    static constexpr int _T3 = (TIMING::T3 * (CLOCKLESS_FREQUENCY / 1000000UL) + 500) / 1000;

    FL_STATIC_ASSERT(FASTLED_NRF52_MAXIMUM_PIXELS_PER_STRING > 0, "Maximum string length must be positive value (FASTLED_NRF52_MAXIMUM_PIXELS_PER_STRING)");
    FL_STATIC_ASSERT(_T1         >             0 , "negative values are not allowed");
    FL_STATIC_ASSERT(_T2         >             0 , "negative values are not allowed");
    FL_STATIC_ASSERT(_T3         >             0 , "negative values are not allowed");
    FL_STATIC_ASSERT(_T1         <  (0x8000u-2u), "_T1 must fit in 15 bits");
    FL_STATIC_ASSERT(_T2         <  (0x8000u-2u), "_T2 must fit in 15 bits");
    FL_STATIC_ASSERT(_T3         <  (0x8000u-2u), "_T3 must fit in 15 bits");
    FL_STATIC_ASSERT(_T1         <  (0x8000u-2u), "_T0H must fit in 15 bits");
    FL_STATIC_ASSERT(_T1+_T2     <  (0x8000u-2u), "_T1H must fit in 15 bits");
    FL_STATIC_ASSERT(_T1+_T2+_T3 <  (0x8000u-2u), "_TOP must fit in 15 bits");
    FL_STATIC_ASSERT(_T1+_T2+_T3 <= PWM_COUNTERTOP_COUNTERTOP_Msk, "_TOP too large for peripheral");
    // An invalid pin's Nrf52HwPin resolves to P0.00, and this driver never
    // constructs FastPin, so no runtime warning would fire (#5190).
    FL_STATIC_ASSERT(nrf52_pin_routable<_DATA_PIN>(), "This pin is marked invalid in the nRF52 variant table; the PWM driver would drive P0.00 instead. Use a different pin.");

private:
    static const bool     _INITIALIZE_PIN_HIGH = (_FLIP ? 1 : 0);
    static const u16 _POLARITY_BIT        = (_FLIP ? 0 : 0x8000);

    // Buffer sized for maximum (RGBW = 4 bytes per pixel)
    static const u8  _BITS_PER_BYTE      = (8 + _XTRA0);
    static const u8  _BITS_PER_PIXEL_MAX = (8 + _XTRA0) * 4; // Size for RGBW (maximum)
    static const u16 _PWM_BUFFER_COUNT = (_BITS_PER_PIXEL_MAX * FASTLED_NRF52_MAXIMUM_PIXELS_PER_STRING);
    static const u16 _T0H = ((u16)(_T1        ));
    static const u16 _T1H = ((u16)(_T1+_T2    ));
    static const u16 _TOP = ((u16)(_T1+_T2+_T3));

    // may as well be static, as can only attach one LED string per _DATA_PIN....
    static u16 s_SequenceBuffer[_PWM_BUFFER_COUNT];
    static u16 s_SequenceBufferValidElements;
    static volatile u32 s_SequenceBufferInUse;
    static CMinWait<_WAIT_TIME_MICROSECONDS> mWait;  // ensure data has time to latch

    fl::vector<ChannelDataPtr> mEnqueued;
    bool mPinReady;

    FASTLED_NRF52_INLINE_ATTRIBUTE static void startPwmPlayback_InitializePinState() FL_NO_EXCEPT {
        Nrf52HwPin<_DATA_PIN>::setOutput();
        if (_INITIALIZE_PIN_HIGH) {
            Nrf52HwPin<_DATA_PIN>::hi();
        } else {
            Nrf52HwPin<_DATA_PIN>::lo();
        }
    }
    FASTLED_NRF52_INLINE_ATTRIBUTE static void startPwmPlayback_InitializePwmInstance(NRF_PWM_Type * pwm) FL_NO_EXCEPT {

        // Pins must be set before enabling the peripheral
        pwm->PSEL.OUT[0] = Nrf52HwPin<_DATA_PIN>::nrf_pin();
        pwm->PSEL.OUT[1] = NRF_PWM_PIN_NOT_CONNECTED;
        pwm->PSEL.OUT[2] = NRF_PWM_PIN_NOT_CONNECTED;
        pwm->PSEL.OUT[3] = NRF_PWM_PIN_NOT_CONNECTED;
        nrf_pwm_enable(pwm);
        nrf_pwm_configure(pwm, NRF_PWM_CLK_16MHz, NRF_PWM_MODE_UP, _TOP);
        nrf_pwm_decoder_set(pwm, NRF_PWM_LOAD_COMMON, NRF_PWM_STEP_AUTO);

        // clear any prior shorts / interrupt enable bits
        nrf_pwm_shorts_set(pwm, 0);
        nrf_pwm_int_set(pwm, 0);
        // clear all prior events
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_STOPPED);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQSTARTED0);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQSTARTED1);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQEND0);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_SEQEND1);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_PWMPERIODEND);
        nrf_pwm_event_clear(pwm, NRF_PWM_EVENT_LOOPSDONE);
    }
    FASTLED_NRF52_INLINE_ATTRIBUTE static void startPwmPlayback_ConfigurePwmSequence(NRF_PWM_Type * pwm) FL_NO_EXCEPT {
        // config is easy, using SEQ0, no loops...
        nrf_pwm_sequence_t sequenceConfig;
        sequenceConfig.values.p_common = &(s_SequenceBuffer[0]);
        sequenceConfig.length          = s_SequenceBufferValidElements;
        sequenceConfig.repeats         = 0; // send the data once, and only once
        sequenceConfig.end_delay       = 0; // no extra delay at the end of SEQ[0] / SEQ[1]
        nrf_pwm_sequence_set(pwm, 0, &sequenceConfig);
        nrf_pwm_sequence_set(pwm, 1, &sequenceConfig);
        nrf_pwm_loop_set(pwm, 0);

    }
    FASTLED_NRF52_INLINE_ATTRIBUTE static void startPwmPlayback_EnableInterruptsAndShortcuts(NRF_PWM_Type * pwm) FL_NO_EXCEPT {
#if FL_NRF52_USE_PWM_INTERRUPTS
        IRQn_Type irqn = PWM_Arbiter<FL_NRF52_PWM_ID>::getIRQn();
        // TODO: check API results...
        u32 result;

        result = sd_nvic_SetPriority(irqn, FL_NRF52_PWM_INTERRUPT_PRIORITY);
        (void)result;
        result = sd_nvic_EnableIRQ(irqn);
        (void)result;
#endif

        // shortcuts prevent (up to) 4-cycle delay from interrupt handler to next action
        u32 shortsToEnable = 0;
        shortsToEnable |= NRF_PWM_SHORT_SEQEND0_STOP_MASK;        ///< SEQEND[0] --> STOP task.
        shortsToEnable |= NRF_PWM_SHORT_SEQEND1_STOP_MASK;        ///< SEQEND[1] --> STOP task.
        //shortsToEnable |= NRF_PWM_SHORT_LOOPSDONE_SEQSTART0_MASK; ///< LOOPSDONE --> SEQSTART[0] task.
        //shortsToEnable |= NRF_PWM_SHORT_LOOPSDONE_SEQSTART1_MASK; ///< LOOPSDONE --> SEQSTART[1] task.
        shortsToEnable |= NRF_PWM_SHORT_LOOPSDONE_STOP_MASK;      ///< LOOPSDONE --> STOP task.
        nrf_pwm_shorts_set(pwm, shortsToEnable);

        // Mark which events should cause interrupts. ArduinoCore-mbed owns the
        // PWM IRQ handlers, so its playback completion is polled instead.
#if FL_NRF52_USE_PWM_INTERRUPTS
        u32 interruptsToEnable = 0;
        interruptsToEnable |= NRF_PWM_INT_SEQEND0_MASK;
        interruptsToEnable |= NRF_PWM_INT_SEQEND1_MASK;
        interruptsToEnable |= NRF_PWM_INT_LOOPSDONE_MASK;
        interruptsToEnable |= NRF_PWM_INT_STOPPED_MASK;
        nrf_pwm_int_set(pwm, interruptsToEnable);
#else
        nrf_pwm_int_set(pwm, 0);
#endif

    }
    FASTLED_NRF52_INLINE_ATTRIBUTE static void startPwmPlayback_StartTask(NRF_PWM_Type * pwm) FL_NO_EXCEPT {
        nrf_pwm_task_trigger(pwm, NRF_PWM_TASK_SEQSTART0);
    }
    FASTLED_NRF52_INLINE_ATTRIBUTE static bool spinAcquireSequenceBuffer(u32 timeoutMicros = 1000000u) FL_NO_EXCEPT {
        const u32 startMicros = fl::micros();
        while (!tryAcquireSequenceBuffer()) {
            if (static_cast<u32>(fl::micros() - startMicros) >= timeoutMicros) {
                return false;
            }
        }
        return true;
    }
    FASTLED_NRF52_INLINE_ATTRIBUTE static bool tryAcquireSequenceBuffer() FL_NO_EXCEPT {
        return __sync_bool_compare_and_swap(&s_SequenceBufferInUse, 0, 1);
    }
    FASTLED_NRF52_INLINE_ATTRIBUTE static void releaseSequenceBuffer() FL_NO_EXCEPT {
        u32 tmp = __sync_val_compare_and_swap(&s_SequenceBufferInUse, 1, 0);
        if (tmp != 1) {
            // TODO: Error / Assert / log ?
        }
    }

public:
    static void isr_handler() FL_NO_EXCEPT {
        NRF_PWM_Type * pwm = PWM_Arbiter<FL_NRF52_PWM_ID>::getPWM();

        // Currently, only use SEQUENCE 0, so only event
        // of consequence is LOOPSDONE ...
        if (nrf_pwm_event_check(pwm,NRF_PWM_EVENT_STOPPED)) {
            nrf_pwm_event_clear(pwm,NRF_PWM_EVENT_STOPPED);

            // update the minimum time to next call
            mWait.mark();
            // mark the sequence as no longer in use -- pointer, comparator, exchange value
            releaseSequenceBuffer();
            // prevent further interrupts from PWM events
            nrf_pwm_int_set(pwm, 0);
            // Disable PWM interrupts. None of the PWM IRQs are shared
            // with other peripherals, avoiding complexity of shared IRQs.
#if FL_NRF52_USE_PWM_INTERRUPTS
            IRQn_Type irqn = PWM_Arbiter<FL_NRF52_PWM_ID>::getIRQn();
            sd_nvic_DisableIRQ(irqn);
#endif
            // disable the PWM instance
            nrf_pwm_disable(pwm);
            // may take up to 4 cycles for writes to propagate (APB bus @ 16MHz)
            asm __volatile__ ( "NOP; NOP; NOP; NOP;" ) FL_NO_EXCEPT;
            // release the PWM arbiter to be re-used by another LED string
            PWM_Arbiter<FL_NRF52_PWM_ID>::releaseFromIsr();
        }
    }

    ClocklessNrf52Driver() FL_NO_EXCEPT : mPinReady(false) {}

    /// Distinct id per specialization: TIMING types with identical numeric
    /// values are still distinct specializations with distinct static state.
    /// Uses the address of a per-specialization static member, so no
    /// function-local static (and no __cxa_guard) is needed.
    static u32 typeId() FL_NO_EXCEPT {
        return static_cast<u32>(fl::ptr_to_int(&sTypeTag));
    }
    static const char sTypeTag;

    bool canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT override {
        return data && data->isClockless() &&
               data->getPin() == _DATA_PIN &&
               data->getTiming() == makeTimingConfig<TIMING>() &&
               data->getExtraZeroBitsPerByte() == static_cast<u8>(_XTRA0);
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
        if (!mPinReady) {
            FASTLED_NRF52_DEBUGPRINT("Clockless Timings:\n");
            FASTLED_NRF52_DEBUGPRINT("    T0H == %d", _T0H);
            FASTLED_NRF52_DEBUGPRINT("    T1H == %d", _T1H);
            FASTLED_NRF52_DEBUGPRINT("    TOP == %d\n", _TOP);
            // to avoid pin initialization from causing first LED to have invalid color,
            // call mWait.mark() to ensure data latches before color data gets sent.
            startPwmPlayback_InitializePinState();
            mWait.mark();
            mPinReady = true;
        }
        for (fl::size i = 0; i < mEnqueued.size(); ++i) {
            const ChannelDataPtr& ch = mEnqueued[i];
            if (!ch) {
                continue;
            }
            ch->setInUse(true);
            const fl::vector_psram<u8>& bytes = ch->getData();
            // wait for the only sequence buffer to become available
            if (!spinAcquireSequenceBuffer()) {
                ch->setInUse(false);
                continue;
            }
            prepareSequenceBuffers(bytes.data(), static_cast<u32>(bytes.size()));
            // the bytes are now copied into the sequence buffer
            ch->setInUse(false);
            // ensure any prior data had time to latch
            mWait.wait();
            startPwmPlayback(s_SequenceBufferValidElements);
        }
        mEnqueued.clear();
    }

    DriverState poll() FL_NO_EXCEPT override {
        return (s_SequenceBufferInUse != 0) ? DriverState(DriverState::DRAINING)
                                            : DriverState(DriverState::READY);
    }

    fl::string getName() const FL_NO_EXCEPT override {
        fl::string name = fl::string::from_literal("NRF52_CLOCKLESS_P");
        name.append(static_cast<i32>(_DATA_PIN));
        name.append("_T");
        name.append(static_cast<i32>(TIMING::T1));
        name.append("_");
        name.append(static_cast<i32>(TIMING::T2));
        name.append("_");
        name.append(static_cast<i32>(TIMING::T3));
        name.append("_R");
        name.append(static_cast<i32>(TIMING::RESET));
        name.append("_W");
        name.append(static_cast<i32>(_WAIT_TIME_MICROSECONDS));
        name.append("_X");
        name.append(static_cast<i32>(_XTRA0));
        name.append("_F");
        name.append(static_cast<i32>(_FLIP ? 1 : 0));
        // Per-specialization id makes the registration key unique even for
        // TIMING types with identical numeric values.
        name.append("_#");
        name.append(typeId());
        return name;
    }

    Capabilities getCapabilities() const FL_NO_EXCEPT override {
        return Capabilities(true, false);
    }

    template<u8 _BIT>
    FASTLED_NRF52_INLINE_ATTRIBUTE static void WriteBitToSequence(u8 byte, u16 * e) FL_NO_EXCEPT {
        *e = _POLARITY_BIT | (((byte & (1u << _BIT)) == 0) ? _T0H : _T1H);
    }

    FASTLED_NRF52_INLINE_ATTRIBUTE static void WriteByteToSequence(u8 byte, u16 * & e) FL_NO_EXCEPT {
        WriteBitToSequence<7>(byte, e); ++e;
        WriteBitToSequence<6>(byte, e); ++e;
        WriteBitToSequence<5>(byte, e); ++e;
        WriteBitToSequence<4>(byte, e); ++e;
        WriteBitToSequence<3>(byte, e); ++e;
        WriteBitToSequence<2>(byte, e); ++e;
        WriteBitToSequence<1>(byte, e); ++e;
        WriteBitToSequence<0>(byte, e); ++e;
        if (_XTRA0 > 0) {
            for (int i = 0; i < _XTRA0; ++i) {
                WriteBitToSequence<0>(0, e); ++e;
            }
        }
    }

    /// Expand `len` pre-encoded bytes into PWM duty values. Output longer
    /// than FASTLED_NRF52_MAXIMUM_PIXELS_PER_STRING (RGBW-sized) is truncated.
    FASTLED_NRF52_INLINE_ATTRIBUTE static void prepareSequenceBuffers(const u8* bytes, u32 len) FL_NO_EXCEPT {
        s_SequenceBufferValidElements = 0;
        i32    remainingSequenceElements = _PWM_BUFFER_COUNT;
        u16 * e = s_SequenceBuffer;
        for (u32 i = 0; (i < len) && (remainingSequenceElements >= _BITS_PER_BYTE); ++i) {
            WriteByteToSequence(bytes[i], e);
            s_SequenceBufferValidElements += _BITS_PER_BYTE;
            remainingSequenceElements     -= _BITS_PER_BYTE;
        }
    }

    FASTLED_NRF52_INLINE_ATTRIBUTE static void startPwmPlayback(u16 bytesToSend) FL_NO_EXCEPT {
        PWM_Arbiter<FL_NRF52_PWM_ID>::acquire(isr_handler);
        NRF_PWM_Type * pwm = PWM_Arbiter<FL_NRF52_PWM_ID>::getPWM();

        // mark the sequence as being in-use
        __sync_fetch_and_or(&s_SequenceBufferInUse, 1);

        startPwmPlayback_InitializePinState();
        startPwmPlayback_InitializePwmInstance(pwm);
        startPwmPlayback_ConfigurePwmSequence(pwm);
        startPwmPlayback_EnableInterruptsAndShortcuts(pwm);
        startPwmPlayback_StartTask(pwm);
#if !FL_NRF52_USE_PWM_INTERRUPTS
        const u32 playbackMicros = static_cast<u32>(
            (static_cast<u64>(bytesToSend) * static_cast<u64>(_TOP) *
             1000000ULL) /
            static_cast<u64>(CLOCKLESS_FREQUENCY));
        const u32 timeoutMicros = playbackMicros + 1000UL;
        const u32 startMicros = fl::micros();
        while (!nrf_pwm_event_check(pwm, NRF_PWM_EVENT_STOPPED)) {
            if (static_cast<u32>(fl::micros() - startMicros) > timeoutMicros) {
                nrf_pwm_task_trigger(pwm, NRF_PWM_TASK_STOP);
                const u32 stopStartMicros = fl::micros();
                while (!nrf_pwm_event_check(pwm, NRF_PWM_EVENT_STOPPED) &&
                       static_cast<u32>(fl::micros() - stopStartMicros) <=
                           1000UL) {
                    fl::yield();
                }
                nrf_pwm_int_set(pwm, 0);
                nrf_pwm_disable(pwm);
                releaseSequenceBuffer();
                PWM_Arbiter<FL_NRF52_PWM_ID>::releaseFromIsr();
                return;
            }
            fl::yield();
        }
        isr_handler();
#endif
        return;
    }
};

template <u8 _DATA_PIN, typename TIMING, int _XTRA0, bool _FLIP, int _WAIT_TIME_MICROSECONDS>
u16 ClocklessNrf52Driver<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>::s_SequenceBufferValidElements = 0;
template <u8 _DATA_PIN, typename TIMING, int _XTRA0, bool _FLIP, int _WAIT_TIME_MICROSECONDS>
u32 volatile ClocklessNrf52Driver<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>::s_SequenceBufferInUse = 0;
template <u8 _DATA_PIN, typename TIMING, int _XTRA0, bool _FLIP, int _WAIT_TIME_MICROSECONDS>
u16 ClocklessNrf52Driver<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>::s_SequenceBuffer[_PWM_BUFFER_COUNT];
template <u8 _DATA_PIN, typename TIMING, int _XTRA0, bool _FLIP, int _WAIT_TIME_MICROSECONDS>
CMinWait<_WAIT_TIME_MICROSECONDS> ClocklessNrf52Driver<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>::mWait;
template <u8 _DATA_PIN, typename TIMING, int _XTRA0, bool _FLIP, int _WAIT_TIME_MICROSECONDS>
const char ClocklessNrf52Driver<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>::sTypeTag = 0;

/// @brief Driver traits for `SlimBridgeController` (one driver per specialization).
template <u8 _DATA_PIN, typename TIMING, int _XTRA0, bool _FLIP, int _WAIT_TIME_MICROSECONDS>
struct ClocklessNrf52Traits {
    using Driver = ClocklessNrf52Driver<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>;

    /// Storage for this specialization's driver: a static member (no
    /// function-local static guard), handed out as a no-tracking shared_ptr.
    static Driver sDriver;

    static fl::shared_ptr<Driver> instancePtr() FL_NO_EXCEPT {
        return fl::make_shared_no_tracking(sDriver);
    }

    /// The registered driver for this specialization (its name is unique per
    /// pin, timing, wait, XTRA0, FLIP and specialization id).
    static IChannelDriver& instance() FL_NO_EXCEPT { return sDriver; }

    /// Idempotent: skip if this exact driver is already registered.
    static void registerWithManager() FL_NO_EXCEPT {
        ChannelManager& manager = ChannelManager::registry();
        if (manager.findDriverByName(sDriver.getName())) {
            return;
        }
        manager.addDriver(0, instancePtr());
    }
};

template <u8 _DATA_PIN, typename TIMING, int _XTRA0, bool _FLIP, int _WAIT_TIME_MICROSECONDS>
typename ClocklessNrf52Traits<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>::Driver
    ClocklessNrf52Traits<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>::sDriver;

/// @brief nRF52 Clockless LED Controller (slim bridge, issue #4595)
/// @tparam _DATA_PIN Pin number for data line output
/// @tparam TIMING ChipsetTiming structure containing T1, T2, T3, and RESET values
/// @tparam _RGB_ORDER Color order (RGB, GRB, etc.)
/// @tparam _XTRA0 Extra trailing zero bits sent after each byte
/// @tparam _FLIP Invert the PWM output polarity if true
/// @tparam _WAIT_TIME_MICROSECONDS Wait time between updates in microseconds
template <u8 _DATA_PIN, typename TIMING, EOrder _RGB_ORDER = RGB, int _XTRA0 = 0, bool _FLIP = false, int _WAIT_TIME_MICROSECONDS = 10>
class ClocklessController
    : public SlimBridgeController<_DATA_PIN, TIMING, _RGB_ORDER, _WAIT_TIME_MICROSECONDS,
                                  ClocklessNrf52Traits<_DATA_PIN, TIMING, _XTRA0, _FLIP, _WAIT_TIME_MICROSECONDS>,
                                  _XTRA0> {
public:
    u16 getMaxRefreshRate() const FL_NO_EXCEPT override { return 800; }
};

/* nrf_pwm solution
// 
// When the nRF52 softdevice (e.g., BLE) is enabled, the CPU can be pre-empted
// at any time for radio interrupts.  These interrupts cannot be disabled.
// The problem is, even simple BLE advertising interrupts may take **`348μs`**
// (per softdevice 1.40, see http://infocenter.nordicsemi.com/pdf/S140_SDS_v1.3.pdf)
// 
// The nRF52 chips have a decent Easy-DMA-enabled PWM peripheral.
//
// The major downside:
// [] The PWM peripheral has a fixed input buffer size at 16 bits per clock cycle.
//    (each clockless protocol bit == 2 bytes)
//
// The major upsides include:
// [] Fully asynchronous, freeing CPU for other tasks
// [] Softdevice interrupts do not affect PWM clocked output (reliable clocking)
//
// The initial solution generally does the following for showPixels():
// [] wait for a sequence buffer to become available
// [] prepare the entire LED string's sequence (see `prepareSequenceBuffers()`)
// [] ensures minimum wait time from prior sequence's end
//
// Options after initial solution working:
// [] 

// TODO: Double-buffers, so one can be doing DMA while the second
//       buffer is being prepared.
// TODO: Pool of buffers, so can keep N-1 active in DMA, while
//       preparing data in the final buffer?
//       Write another class similar to PWM_Arbiter, only for
//       tracking use of sequence buffers?
// TODO: Use volatile variable to track buffers that the
//       prior DMA operation is finished with, so can fill
//       in those buffers with newly-prepared data...
// apis to send the pre-generated buffer.  This would be essentially asynchronous,
// and result in efficient run time if the pixels are either (a) static, or
// (b) cycle through a limited number of options whose converted results can
// be cached and re-used.  While simple, this method takes lots of extra RAM...
// 16 bits for every full clock (high/low) cycle.
//
// Clockless chips typically send 24 bits (3x 8-bit) per pixel.
// One odd clockless chip sends 36 bits (3x 12-bit) per pixel.
// Each bit requires a 16-bit sequence entry for the PWM peripheral.
// This gives approximately:
//                 24 bpp           36 bpp
// ==========================================
//  1 pixel        48 bytes        72 bytes          
// 32 pixels    1,536 bytes     2,304 bytes
// 64 pixels    3,072 bytes     4,608 bytes
//
//
// UPDATE: this is the method I'm choosing, to get _SOMETHING_
//         clockless working...  3k RAM for 64 pixels is acceptable
//         for a first release, as it allows re-use of FASTLED
//         color correction, dithering, etc. ....
*/

}  // namespace fl
#endif // FL_IS_NRF52
#endif // __INC_CLOCKLESS_ARM_NRF52
