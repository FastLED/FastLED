// IWYU pragma: private

/// @file channel_driver_parlio.cpp
/// @brief Parallel IO implementation of ChannelDriver for ESP32-P4/C6/H2/C5
///
/// This implementation uses ESP32's Parallel IO (PARLIO) peripheral to drive
/// multiple LED strips simultaneously on parallel GPIO pins. It supports
/// ESP32-P4, ESP32-C6, ESP32-H2, and ESP32-C5 variants that have PARLIO
/// hardware. Note: ESP32-S3 does NOT have PARLIO (it has LCD peripheral
/// instead).
///
/// This is a runtime-configurable implementation supporting 1-16 channels with
/// power-of-2 data widths (1, 2, 4, 8, 16) determined at construction time.
///
/// This file now contains only channel management logic. All hardware-specific
/// operations have been moved to parlio_engine.{h,cpp}.

#include "fl/stl/compiler_control.h"

#include "platforms/esp/32/drivers/parlio/channel_driver_parlio.h"
#include "fl/channels/config.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/system/delay.h"
#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/log/log.h"
#include "fl/stl/algorithm.h"
#include "fl/system/fastpin.h"
#include "fl/system/trace.h"
#include "fl/stl/assert.h"
#include "fl/stl/noexcept.h"

    // The test may have 3000 LEDs, but we use streaming buffers for large strips
#ifndef FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL
#define FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL 300
#endif // defined(FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL)

