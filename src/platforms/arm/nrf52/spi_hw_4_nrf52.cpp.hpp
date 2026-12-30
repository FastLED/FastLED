// IWYU pragma: private

/// @file spi_hw_4_nrf52.cpp
/// @brief NRF52840 implementation of Quad-SPI
///
/// This file provides the SPIQuadNRF52 class implementation for Nordic nRF52840/52833 platforms.
/// All implementation is contained in this single file.

#include "platforms/arm/nrf52/is_nrf52.h"

// Only compile on nRF52840/52833 (requires SPIM3 for quad-lane operation)
#if defined(FL_IS_NRF52840) || defined(FL_IS_NRF52833)

#include "platforms/arm/nrf52/spi_hw_4_nrf52.h"
#include "platforms/arm/nrf52/pin_map_nrf52.h"
#include "platforms/arm/nrf52/rx_device_nrf52.h"
#include "platforms/arm/nrf52/spi_detranspose_nrf52.h"
#include "fl/stl/allocator.h"
#include "fl/stl/cstring.h"
#include "fl/stl/limits.h"
#include "fl/stl/chrono.h"
#include "fl/system/yield.h"
#include "platforms/shared/spi_manager.h"  // For DMABuffer, TransmitMode, SPIError

namespace fl {

namespace {

inline NRF_TIMER_Type* nrf52QuadSpiTimer() FL_NO_EXCEPT {
#ifdef NRF_TIMER4
    return NRF_TIMER4;
#else
    return NRF_TIMER1;
#endif
}

}  // namespace

// ============================================================================
// SPIQuadNRF52 Implementation
// ============================================================================

SPIQuadNRF52::SPIQuadNRF52(int bus_id, const char* name)
    : mBusId(bus_id)
    , mName(name)
    , mSPIM0(NRF_SPIM0)
    , mSPIM1(NRF_SPIM1)
    , mSPIM2(NRF_SPIM2)
    , mSPIM3(NRF_SPIM3)
    , mTimer(nrf52QuadSpiTimer())
    , mDMABuffer()
    , mMaxBytesPerLane(0)
    , mCurrentTotalSize(0)
    , mBufferAcquired(false)
    , mLane0Buffer(nullptr)
    , mLane1Buffer(nullptr)
    , mLane2Buffer(nullptr)
    , mLane3Buffer(nullptr)
    , mBufferSize(0)
    , mTransactionActive(false)
    , mInitialized(false)
    , mClockPin(0)
    , mData0Pin(0)
    , mData1Pin(0)
    , mData2Pin(0)
    , mData3Pin(0)
    , mClockSpeed(0)
    , mPPIChannel4(4)
    , mPPIChannel5(5)
    , mPPIChannel6(6)
    , mPPIChannel7(7) {
}

SPIQuadNRF52::~SPIQuadNRF52() {
    cleanup();
}

bool SPIQuadNRF52::begin(const SpiHw4::Config& config) {
    if (mInitialized) {
        return true;  // Already initialized
    }

    // Validate bus_num against mBusId if driver has pre-assigned ID
    if (mBusId != -1 && config.bus_num != static_cast<u8>(mBusId)) {
        FL_WARN("SPIQuadNRF52: Bus ID mismatch");
        return false;
    }

    // Validate and translate Arduino pins to Nordic physical P0/P1 pins (#5919).
    // Only clock_pin and data0_pin are required; data1..3 are optional so
    // SpiChannelEngineAdapter can drive 1..4 lanes through this controller
    // without touching unused SPIM instances (e.g. SPIM3 RX capture).
    u32 hw_clk = 0, hw_d0 = 0, hw_d1 = 0, hw_d2 = 0, hw_d3 = 0;
    if (!fl::platforms::nrf52ResolvePin(config.clock_pin, hw_clk) ||
        !fl::platforms::nrf52ResolvePin(config.data0_pin, hw_d0)) {
        FL_WARN("SPIQuadNRF52: Invalid pin configuration");
        return false;
    }
    const bool has_d1 = (config.data1_pin >= 0) &&
                        fl::platforms::nrf52ResolvePin(config.data1_pin, hw_d1);
    const bool has_d2 = (config.data2_pin >= 0) &&
                        fl::platforms::nrf52ResolvePin(config.data2_pin, hw_d2);
    const bool has_d3 = (config.data3_pin >= 0) &&
                        fl::platforms::nrf52ResolvePin(config.data3_pin, hw_d3);

    if (has_d3 && !Nrf52SpimRxDevice::tryAcquireSpim3ForTx()) {
        FL_WARN("SPIQuadNRF52: Cannot claim SPIM3 for lane 3 while Nrf52SpimRxDevice is active");
        return false;
    }

    // Store resolved Nordic hardware pins
    mClockPin = hw_clk;
    mData0Pin = hw_d0;
    mData1Pin = has_d1 ? hw_d1 : NRF_SPIM_PIN_NOT_CONNECTED;
    mData2Pin = has_d2 ? hw_d2 : NRF_SPIM_PIN_NOT_CONNECTED;
    mData3Pin = has_d3 ? hw_d3 : NRF_SPIM_PIN_NOT_CONNECTED;
    mClockSpeed = config.clock_speed_hz;

    // Configure GPIO pins as outputs
    nrf_gpio_cfg_output(mClockPin);
    nrf_gpio_cfg_output(mData0Pin);
    nrf_gpio_pin_clear(mClockPin);
    nrf_gpio_pin_clear(mData0Pin);
    if (has_d1) { nrf_gpio_cfg_output(mData1Pin); nrf_gpio_pin_clear(mData1Pin); }
    if (has_d2) { nrf_gpio_cfg_output(mData2Pin); nrf_gpio_pin_clear(mData2Pin); }
    if (has_d3) { nrf_gpio_cfg_output(mData3Pin); nrf_gpio_pin_clear(mData3Pin); }

    // Ensure active SPIM peripherals are disabled before changing PSEL/CONFIG/FREQUENCY
    nrf_spim_disable(mSPIM0);
    if (has_d1) { nrf_spim_disable(mSPIM1); }
    if (has_d2) { nrf_spim_disable(mSPIM2); }
    if (has_d3) { nrf_spim_disable(mSPIM3); }

    // Set frequency based on clock speed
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

    // Configure SPIM0 (lane 0 -- drives shared SCK). Leave disabled until
    // startTransmission() so GPIO holds MOSI/SCK idle-LOW between frames
    // and never blocks other peripherals (e.g. PWM) from using the same pin.
    nrf_spim_pins_set(mSPIM0, mClockPin, mData0Pin, NRF_SPIM_PIN_NOT_CONNECTED);
    nrf_spim_configure(mSPIM0, NRF_SPIM_MODE_0, NRF_SPIM_BIT_ORDER_MSB_FIRST);
    nrf_spim_frequency_set(mSPIM0, freq);
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_END);
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_STARTED);

    // Configure SPIM1..3 only when their data lanes are active; leave SCK
    // disconnected so only SPIM0 drives mClockPin (#5919).
    if (has_d1) {
        nrf_spim_pins_set(mSPIM1, NRF_SPIM_PIN_NOT_CONNECTED, mData1Pin, NRF_SPIM_PIN_NOT_CONNECTED);
        nrf_spim_configure(mSPIM1, NRF_SPIM_MODE_0, NRF_SPIM_BIT_ORDER_MSB_FIRST);
        nrf_spim_frequency_set(mSPIM1, freq);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_STARTED);
    }
    if (has_d2) {
        nrf_spim_pins_set(mSPIM2, NRF_SPIM_PIN_NOT_CONNECTED, mData2Pin, NRF_SPIM_PIN_NOT_CONNECTED);
        nrf_spim_configure(mSPIM2, NRF_SPIM_MODE_0, NRF_SPIM_BIT_ORDER_MSB_FIRST);
        nrf_spim_frequency_set(mSPIM2, freq);
        nrf_spim_event_clear(mSPIM2, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM2, NRF_SPIM_EVENT_STARTED);
    }
    if (has_d3) {
        nrf_spim_pins_set(mSPIM3, NRF_SPIM_PIN_NOT_CONNECTED, mData3Pin, NRF_SPIM_PIN_NOT_CONNECTED);
        nrf_spim_configure(mSPIM3, NRF_SPIM_MODE_0, NRF_SPIM_BIT_ORDER_MSB_FIRST);
        nrf_spim_frequency_set(mSPIM3, freq);
        nrf_spim_event_clear(mSPIM3, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM3, NRF_SPIM_EVENT_STARTED);
    }

    // Configure hardware synchronization: TIMER + PPI
    configureTimer(mClockSpeed);
    configurePPI();

    mInitialized = true;
    mTransactionActive = false;

    return true;
}

