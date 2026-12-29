// IWYU pragma: private

/// @file spi_hw_2_nrf52.cpp
/// @brief NRF52 implementation of Dual-SPI
///
/// This file provides the SPIDualNRF52 class implementation for Nordic nRF52 platforms.
/// All implementation is contained in this single file.

#include "platforms/arm/nrf52/is_nrf52.h"

#ifdef FL_IS_NRF52

#include "platforms/arm/nrf52/spi_hw_2_nrf52.h"
#include "platforms/arm/nrf52/pin_map_nrf52.h"
#include "platforms/arm/nrf52/spi_detranspose_nrf52.h"
#include "fl/stl/allocator.h"
#include "fl/stl/cstring.h"
#include "fl/stl/limits.h"
#include "fl/stl/chrono.h"
#include "fl/system/yield.h"
#include "platforms/shared/spi_manager.h"  // For DMABuffer, TransmitMode, SPIError

namespace fl {

namespace {

inline NRF_TIMER_Type* nrf52DualSpiTimer() FL_NO_EXCEPT {
    // Avoid NRF_TIMER0 (reserved by Nordic SoftDevice S140) and NRF_TIMER2
    // (used by Adafruit bootloader version register).
#ifdef NRF_TIMER3
    return NRF_TIMER3;
#else
    return NRF_TIMER1;
#endif
}

}  // namespace

// ============================================================================
// SPIDualNRF52 Implementation
// ============================================================================

SPIDualNRF52::SPIDualNRF52(int bus_id, const char* name)
    : mBusId(bus_id)
    , mName(name)
    , mSPIM0(NRF_SPIM0)
    , mSPIM1(NRF_SPIM1)
    , mTimer(nrf52DualSpiTimer())
    , mDMABuffer()
    , mMaxBytesPerLane(0)
    , mCurrentTotalSize(0)
    , mBufferAcquired(false)
    , mLane0Buffer(nullptr)
    , mLane1Buffer(nullptr)
    , mBufferSize(0)
    , mTransactionActive(false)
    , mInitialized(false)
    , mClockPin(0)
    , mData0Pin(0)
    , mData1Pin(0)
    , mClockSpeed(0)
    , mPPIChannel0(0)
    , mPPIChannel1(1)
    , mPPIChannel2(2) {
}

SPIDualNRF52::~SPIDualNRF52() {
    cleanup();
}

bool SPIDualNRF52::begin(const SpiHw2::Config& config) {
    if (mInitialized) {
        return true;  // Already initialized
    }

    // Validate bus_num against mBusId if driver has pre-assigned ID
    if (mBusId != -1 && config.bus_num != static_cast<u8>(mBusId)) {
        FL_WARN("SPIDualNRF52: Bus ID mismatch");
        return false;
    }

    // Validate and translate Arduino pins to Nordic physical P0/P1 pins (#5919)
    u32 hw_clk = 0;
    u32 hw_d0 = 0;
    u32 hw_d1 = 0;
    if (!fl::platforms::nrf52ResolvePin(config.clock_pin, hw_clk) ||
        !fl::platforms::nrf52ResolvePin(config.data0_pin, hw_d0)) {
        FL_WARN("SPIDualNRF52: Invalid pin configuration");
        return false;
    }
    const bool has_lane1 = (config.data1_pin >= 0) &&
                           fl::platforms::nrf52ResolvePin(config.data1_pin, hw_d1);

    // Store resolved Nordic hardware pins
    mClockPin = hw_clk;
    mData0Pin = hw_d0;
    mData1Pin = has_lane1 ? hw_d1 : NRF_SPIM_PIN_NOT_CONNECTED;
    mClockSpeed = config.clock_speed_hz;

    // Configure GPIO pins as outputs
    nrf_gpio_cfg_output(mClockPin);
    nrf_gpio_cfg_output(mData0Pin);
    nrf_gpio_pin_clear(mClockPin);
    nrf_gpio_pin_clear(mData0Pin);
    if (has_lane1) {
        nrf_gpio_cfg_output(mData1Pin);
        nrf_gpio_pin_clear(mData1Pin);
    }

    // Ensure SPIM instances are disabled before modifying PSEL/CONFIG/FREQUENCY
    nrf_spim_disable(mSPIM0);
    nrf_spim_disable(mSPIM1);

    // Configure SPIM0 (lane 0 -- drives shared SCK)
    nrf_spim_pins_set(mSPIM0, mClockPin, mData0Pin, NRF_SPIM_PIN_NOT_CONNECTED);
    nrf_spim_configure(mSPIM0, NRF_SPIM_MODE_0, NRF_SPIM_BIT_ORDER_MSB_FIRST);

    // Set frequency based on clock speed
    // Map requested frequency to nearest Nordic frequency constant
    nrf_spim_frequency_t freq;
    if (config.clock_speed_hz >= 8000000) {
        freq = NRF_SPIM_FREQ_8M;
    } else if (config.clock_speed_hz >= 4000000) {
        freq = NRF_SPIM_FREQ_4M;
    } else if (config.clock_speed_hz >= 2000000) {
        freq = NRF_SPIM_FREQ_2M;
    } else if (config.clock_speed_hz >= 1000000) {
        freq = NRF_SPIM_FREQ_1M;
    } else if (config.clock_speed_hz >= 500000) {
        freq = NRF_SPIM_FREQ_500K;
    } else if (config.clock_speed_hz >= 250000) {
        freq = NRF_SPIM_FREQ_250K;
    } else {
        freq = NRF_SPIM_FREQ_125K;
    }

    nrf_spim_frequency_set(mSPIM0, freq);

    // Clear events (keep SPIM disabled until startTransmission() so GPIO
    // holds MOSI/SCK idle-LOW and does not contend with other peripherals).
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_END);
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_STARTED);

    // Configure SPIM1 (lane 1): leave SCK disconnected to avoid driving
    // mClockPin from two SPIM peripherals simultaneously (#5919); SPIM0 drives
    // SCK and PPI starts both SPIM instances on the same 16 MHz clock edge.
    if (has_lane1) {
        nrf_spim_pins_set(mSPIM1, NRF_SPIM_PIN_NOT_CONNECTED, mData1Pin, NRF_SPIM_PIN_NOT_CONNECTED);
        nrf_spim_configure(mSPIM1, NRF_SPIM_MODE_0, NRF_SPIM_BIT_ORDER_MSB_FIRST);
        nrf_spim_frequency_set(mSPIM1, freq);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_STARTED);
    }

    // Configure hardware synchronization: TIMER + PPI
    configureTimer(mClockSpeed);
    configurePPI();
    configureGPIOTE();  // Currently a no-op, but reserved for future use

    mInitialized = true;
    mTransactionActive = false;

    return true;
}