namespace fl {

namespace {

inline bool isValidParlioOutputPin(int pin) FL_NO_EXCEPT {
    if (pin < 0 || pin >= 64) {
        return false;
    }
#if defined(_FL_VALID_PIN_MASK)
    return (_FL_VALID_PIN_MASK & (1ULL << pin)) != 0;
#else
    return true;
#endif
}

} // namespace

//=============================================================================
// Constructors / Destructors - Implementation Class
//=============================================================================

ChannelDriverPARLIOImpl::ChannelDriverPARLIOImpl(size_t data_width) FL_NO_EXCEPT
    : mDriver(detail::ParlioEngine::getInstance()),
      mInitialized(false),
      mDataWidth(data_width),
      mCurrentGroupIndex(0),
      mReversedPinOrder(false) {

    // Validate data width
    if (data_width != 1 && data_width != 2 && data_width != 4 &&
        data_width != 8 && data_width != 16) {
        FL_WARN("PARLIO: Invalid data_width=" << data_width << " (must be 1, 2, 4, 8, or 16)");
        // Constructor will still complete, but initialization will fail
        return;
    }
}

ChannelDriverPARLIOImpl::~ChannelDriverPARLIOImpl() {
    // Wait for any active transmissions to complete
    // Must check for READY (not just !BUSY) since poll() can return DRAINING
    DriverState state = poll();
    u32 start = mDriver.peripheral()->millis();
    while (state.state != DriverState::READY && state.state != DriverState::ERROR) {
        if (mDriver.peripheral()->millis() - start >= 2000) {
            FL_ERROR("PARLIO: Destructor timeout waiting for READY");
            break;
        }
        mDriver.peripheral()->delayMicroseconds(100);
        state = poll();
    }

    // Release any remaining in-use flags and clear state
    for (auto& channel : mEnqueuedChannels) {
        if (channel) {
            channel->setInUse(false);
        }
    }
    mEnqueuedChannels.clear();
    releaseTransmittingChannels();
    mScratchBuffer.clear();
}

void ChannelDriverPARLIOImpl::releaseTransmittingChannels() FL_NO_EXCEPT {
    for (auto& channel : mTransmittingChannels) {
        if (channel) {
            channel->setInUse(false);
        }
    }
    mTransmittingChannels.clear();
    mChipsetGroups.clear();
    mCurrentGroupIndex = 0;
}

bool ChannelDriverPARLIOImpl::canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT {
    if (!data) {
        return false;
    }
    // Clockless drivers only handle non-SPI chipsets
    return !data->isSpi();
}

// NOTE: Old ISR callback functions (txDoneCallback, transposeAndQueueNextChunk, generateRingBuffer)
// have been removed. These belonged to the old architecture where the channel driver implemented
// its own ISR handling. The new architecture delegates all hardware operations to ParlioEngine HAL.


//=============================================================================
// Public Interface - IChannelDriver Implementation
//=============================================================================

void ChannelDriverPARLIOImpl::enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT {
    if (channelData) {
        mEnqueuedChannels.push_back(channelData);
    }
}

void ChannelDriverPARLIOImpl::setReversedPinOrder(bool reversed_pin_order) FL_NO_EXCEPT {
    mReversedPinOrder = reversed_pin_order;
}

void ChannelDriverPARLIOImpl::show() FL_NO_EXCEPT {
    FL_SCOPED_TRACE;
    if (!mEnqueuedChannels.empty()) {
        // Wait for previous transmission to complete before mutating active state
        if (!waitForReady()) {
            FL_WARN("PARLIO: show() timed out waiting for previous transmission; dropping frame");
            for (auto& channel : mEnqueuedChannels) {
                if (channel) {
                    channel->setInUse(false);
                }
            }
            mEnqueuedChannels.clear();
            return;
        }

        // Mark all channels as in use before transmission
        for (auto& channel : mEnqueuedChannels) {
            channel->setInUse(true);
        }

        // Move enqueued channels to transmitting channels
        mTransmittingChannels = fl::move(mEnqueuedChannels);
        mEnqueuedChannels.clear();

        // Group channels by chipset timing configuration
        mChipsetGroups.clear();
        mCurrentGroupIndex = 0;

        for (size_t i = 0; i < mTransmittingChannels.size(); i++) {
            const ChannelDataPtr& channel = mTransmittingChannels[i];
            const ChipsetTimingConfig& timing = channel->getTiming();

            // Find existing group with matching timing
            bool found = false;
            for (size_t j = 0; j < mChipsetGroups.size(); j++) {
                // Compare timing configurations
                if (mChipsetGroups[j].mTiming == timing) {
                    mChipsetGroups[j].mChannels.push_back(channel);
                    found = true;
                    break;
                }
            }

            // Create new group if no match found
            if (!found) {
                ChipsetGroup newGroup{timing, {}};
                newGroup.mChannels.push_back(channel);
                mChipsetGroups.push_back(fl::move(newGroup));
            }
        }

        // Sort groups by transmission time (fastest first)
        // Transmission time = LED count * (T1 + T2 + T3)
        // This allows faster transmissions to complete first, reducing latency
        // for shorter/faster strips while longer/slower strips are still being prepared
        // Timing groups are unbounded; heapsort keeps worst-case O(n log n)
        // without instantiating the larger introsort path in this driver.
        if (mChipsetGroups.size() > 1) {
            fl::detail::heap_sort(mChipsetGroups.begin(), mChipsetGroups.end(),
                     [](const ChipsetGroup& a, const ChipsetGroup& b) FL_NO_EXCEPT {
                         // Find max channel size in group a
                         size_t maxSizeA = 0;
                         for (const auto& channel : a.mChannels) {
                             size_t size = channel->getSize();
                             if (size > maxSizeA) {
                                 maxSizeA = size;
                             }
                         }

                         // Find max channel size in group b
                         size_t maxSizeB = 0;
                         for (const auto& channel : b.mChannels) {
                             size_t size = channel->getSize();
                             if (size > maxSizeB) {
                                 maxSizeB = size;
                             }
                         }

                         // Calculate transmission time: LED count * bit period
                         // Note: Using 64-bit to avoid overflow (max ~4 billion ns)
                         u64 transmissionTimeA = static_cast<u64>(maxSizeA) * a.mTiming.total_period_ns();
                         u64 transmissionTimeB = static_cast<u64>(maxSizeB) * b.mTiming.total_period_ns();

                         // Sort by transmission time ascending (faster groups first)
                         return transmissionTimeA < transmissionTimeB;
                     });
        }

        for (auto& group : mChipsetGroups) {
            // Oversized groups are rejected by beginTransmission; only valid
            // hardware lane counts need sorting (at most 16 channels).
            if (group.mChannels.size() > 16) {
#if defined(FASTLED_LOG_PARLIO_ENABLED) && FL_HAS_WARN
                // Preserve the diagnostic without sorting an invalid group.
                bool has_unique_pins = true;
                for (size_t i = 1; i < group.mChannels.size() && has_unique_pins; ++i) {
                    for (size_t j = 0; j < i; ++j) {
                        if (group.mChannels[i]->getPin() == group.mChannels[j]->getPin()) {
                            has_unique_pins = false;
                            break;
                        }
                    }
                }
                if (!has_unique_pins) {
                    FL_LOG_PARLIO("PARLIO: Channels in group " << group.mTiming.name << " have non-unique pins");
                }
#endif
                continue;
            }
            // sort each member of the group by their pin orders.
            bool reversed = mReversedPinOrder;
            fl::sort_small(group.mChannels.begin(), group.mChannels.end(), [reversed](const ChannelDataPtr& a, const ChannelDataPtr& b) FL_NO_EXCEPT {
                if (reversed) {
                    return b->getPin() < a->getPin();
                }
                return a->getPin() < b->getPin();
            });
            bool has_unique_pins = true;
            for (size_t i = 1; i < group.mChannels.size(); i++) {
                if (group.mChannels[i]->getPin() == group.mChannels[i - 1]->getPin()) {
                    has_unique_pins = false;
                    break;
                }
            }
            if (!has_unique_pins) {
                FL_LOG_PARLIO("PARLIO: Channels in group " << group.mTiming.name << " have non-unique pins");
            }
        }

        // Begin transmission of first valid chipset group
        bool started = false;
        while (mCurrentGroupIndex < mChipsetGroups.size()) {
            if (beginTransmission(fl::span<const ChannelDataPtr>(
                    mChipsetGroups[mCurrentGroupIndex].mChannels.data(),
                    mChipsetGroups[mCurrentGroupIndex].mChannels.size()))) {
                started = true;
                break;
            }
            mCurrentGroupIndex++;
        }
        if (!started) {
            releaseTransmittingChannels();
        }
    }
}

IChannelDriver::DriverState ChannelDriverPARLIOImpl::poll() FL_NO_EXCEPT {
    // If not initialized, we're ready (no hardware to poll)
    if (!mInitialized) {
        if (!mTransmittingChannels.empty()) {
            releaseTransmittingChannels();
        }
        return DriverState::READY;
    }

    // Poll HAL state
    detail::ParlioEngineState halState = mDriver.poll();

    switch (halState) {
        case detail::ParlioEngineState::READY:
            // Current group completed - check if more groups need transmission
            while (!mChipsetGroups.empty() && mCurrentGroupIndex + 1 < mChipsetGroups.size()) {
                mCurrentGroupIndex++;
                if (beginTransmission(fl::span<const ChannelDataPtr>(
                        mChipsetGroups[mCurrentGroupIndex].mChannels.data(),
                        mChipsetGroups[mCurrentGroupIndex].mChannels.size()))) {
                    return DriverState::DRAINING;
                }
            }

            // All groups completed - clear in-use flags and state
            releaseTransmittingChannels();
            return DriverState::READY;

        case detail::ParlioEngineState::DRAINING:
            // Current group still transmitting - return DRAINING
            return DriverState::DRAINING;

        case detail::ParlioEngineState::BUSY:
            return DriverState::BUSY;

        case detail::ParlioEngineState::ERROR:
            // Clear in-use flags on error
            releaseTransmittingChannels();
            return DriverState::ERROR;

        default:
            releaseTransmittingChannels();
            return DriverState::ERROR;
    }
}

void ChannelDriverPARLIOImpl::setPollNeededCallback(PollNeededCallback callback) FL_NO_EXCEPT {
    mDriver.setPollNeededCallback(callback);
}

//=============================================================================
// Private Methods - Transmission
//=============================================================================

bool ChannelDriverPARLIOImpl::beginTransmission(
    fl::span<const ChannelDataPtr> channelData) FL_NO_EXCEPT {

    // Validate channel data first (before initialization)
    if (channelData.size() == 0) {
        return false;
    }

    // Validate channel count is within bounds
    size_t channel_count = channelData.size();
    if (channel_count > 16) {
        FL_WARN("PARLIO: Too many channels (got " << channel_count << ", max 16)");
        return false;
    }

    // Validate channel count matches data_width constraints
    size_t required_width = selectDataWidth(channel_count);
    if (required_width != mDataWidth) {
        FL_WARN("PARLIO: Channel count " << channel_count << " requires data_width=" << required_width << " but this instance is data_width=" << mDataWidth);
        return false;
    }

    // Extract and validate GPIO pins from channel data
    fl::vector<int> pins;
    for (size_t i = 0; i < channel_count; i++) {
        int pin = channelData[i]->getPin();
        if (!isValidParlioOutputPin(pin)) {
            FL_WARN("PARLIO: Invalid output GPIO " << pin << " for this ESP32 target; refusing to configure PARLIO");
            return false;
        }
        pins.push_back(pin);
    }

    // Fill remaining pins with -1 for dummy lanes (unused)
    for (size_t i = channel_count; i < mDataWidth; i++) {
        pins.push_back(-1);
    }

    // Extract timing configuration from first channel. Every lane shares one
    // encoding, so wave3 needs the consent of all of them.
    ChipsetTimingConfig timing = channelData[0]->getTiming();

    // Validate LED data and find maximum channel size
    size_t maxChannelSize = 0;
    bool hasData = false;

    for (size_t i = 0; i < channelData.size(); i++) {
        if (!channelData[i]) {
            FL_WARN("PARLIO: Null channel data at index " << i);
            return false;
        }
        timing.allow_wave3 = timing.allow_wave3 && channelData[i]->getTiming().allow_wave3;

        size_t dataSize = channelData[i]->getSize();

        if (dataSize > 0) {
            hasData = true;
            if (dataSize > maxChannelSize) {
                maxChannelSize = dataSize;
            }
        }
    }

    if (!hasData || maxChannelSize == 0) {
        return false;
    }

    // Calculate max LEDs for buffer sizing (cap at 300 to avoid excessive memory usage)

    size_t actualLeds = maxChannelSize / 3;
    size_t maxLeds = (actualLeds < FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL) ? actualLeds : FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL;

    // Initialize HAL if needed
    if (!mDriver.initialize(mDataWidth, pins, timing, maxLeds)) {
        FL_WARN("PARLIO: HAL initialization failed (data_width=" << mDataWidth << ", channels=" << channel_count << ", maxLeds=" << maxLeds << "). Try reducing FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL or FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES");
        return false;
    }

    mInitialized = true;

    // Prepare scratch buffer (per-lane layout)
    if (!prepareScratchBuffer(channelData, maxChannelSize)) {
        return false;
    }

    // Calculate total buffer size (all lanes)
    size_t totalBufferSize = channelData.size() * maxChannelSize;

    // Delegate to HAL (blocking call)
    if (!mDriver.beginTransmission(
            mScratchBuffer.data(),
            totalBufferSize,        // ITERATION 9 FIX: Pass total buffer size, not per-lane size
            channelData.size(),
            maxChannelSize)) {
        FL_WARN("PARLIO: Transmission failed");
        return false;
    }
    return true;
}

bool ChannelDriverPARLIOImpl::prepareScratchBuffer(
    fl::span<const ChannelDataPtr> channelData,
    size_t maxChannelSize) FL_NO_EXCEPT {

    // Guard against integer overflow when computing total scratch buffer size
    if (channelData.size() > 0 &&
        maxChannelSize > (static_cast<size_t>(-1) / channelData.size())) {
        FL_WARN("PARLIO: Scratch buffer size overflow");
        return false;
    }

    // Resize scratch buffer (per-lane layout)
    size_t totalSize = channelData.size() * maxChannelSize;
    mScratchBuffer.resize(totalSize);
    if (mScratchBuffer.size() != totalSize) {
        FL_WARN("PARLIO: Failed to allocate scratch buffer (" << totalSize << " bytes)");
        return false;
    }

    // Copy channel data to scratch buffer with right-padding
    for (size_t i = 0; i < channelData.size(); i++) {
        size_t dataSize = channelData[i]->getSize();
        u8* laneDst = mScratchBuffer.data() + (i * maxChannelSize);

        const auto& srcData = channelData[i]->getData();

        // Safety check: Zero-fill empty channels instead of leaking stale bytes
        if (srcData.size() == 0 || dataSize == 0) {
            FL_WARN("PARLIO: Channel " << i << " has empty data (size=" << srcData.size() << "), zero-filling lane");
            fl::memset(laneDst, 0, maxChannelSize);
            continue;
        }

        if (dataSize < maxChannelSize) {
            // Right-pad with zeros
            fl::memcpy(laneDst, srcData.data(), dataSize);
            fl::memset(laneDst + dataSize, 0, maxChannelSize - dataSize);
        } else {
            fl::memcpy(laneDst, srcData.data(), maxChannelSize);
        }
    }
    return true;
}

//=============================================================================
// Polymorphic Wrapper Class Implementation
//=============================================================================

ChannelDriverPARLIO::ChannelDriverPARLIO() FL_NO_EXCEPT
    : mCurrentDataWidth(0),
      mPhase(TransmitPhase::IDLE),
      mPollNeededCallback(),
      mCurrentSpiChannelIndex(0),
      mSpiInitialized(false) {}

ChannelDriverPARLIO::~ChannelDriverPARLIO() {
    if (mPhase != TransmitPhase::IDLE) {
        waitForReady();
    }
    for (auto& channel : mEnqueuedChannels) {
        if (channel) {
            channel->setInUse(false);
        }
    }
    mEnqueuedChannels.clear();
    releaseAllChannels();
    mCurrentDataWidth = 0;
}

void ChannelDriverPARLIO::releaseAllChannels() FL_NO_EXCEPT {
    for (auto& channel : mTransmittingChannels) {
        if (channel) {
            channel->setInUse(false);
        }
    }
    mTransmittingChannels.clear();
    mPendingSpi.clear();
    mCurrentSpiChannelIndex = 0;
    mPhase = TransmitPhase::IDLE;
}

bool ChannelDriverPARLIO::canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT {
    if (!data) {
        return false;
    }
    // Accept both clockless and SPI channels
    return true;
}

void ChannelDriverPARLIO::enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT {
    if (channelData) {
        mEnqueuedChannels.push_back(channelData);
    }
}

void ChannelDriverPARLIO::show() FL_NO_EXCEPT {
    FL_SCOPED_TRACE;
    if (mEnqueuedChannels.empty()) return;

    // Wait for any active transmission to complete before mutating driver state
    if (!waitForReady()) {
        FL_WARN("PARLIO: show() timed out waiting for previous transmission; dropping frame");
        for (auto& channel : mEnqueuedChannels) {
            if (channel) {
                channel->setInUse(false);
            }
        }
        mEnqueuedChannels.clear();
        return;
    }

    // Mark all enqueued channels as in use and move to transmitting list
    for (auto& channel : mEnqueuedChannels) {
        channel->setInUse(true);
    }
    mTransmittingChannels = fl::move(mEnqueuedChannels);
    mEnqueuedChannels.clear();

    // Separate clockless and SPI channels
    fl::vector<ChannelDataPtr> clocklessChannels;
    mPendingSpi.clear();

    for (auto& channel : mTransmittingChannels) {
        if (channel->isSpi()) {
            mPendingSpi.push_back(channel);
        } else {
            clocklessChannels.push_back(channel);
        }
    }

    // Begin transmission: clockless first, then SPI
    if (!clocklessChannels.empty()) {
        if (beginClocklessTransmission(clocklessChannels)) {
            mPhase = TransmitPhase::CLOCKLESS;
            return;
        }
    }
    if (!mPendingSpi.empty()) {
        if (beginSpiTransmission()) {
            mPhase = TransmitPhase::SPI;
            return;
        }
    }

    // Nothing started - release all channels cleanly
    releaseAllChannels();
}

IChannelDriver::DriverState ChannelDriverPARLIO::poll() FL_NO_EXCEPT {
    switch (mPhase) {
        case TransmitPhase::IDLE:
            return DriverState::READY;

        case TransmitPhase::CLOCKLESS: {
            if (!mClocklessDriver) {
                releaseAllChannels();
                return DriverState::ERROR;
            }
            DriverState state = mClocklessDriver->poll();
            if (state == DriverState::READY) {
                // Clockless done - transition to SPI if pending
                if (!mPendingSpi.empty()) {
                    if (beginSpiTransmission()) {
                        mPhase = TransmitPhase::SPI;
                        return DriverState::DRAINING;
                    }
                    releaseAllChannels();
                    return DriverState::ERROR;
                }
                // All done
                releaseAllChannels();
                return DriverState::READY;
            }
            if (state == DriverState::ERROR) {
                releaseAllChannels();
                return DriverState::ERROR;
            }
            return state;
        }

        case TransmitPhase::SPI: {
            detail::ParlioEngineState halState = detail::ParlioEngine::getInstance().poll();

            if (halState == detail::ParlioEngineState::READY) {
                // Current SPI channel completed - check if more pending
                while (mCurrentSpiChannelIndex + 1 < mPendingSpi.size()) {
                    mCurrentSpiChannelIndex++;
                    if (beginSingleSpiChannel(mPendingSpi[mCurrentSpiChannelIndex])) {
                        return DriverState::DRAINING;
                    }
                }

                // All SPI channels completed
                releaseAllChannels();
                return DriverState::READY;
            }

            if (halState == detail::ParlioEngineState::DRAINING) {
                return DriverState::DRAINING;
            }
            if (halState == detail::ParlioEngineState::BUSY) {
                return DriverState::BUSY;
            }

            // Error
            releaseAllChannels();
            return DriverState::ERROR;
        }

        default:
            releaseAllChannels();
            return DriverState::ERROR;
    }
}

void ChannelDriverPARLIO::setPollNeededCallback(PollNeededCallback callback) FL_NO_EXCEPT {
    mPollNeededCallback = callback;
    detail::ParlioEngine::getInstance().setPollNeededCallback(mPollNeededCallback);
    if (mClocklessDriver) {
        mClocklessDriver->setPollNeededCallback(mPollNeededCallback);
    }
}

bool ChannelDriverPARLIO::beginClocklessTransmission(
    fl::span<const ChannelDataPtr> channelData) FL_NO_EXCEPT {
    if (channelData.size() == 0) {
        return false;
    }

    size_t channel_count = channelData.size();
    if (channel_count > 16) {
        FL_WARN("PARLIO: Too many clockless channels (got " << channel_count << ", max 16)");
        return false;
    }

    size_t required_width = selectDataWidth(channel_count);
    if (required_width == 0) {
        FL_WARN("PARLIO: Invalid clockless channel count " << channel_count);
        return false;
    }

    // Create or reconfigure clockless driver
    if (!mClocklessDriver || mCurrentDataWidth != required_width) {
        mClocklessDriver = fl::make_unique<ChannelDriverPARLIOImpl>(required_width);
        mClocklessDriver->setPollNeededCallback(mPollNeededCallback);
        mCurrentDataWidth = required_width;
    }

    // Enqueue all clockless channels and show
    for (const auto& ch : channelData) {
        mClocklessDriver->enqueue(ch);
    }
    mClocklessDriver->show();
    return true;
}

bool ChannelDriverPARLIO::beginSpiTransmission() FL_NO_EXCEPT {
    for (mCurrentSpiChannelIndex = 0; mCurrentSpiChannelIndex < mPendingSpi.size(); ++mCurrentSpiChannelIndex) {
        if (beginSingleSpiChannel(mPendingSpi[mCurrentSpiChannelIndex])) {
            return true;
        }
    }
    return false;
}

bool ChannelDriverPARLIO::beginSingleSpiChannel(const ChannelDataPtr& channelData) FL_NO_EXCEPT {
    if (!channelData || !channelData->isSpi()) return false;

    // Extract SPI config from channel data
    const ChipsetVariant& chipset = channelData->getChipset();
    const SpiChipsetConfig* spiConfig = chipset.ptr<SpiChipsetConfig>();
    if (!spiConfig) {
        FL_WARN("PARLIO_SPI: Channel is not SPI type");
        return false;
    }

    // Build pin vector: lane 0 = clock, lane 1 = data
    fl::vector<int> pins;
    pins.push_back(spiConfig->clockPin);
    pins.push_back(spiConfig->dataPin);

    // Get encoded SPI bytes
    const auto& encodedData = channelData->getData();
    if (encodedData.empty()) return false;

    size_t dataSize = encodedData.size();

    // Initialize engine in SPI mode
    auto& driver = detail::ParlioEngine::getInstance();
    if (!driver.initializeSpi(pins, spiConfig->timing.clock_hz, dataSize)) {
        FL_WARN("PARLIO_SPI: HAL initialization failed");
        return false;
    }
    mSpiInitialized = true;

    // Prepare scratch buffer (single lane - raw SPI bytes)
    mSpiScratchBuffer.resize(dataSize);
    if (mSpiScratchBuffer.size() != dataSize) {
        FL_WARN("PARLIO_SPI: Failed to allocate scratch buffer (" << dataSize << " bytes)");
        return false;
    }
    fl::memcpy(mSpiScratchBuffer.data(), encodedData.data(), dataSize);

    // Transmit (single lane, laneStride = dataSize)
    if (!driver.beginTransmission(mSpiScratchBuffer.data(), dataSize, 1, dataSize)) {
        FL_WARN("PARLIO_SPI: Transmission failed");
        return false;
    }
    return true;
}

ParlioDebugMetrics getParlioDebugMetrics() FL_NO_EXCEPT {
    const detail::ParlioDebugMetrics engine_metrics =
        detail::ParlioEngine::getInstance().getDebugMetrics();
    ParlioDebugMetrics metrics = {};
    metrics.mStartTimeUs = engine_metrics.mStartTimeUs;
    metrics.mEndTimeUs = engine_metrics.mEndTimeUs;
    metrics.mIsrCount = engine_metrics.mIsrCount;
    metrics.mChunksQueued = engine_metrics.mChunksQueued;
    metrics.mChunksCompleted = engine_metrics.mChunksCompleted;
    metrics.mBytesTotal = engine_metrics.mBytesTotal;
    metrics.mBytesTransmitted = engine_metrics.mBytesTransmitted;
    metrics.mTxDoneCount = engine_metrics.mTxDoneCount;
    metrics.mWorkerIsrCount = engine_metrics.mWorkerIsrCount;
    metrics.mUnderrunCount = engine_metrics.mUnderrunCount;
    metrics.mRingCount = engine_metrics.mRingCount;
    metrics.mErrorCode = engine_metrics.mErrorCode;
    metrics.mRingError = engine_metrics.mRingError;
    metrics.mHardwareIdle = engine_metrics.mHardwareIdle;
    metrics.mTransmissionActive = engine_metrics.mTransmissionActive;
    return metrics;
}

} // namespace fl