void SPIQuadNRF52::end() {
    cleanup();
}

DMABuffer SPIQuadNRF52::acquireDMABuffer(size_t bytes_per_lane) {
    if (!mInitialized) {
        return DMABuffer(SPIError::NOT_INITIALIZED);
    }

    // Auto-wait if previous transmission still active
    if (mTransactionActive) {
        if (!waitComplete()) {
            return DMABuffer(SPIError::BUSY);
        }
    }

    // For quad-lane SPI: total size = bytes_per_lane * 4 (interleaved), matching
    // SpiHw4Stub, SPIQuadRP2040, SPIQuadSAMD51, MultiLaneDevice, and spi_manager.
    constexpr size_t num_lanes = 4;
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

bool SPIQuadNRF52::allocateDMABuffers(size_t required_size) {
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
    if (mLane2Buffer != nullptr) {
        fl::free(mLane2Buffer);
        mLane2Buffer = nullptr;
    }
    if (mLane3Buffer != nullptr) {
        fl::free(mLane3Buffer);
        mLane3Buffer = nullptr;
    }
    mBufferSize = 0;

    // Allocate new buffers in RAM (required for EasyDMA)
    mLane0Buffer = (u8*)fl::malloc(required_size);
    if (mLane0Buffer == nullptr) {
        FL_WARN("SPIQuadNRF52: Failed to allocate lane 0 DMA buffer");
        return false;
    }

    mLane1Buffer = (u8*)fl::malloc(required_size);
    if (mLane1Buffer == nullptr) {
        FL_WARN("SPIQuadNRF52: Failed to allocate lane 1 DMA buffer");
        fl::free(mLane0Buffer);
        mLane0Buffer = nullptr;
        return false;
    }

    mLane2Buffer = (u8*)fl::malloc(required_size);
    if (mLane2Buffer == nullptr) {
        FL_WARN("SPIQuadNRF52: Failed to allocate lane 2 DMA buffer");
        fl::free(mLane0Buffer);
        fl::free(mLane1Buffer);
        mLane0Buffer = nullptr;
        mLane1Buffer = nullptr;
        return false;
    }

    mLane3Buffer = (u8*)fl::malloc(required_size);
    if (mLane3Buffer == nullptr) {
        FL_WARN("SPIQuadNRF52: Failed to allocate lane 3 DMA buffer");
        fl::free(mLane0Buffer);
        fl::free(mLane1Buffer);
        fl::free(mLane2Buffer);
        mLane0Buffer = nullptr;
        mLane1Buffer = nullptr;
        mLane2Buffer = nullptr;
        return false;
    }

    mBufferSize = required_size;
    return true;
}

bool SPIQuadNRF52::transmit(TransmitMode mode) {
    if (!mInitialized || !mBufferAcquired) {
        return false;
    }

    // Mode is a hint - platform may block
    (void)mode;

    if (mCurrentTotalSize == 0) {
        return true;  // Nothing to transmit
    }

    const bool has_d1 = (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool has_d2 = (mData2Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool has_d3 = (mData3Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    fl::span<u8> buffer_span = mDMABuffer.data();

    // SpiHw4 always receives 4-lane transposed data from SpiChannelEngineAdapter
    // (lanes == getLaneCount() == 4), even when only a subset of data pins are active.
    constexpr size_t num_lanes = 4;
    const size_t bytes_per_lane = mCurrentTotalSize / num_lanes;
    if (bytes_per_lane == 0) {
        return true;
    }
    if (!allocateDMABuffers(bytes_per_lane)) {
        return false;
    }
    fl::platforms::nrf52Detranspose4Lanes(buffer_span.data(), mLane0Buffer, mLane1Buffer,
                                          mLane2Buffer, mLane3Buffer, bytes_per_lane);
    nrf_spim_tx_buffer_set(mSPIM0, mLane0Buffer, bytes_per_lane);
    nrf_spim_rx_buffer_set(mSPIM0, nullptr, 0);
    if (has_d1) {
        nrf_spim_tx_buffer_set(mSPIM1, mLane1Buffer, bytes_per_lane);
        nrf_spim_rx_buffer_set(mSPIM1, nullptr, 0);
    }
    if (has_d2) {
        nrf_spim_tx_buffer_set(mSPIM2, mLane2Buffer, bytes_per_lane);
        nrf_spim_rx_buffer_set(mSPIM2, nullptr, 0);
    }
    if (has_d3) {
        nrf_spim_tx_buffer_set(mSPIM3, mLane3Buffer, bytes_per_lane);
        nrf_spim_rx_buffer_set(mSPIM3, nullptr, 0);
    }

    // Start synchronized transmission via TIMER + PPI
    startTransmission();

    mTransactionActive = true;
    return true;
}

bool SPIQuadNRF52::waitComplete(u32 timeout_ms) {
    if (!mTransactionActive) {
        return true;  // Nothing to wait for
    }

    const bool has_d1 = (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool has_d2 = (mData2Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool has_d3 = (mData3Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool infinite = (timeout_ms == (fl::numeric_limits<u32>::max)());
    const u32 start_ms = fl::millis();

    // Wait for all active SPIM peripherals to complete
    while (!nrf_spim_event_check(mSPIM0, NRF_SPIM_EVENT_END) ||
           (has_d1 && !nrf_spim_event_check(mSPIM1, NRF_SPIM_EVENT_END)) ||
           (has_d2 && !nrf_spim_event_check(mSPIM2, NRF_SPIM_EVENT_END)) ||
           (has_d3 && !nrf_spim_event_check(mSPIM3, NRF_SPIM_EVENT_END))) {
        if (!infinite && static_cast<u32>(fl::millis() - start_ms) >= timeout_ms) {
            FL_WARN("SPIQuadNRF52: Transaction timeout");
            nrf_spim_disable(mSPIM0);
            if (has_d1) { nrf_spim_disable(mSPIM1); }
            if (has_d2) { nrf_spim_disable(mSPIM2); }
            if (has_d3) { nrf_spim_disable(mSPIM3); }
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
    if (has_d1) {
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_STARTED);
        nrf_spim_disable(mSPIM1);
    }
    if (has_d2) {
        nrf_spim_event_clear(mSPIM2, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM2, NRF_SPIM_EVENT_STARTED);
        nrf_spim_disable(mSPIM2);
    }
    if (has_d3) {
        nrf_spim_event_clear(mSPIM3, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM3, NRF_SPIM_EVENT_STARTED);
        nrf_spim_disable(mSPIM3);
    }

    mTransactionActive = false;

    // AUTO-RELEASE DMA buffer
    mBufferAcquired = false;
    mCurrentTotalSize = 0;

    return true;
}

bool SPIQuadNRF52::isBusy() const {
    if (!mInitialized || !mTransactionActive) {
        return false;
    }

    const bool has_d1 = (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool has_d2 = (mData2Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool has_d3 = (mData3Pin != NRF_SPIM_PIN_NOT_CONNECTED);
    const bool done = nrf_spim_event_check(mSPIM0, NRF_SPIM_EVENT_END) &&
                      (!has_d1 || nrf_spim_event_check(mSPIM1, NRF_SPIM_EVENT_END)) &&
                      (!has_d2 || nrf_spim_event_check(mSPIM2, NRF_SPIM_EVENT_END)) &&
                      (!has_d3 || nrf_spim_event_check(mSPIM3, NRF_SPIM_EVENT_END));
    return !done;
}

bool SPIQuadNRF52::isInitialized() const {
    return mInitialized;
}

int SPIQuadNRF52::getBusId() const {
    return mBusId;
}

const char* SPIQuadNRF52::getName() const {
    return mName;
}

void SPIQuadNRF52::cleanup() {
    if (mInitialized) {
        // Wait for any pending transmission
        if (mTransactionActive) {
            waitComplete();
        }

        // Disable only active SPIM peripherals (do not disturb SPIM3 RX when unused)
        nrf_spim_disable(mSPIM0);
        if (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED) { nrf_spim_disable(mSPIM1); }
        if (mData2Pin != NRF_SPIM_PIN_NOT_CONNECTED) { nrf_spim_disable(mSPIM2); }
        if (mData3Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
            nrf_spim_disable(mSPIM3);
            Nrf52SpimRxDevice::releaseSpim3ForTx();
        }

        // Stop TIMER
        nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_STOP);
        nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_CLEAR);

        // Disable PPI channels
        NRF_PPI->CHENCLR = (1UL << mPPIChannel4) | (1UL << mPPIChannel5) |
                           (1UL << mPPIChannel6) | (1UL << mPPIChannel7);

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
        if (mLane2Buffer != nullptr) {
            fl::free(mLane2Buffer);
            mLane2Buffer = nullptr;
        }
        if (mLane3Buffer != nullptr) {
            fl::free(mLane3Buffer);
            mLane3Buffer = nullptr;
        }
        mBufferSize = 0;

        mInitialized = false;
    }
}

void SPIQuadNRF52::configureTimer(u32 clock_speed_hz) {
    // Configure TIMER1 to generate compare events for synchronization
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
    // For quad-SPI, we just need a single trigger event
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

void SPIQuadNRF52::configurePPI() {
    // Configure PPI channels only for active SPIM lanes
    u32 timer_compare_event = (u32)&mTimer->EVENTS_COMPARE[0];
    NRF_PPI->CHENCLR = (1UL << mPPIChannel4) | (1UL << mPPIChannel5) |
                       (1UL << mPPIChannel6) | (1UL << mPPIChannel7);

    u32 mask = (1UL << mPPIChannel4);
    NRF_PPI->CH[mPPIChannel4].EEP = timer_compare_event;
    NRF_PPI->CH[mPPIChannel4].TEP = (u32)&mSPIM0->TASKS_START;

    if (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
        NRF_PPI->CH[mPPIChannel5].EEP = timer_compare_event;
        NRF_PPI->CH[mPPIChannel5].TEP = (u32)&mSPIM1->TASKS_START;
        mask |= (1UL << mPPIChannel5);
    }
    if (mData2Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
        NRF_PPI->CH[mPPIChannel6].EEP = timer_compare_event;
        NRF_PPI->CH[mPPIChannel6].TEP = (u32)&mSPIM2->TASKS_START;
        mask |= (1UL << mPPIChannel6);
    }
    if (mData3Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
        NRF_PPI->CH[mPPIChannel7].EEP = timer_compare_event;
        NRF_PPI->CH[mPPIChannel7].TEP = (u32)&mSPIM3->TASKS_START;
        mask |= (1UL << mPPIChannel7);
    }

    NRF_PPI->CHENSET = mask;
}

void SPIQuadNRF52::startTransmission() {
    // Reset TIMER counter to 0 before starting so CC[0]=1 fires immediately on
    // every frame (without TASK_CLEAR, frame 2 waits 268s for 32-bit wrap; #5919).
    nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_STOP);
    nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_CLEAR);
    nrf_timer_event_clear(mTimer, NRF_TIMER_EVENT_COMPARE0);

    // Enable active SPIMs and clear events right before PPI trigger
    nrf_spim_enable(mSPIM0);
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_END);
    nrf_spim_event_clear(mSPIM0, NRF_SPIM_EVENT_STARTED);
    if (mData1Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
        nrf_spim_enable(mSPIM1);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM1, NRF_SPIM_EVENT_STARTED);
    }
    if (mData2Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
        nrf_spim_enable(mSPIM2);
        nrf_spim_event_clear(mSPIM2, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM2, NRF_SPIM_EVENT_STARTED);
    }
    if (mData3Pin != NRF_SPIM_PIN_NOT_CONNECTED) {
        nrf_spim_enable(mSPIM3);
        nrf_spim_event_clear(mSPIM3, NRF_SPIM_EVENT_END);
        nrf_spim_event_clear(mSPIM3, NRF_SPIM_EVENT_STARTED);
    }

    // Start the timer - triggers COMPARE[0] at tick 1 -> PPI starts active SPIMs
    nrf_timer_task_trigger(mTimer, NRF_TIMER_TASK_START);
}

// ============================================================================
// Static Registration - New Polymorphic Pattern
// ============================================================================

namespace platforms {

/// @brief Initialize nRF52 SpiHw4 instances
///
/// This function is called lazily by SpiHw4::getAll() on first access.
/// It replaces the old FL_INIT-based static initialization.
void initSpiHw4Instances() {
    // NRF52840/52833 has all four SPIM peripherals (SPIM0-3) available for quad-SPI
    // Create one logical quad-SPI controller (using SPIM0+SPIM1+SPIM2+SPIM3)
    static auto controller0 = fl::make_shared<SPIQuadNRF52>(0, "SPIM0+1+2+3");
    SpiHw4::registerInstance(controller0);
}

}  // namespace platforms

}  // namespace fl

#endif  // FL_IS_NRF52840 || FL_IS_NRF52833