void SPIDualNRF52::end() {
    cleanup();
}

DMABuffer SPIDualNRF52::acquireDMABuffer(size_t bytes_per_lane) {
    if (!mInitialized) {
        return DMABuffer(SPIError::NOT_INITIALIZED);
    }

    // Auto-wait if previous transmission still active
    if (mTransactionActive) {
        if (!waitComplete()) {
            return DMABuffer(SPIError::BUSY);
        }
    }

    // For dual-lane SPI: total size = bytes_per_lane * 2 (interleaved), matching
    // SpiHw2Stub, SPIDualRP2040, SPIDualSAMD21, MultiLaneDevice, and spi_manager.
    constexpr size_t num_lanes = 2;
    constexpr size_t MAX_SIZE = 256 * 1024;
    if (bytes_per_lane > MAX_SIZE / num_lanes) {
        return DMABuffer(SPIError::BUFFER_TOO_LARGE);
    }
    const size_t total_size = bytes_per_lane * num_lanes;

    // Reallocate buffer only if we need more capacity
    if (bytes_per_lane > mMaxBytesPerLane) {
        // Release old buffer
        mDMABuffer.reset();

        // Allocate new DMABuffer with total interleaved size
        mDMABuffer = DMABuffer(total_size);
        if (!mDMABuffer.ok()) {
            return DMABuffer(SPIError::ALLOCATION_FAILED);
        }

        mMaxBytesPerLane = bytes_per_lane;
    }

    mBufferAcquired = true;
    mCurrentTotalSize = total_size;

    // Return a copy of the buffer (shared_ptr will be shared)
    return mDMABuffer;
}

bool SPIDualNRF52::allocateDMABuffers(size_t required_size) {
    if (mBufferSize >= required_size) {
        return true;  // Buffers are already large enough
    }

    // Free old buffers if they exist
    if (mLane0Buffer != nullptr) {
        fl::free(mLane0Buffer);
        mLane0Buffer = nullptr;
    }
    if (mLane1Buffer != nullptr) {
        fl::free(mLane1Buffer);
        mLane1Buffer = nullptr;
    }
    mBufferSize = 0;

    // Allocate new buffers in RAM (required for EasyDMA)
    mLane0Buffer = (u8*)fl::malloc(required_size);
    if (mLane0Buffer == nullptr) {
        FL_WARN("SPIDualNRF52: Failed to allocate lane 0 DMA buffer");
        return false;
    }

    mLane1Buffer = (u8*)fl::malloc(required_size);
    if (mLane1Buffer == nullptr) {
        FL_WARN("SPIDualNRF52: Failed to allocate lane 1 DMA buffer");
        fl::free(mLane0Buffer);
        mLane0Buffer = nullptr;
        return false;
    }

    mBufferSize = required_size;
    return true;
}

bool SPIDualNRF52::transmit(TransmitMode mode) {
    if (!mInitialized || !mBufferAcquired) {
        return false;
    }

    // Mode is a hint - platform may block
    (void)mode;

    if (mCurrentTotalSize == 0) {
        return true;  // Nothing to transmit
    }

    const bool dual_active = (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    fl::span<u8> buffer_span = mDMABuffer.data();

    // SpiHw2 always receives 2-lane transposed data from SpiChannelEngineAdapter
    // (lanes == getLaneCount() == 2), even when only lane 0 has an active pin.
    constexpr size_t num_lanes = 2;
    const size_t bytes_per_lane = mCurrentTotalSize / num_lanes;
    if (bytes_per_lane == 0) {
        return true;
    }
    if (!allocateDMABuffers(bytes_per_lane)) {
        return false;
    }
    fl::platforms::nrf52Detranspose2Lanes(buffer_span.data(), mLane0Buffer, mLane1Buffer, bytes_per_lane);
    nrf_spim_tx_buffer_set(mSPIM0, mLane0Buffer, bytes_per_lane);
    nrf_spim_rx_buffer_set(mSPIM0, nullptr, 0);
    if (dual_active) {
        nrf_spim_tx_buffer_set(mSPIM1, mLane1Buffer, bytes_per_lane);
        nrf_spim_rx_buffer_set(mSPIM1, nullptr, 0);
    }

    // Start synchronized transmission via TIMER + PPI
    startTransmission();

    mTransactionActive = true;
    return true;
}

bool SPIDualNRF52::waitComplete(u32 timeout_ms) {
    if (!mTransactionActive) {
        return true;  // Nothing to wait for
    }

    const bool dual_active = (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool infinite = (timeout_ms == (fl::numeric_limits<u32>::max)());
    const u32 start_ms = fl::millis();

    while (!nrf_spim_event_check(mSPIM0, NRF_SPIM_EVENT_END) ||
           (dual_active && !nrf_spim_event_check(mSPIM1, NRF_SPIM_EVENT_END))) {
        if (!infinite && static_cast<u32>(fl::millis() - start_ms) >= timeout_ms) {
            FL_WARN("SPIDualNRF52: Transaction timeout");
            nrf_spim_disable(mSPIM0);
            if (dual_active) {
                nrf_spim_disable(mSPIM1);
            }
            mTransactionActive = false;
            mBufferAcquired = false;
            mCurrentTotalSize = 0;
            return false;
        }
        fl::yield();
    }

    // Clear events and disable SPIM while idle so MOSI/SCK return to GPIO LOW
    // and release pin ownership cleanly for other peripherals (#5919).
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_END);
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_STARTED);
    nrf_spim_disable(mSPIM0);
    if (dual_active) {
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_STARTED);
        nrf_spim_disable(mSPIM1);
    }

    mTransactionActive = false;

    // AUTO-RELEASE DMA buffer
    mBufferAcquired = false;
    mCurrentTotalSize = 0;

    return true;
}

bool SPIDualNRF52::isBusy() const {
    if (!mInitialized || !mTransactionActive) {
        return false;
    }

    const bool dual_active = (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool spim0_done = nrf_spim_event_check(mSPIM0, NRF_SPIM_EVENT_END);
    const bool spim1_done = !dual_active || nrf_spim_event_check(mSPIM1, NRF_SPIM_EVENT_END);
    return !(spim0_done && spim1_done);
}

bool SPIDualNRF52::isInitialized() const {
    return mInitialized;
}

int SPIDualNRF52::getBusId() const {
    return mBusId;
}

const char* SPIDualNRF52::getName() const {
    return mName;
}

void SPIDualNRF52::cleanup() {
    if (mInitialized) {
        // Wait for any pending transmission
        if (mTransactionActive) {
            waitComplete();
        }

        // Disable SPIM peripherals
        nrf_spim_disable(mSPIM0);
        nrf_spim_disable(mSPIM1);

        // Stop TIMER
        nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_STOP);
        nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_CLEAR);

        // Disable PPI channels
        NRF_PPI->CHENCLR = (1UL << mPPIChannel0) | (1UL << mPPIChannel1) | (1UL << mPPIChannel2);

        // Release GPIOTE resources (currently none allocated)

        // Free DMA buffer
        mDMABuffer.reset();
        mMaxBytesPerLane = 0;
        mCurrentTotalSize = 0;
        mBufferAcquired = false;

        // Free lane buffers
        if (mLane0Buffer != nullptr) {
            fl::free(mLane0Buffer);
            mLane0Buffer = nullptr;
        }
        if (mLane1Buffer != nullptr) {
            fl::free(mLane1Buffer);
            mLane1Buffer = nullptr;
        }
        mBufferSize = 0;

        mInitialized = false;
    }
}

void SPIDualNRF52::configureTimer(u32 clock_speed_hz) {
    // Configure TIMER0 to generate compare events for synchronization
    // TIMER will not generate the actual clock signal, but will trigger
    // SPIM START tasks via PPI for synchronized transmission

    // Stop timer if running
    nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_STOP);
    nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_CLEAR);

    // Configure timer mode
    nrf_timer_mode_set(mTimer, NRF_TIMER_MODE_TIMER);
    nrf_timer_bit_width_set(mTimer, NRF_TIMER_BIT_WIDTH_32);

    // Use 16 MHz prescaler 0 (maximum resolution)
    nrf_timer_frequency_set(mTimer, NRF_TIMER_FREQ_16MHz);

    // Set compare value to trigger at start of transmission
    // For dual-SPI, we just need a single trigger event
    // The SPIM peripherals will handle their own clock generation
#if FL_NRF52_USE_LEGACY_HAL
    nrf_timer_cc_write(mTimer, NRF_TIMER_CC_CHANNEL0, 1);
#else
    nrf_timer_cc_set(mTimer, NRF_TIMER_CC_CHANNEL0, 1);
#endif

    // Enable compare event
    nrf_timer_event_clear(mTimer, NRF_TIMER_EVENT_COMPARE0);

    // Configure timer in one-shot mode (stops after compare)
    nrf_timer_shorts_enable(mTimer, NRF_TIMER_SHORT_COMPARE0_STOP_MASK);
}

void SPIDualNRF52::configurePPI() {
    // Configure PPI channels to synchronize SPIM START tasks
    // All PPI channels connect TIMER0 COMPARE[0] event to SPIM START tasks

    // Get event and task addresses
    u32 timer_compare_event = (u32)&mTimer->EVENTS_COMPARE[0];
    u32 spim0_start_task = (u32)&mSPIM0->TASKS_START;
    u32 spim1_start_task = (u32)&mSPIM1->TASKS_START;

    // Configure PPI channel 1: TIMER.COMPARE[0] -> SPIM0.START
    NRF_PPI->CH[mPPIChannel1].EEP = timer_compare_event;
    NRF_PPI->CH[mPPIChannel1].TEP = spim0_start_task;

    // Configure PPI channel 2: TIMER.COMPARE[0] -> SPIM1.START (only if lane 1 enabled)
    if (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
        NRF_PPI->CH[mPPIChannel2].EEP = timer_compare_event;
        NRF_PPI->CH[mPPIChannel2].TEP = spim1_start_task;
        NRF_PPI->CHENSET = (1UL << mPPIChannel1) | (1UL << mPPIChannel2);
    } else {
        NRF_PPI->CHENCLR = (1UL << mPPIChannel2);
        NRF_PPI->CHENSET = (1UL << mPPIChannel1);
    }

    // Note: PPI channel 0 is reserved for GPIOTE clock toggle (not implemented yet)
}

void SPIDualNRF52::configureGPIOTE() {
    // Note: For dual-SPI on nRF52, GPIOTE clock toggle is not strictly necessary
    // because each SPIM peripheral generates its own clock signal on the configured
    // clock pin. Since both SPIM0 and SPIM1 are configured with the same clock pin,
    // they will both drive it (though this should be carefully considered in hardware).
    //
    // In a true dual-SPI setup, you would typically:
    // - Use separate data pins (mData0Pin, mData1Pin) ✓ We do this
    // - Share a common clock pin ✓ Both SPIM peripherals configured with mClockPin
    // - Synchronize START via PPI ✓ Implemented above
    //
    // GPIOTE could be used if we needed to generate a custom clock signal,
    // but since SPIM peripherals handle clock generation internally, we skip this.
    //
    // If future implementation requires external clock control:
    // - Configure GPIOTE channel 0 in TASK mode
    // - Set pin to mClockPin
    // - Configure toggle operation
    // - Connect TIMER COMPARE event to GPIOTE TOGGLE task via PPI channel 0
}

void SPIDualNRF52::startTransmission() {
    // Reset TIMER counter to 0 before starting so CC[0]=1 fires immediately on
    // every frame (without TASK_CLEAR, frame 2 waits 268s for 32-bit wrap; #5919).
    nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_STOP);
    nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_CLEAR);
    nrf_timer_event_clear(mTimer, NRF_TIMER_EVENT_COMPARE0);

    // Enable SPIM(s) and clear events right before PPI trigger
    nrf_spim_enable(mSPIM0);
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_END);
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_STARTED);
    if (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
        nrf_spim_enable(mSPIM1);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_STARTED);
    }

    // Start the timer - triggers COMPARE[0] at tick 1 -> PPI starts SPIM(s)
    nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_START);
}

// ============================================================================
// Static Registration - New Polymorphic Pattern
// ============================================================================

namespace platforms {

/// @brief Initialize nRF52 SpiHw2 instances
///
/// This function is called lazily by SpiHw2::getAll() on first access.
/// It replaces the old FL_INIT-based static initialization.
void initSpiHw2Instances() {
    // NRF52 has at least SPIM0 and SPIM1 available for dual-SPI
    // Create one logical dual-SPI controller (using SPIM0+SPIM1)
    static auto controller0 = fl::make_shared<SPIDualNRF52>(0, "SPIM0+1");
    SpiHw2::registerInstance(controller0);
}

}  // namespace platforms

}  // namespace fl

#endif  // FL_IS_NRF52
