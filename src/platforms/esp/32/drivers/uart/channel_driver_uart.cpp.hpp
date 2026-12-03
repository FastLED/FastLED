// IWYU pragma: private

/// @file channel_driver_uart.cpp
/// @brief UART implementation of ChannelEngine for ESP32
///
/// Uses wave10 encoding with dynamic LUT generation from chipset timing.
/// Supports multi-timing by reinitializing the UART peripheral when the
/// baud rate changes between chipset groups.

#include "platforms/esp/32/drivers/uart/channel_driver_uart.h"
#include "fl/chipsets/chipset_timing_config.h"
#include "fl/system/delay.h"
#include "fl/log/log.h"
#include "fl/task/executor.h"
#include "fl/log/log.h"
#include "fl/stl/algorithm.h"
#include "fl/stl/charconv.h"
#include "fl/system/trace.h"
#include "fl/log/log.h"
#include "fl/stl/noexcept.h"

namespace fl {

//=============================================================================
// Constructor / Destructor
//=============================================================================

ChannelEngineUART::ChannelEngineUART(fl::shared_ptr<IUartPeripheral> peripheral,
                                     int uart_num) FL_NO_EXCEPT
    : mPeripheral(fl::move(peripheral)),
      mInitialized(false),
      mCurrentBaudRate(0),
      mCurrentDataBits(0),
      mUartNum(uart_num),
      mCurrentGroupIndex(0) {
    if (!mPeripheral) {
        FL_WARN("UART: Null peripheral pointer in constructor");
    }
}

ChannelEngineUART::~ChannelEngineUART() {
    // Bounded wait for any active hardware transmission before tearing down
    if (mPeripheral && mPeripheral->isInitialized()) {
        if (mPeripheral->isBusy() && !mPeripheral->waitTxDone(2000)) {
            FL_ERROR("UART: Destructor timeout waiting for TX completion");
        }
        mPeripheral->deinitialize();
        mInitialized = false;
    }

    // Release in-use flags and clear state
    for (auto& channel : mEnqueuedChannels) {
        if (channel) {
            channel->setInUse(false);
        }
    }
    mEnqueuedChannels.clear();
    releaseTransmittingChannels();

    mScratchBuffer.clear();
    mEncodedBuffer.clear();
    mLutCache.clear();
}

void ChannelEngineUART::releaseTransmittingChannels() FL_NO_EXCEPT {
    for (auto& channel : mTransmittingChannels) {
        if (channel) {
            channel->setInUse(false);
        }
    }
    mTransmittingChannels.clear();
    mChipsetGroups.clear();
    mCurrentGroupIndex = 0;
}

bool ChannelEngineUART::canHandle(const ChannelDataPtr& data) const FL_NO_EXCEPT {
    if (!data) {
        return false;
    }
    // Reject SPI chipsets
    if (data->isSpi()) {
        return false;
    }
    // Validate that the chipset's timing is representable via UART wave10
    const ChipsetTimingConfig& timing = data->getTiming();
    return canRepresentTiming(timing);
}

//=============================================================================
// Public Interface - IChannelDriver Implementation
//=============================================================================

void ChannelEngineUART::enqueue(ChannelDataPtr channelData) FL_NO_EXCEPT {
    if (channelData) {
        mEnqueuedChannels.push_back(channelData);
    }
}

void ChannelEngineUART::show() FL_NO_EXCEPT {
    FL_SCOPED_TRACE;

    if (!mEnqueuedChannels.empty()) {
        if (!mPeripheral) {
            FL_WARN("UART: show() called with null peripheral; dropping frame");
            for (auto& channel : mEnqueuedChannels) {
                if (channel) {
                    channel->setInUse(false);
                }
            }
            mEnqueuedChannels.clear();
            return;
        }

        // Wait for previous transmission to complete before mutating active state
        if (!waitForReady()) {
            FL_WARN("UART: show() timed out waiting for previous transmission; dropping frame");
            for (auto& channel : mEnqueuedChannels) {
                if (channel) {
                    channel->setInUse(false);
                }
            }
            mEnqueuedChannels.clear();
            return;
        }

        // Mark all enqueued channels as in use before starting transmission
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
        fl::sort(mChipsetGroups.begin(), mChipsetGroups.end(),
                 [](const ChipsetGroup& a, const ChipsetGroup& b) FL_NO_EXCEPT {
                     size_t maxSizeA = 0;
                     for (const auto& channel : a.mChannels) {
                         size_t size = channel->getSize();
                         if (size > maxSizeA) {
                             maxSizeA = size;
                         }
                     }

                     size_t maxSizeB = 0;
                     for (const auto& channel : b.mChannels) {
                         size_t size = channel->getSize();
                         if (size > maxSizeB) {
                             maxSizeB = size;
                         }
                     }

                     u64 transmissionTimeA =
                         static_cast<u64>(maxSizeA) *
                         a.mTiming.total_period_ns();
                     u64 transmissionTimeB =
                         static_cast<u64>(maxSizeB) *
                         b.mTiming.total_period_ns();

                     return transmissionTimeA < transmissionTimeB;
                 });

        // UART is single-lane: flatten multi-channel groups into sequential transmissions
        fl::vector<ChannelDataPtr> flatChannelList;
        for (const auto& group : mChipsetGroups) {
            for (const auto& channel : group.mChannels) {
                flatChannelList.push_back(channel);
            }
        }

        // Replace chipset groups with single-channel "groups" for sequential transmission
        mChipsetGroups.clear();
        for (const auto& channel : flatChannelList) {
            ChipsetGroup singleChannelGroup{channel->getTiming(), {}};
            singleChannelGroup.mChannels.push_back(channel);
            mChipsetGroups.push_back(fl::move(singleChannelGroup));
        }

        // Begin transmission of first valid channel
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

IChannelDriver::DriverState ChannelEngineUART::poll() FL_NO_EXCEPT {
    // If not initialized or peripheral missing, release any lingering state
    if (!mInitialized || !mPeripheral) {
        if (!mTransmittingChannels.empty()) {
            releaseTransmittingChannels();
        }
        return DriverState::READY;
    }

    // Poll UART peripheral state
    bool busy = mPeripheral->isBusy();

    if (!busy) {
        // Current group completed - check if more groups need transmission
        while (!mChipsetGroups.empty() &&
               mCurrentGroupIndex + 1 < mChipsetGroups.size()) {
            mCurrentGroupIndex++;
            if (beginTransmission(fl::span<const ChannelDataPtr>(
                    mChipsetGroups[mCurrentGroupIndex].mChannels.data(),
                    mChipsetGroups[mCurrentGroupIndex].mChannels.size()))) {
                return DriverState::DRAINING;
            }
        }

        // All groups completed - release channels and return READY
        releaseTransmittingChannels();
        return DriverState::READY;
    }

    // Transmission in progress - return DRAINING
    return DriverState::DRAINING;
}

//=============================================================================
// Private Methods - LUT Cache
//=============================================================================

const Wave10Lut& ChannelEngineUART::getOrBuildLut(const ChipsetTimingConfig& timing) FL_NO_EXCEPT {
    // Search cache
    for (const auto& entry : mLutCache) {
        if (entry.mTiming == timing) {
            return entry.mLut;
        }
    }

    // Build and cache new LUT
    LutCacheEntry newEntry;
    newEntry.mTiming = timing;
    newEntry.mLut = buildWave10Lut(timing);
    newEntry.mBaudRate = newEntry.mLut.baudRate(timing);
    mLutCache.push_back(newEntry);
    return mLutCache.back().mLut;
}

//=============================================================================
// Private Methods - Transmission
//=============================================================================

bool ChannelEngineUART::beginTransmission(
    fl::span<const ChannelDataPtr> channelData) FL_NO_EXCEPT {

    FL_DBG("UART: beginTransmission() called with " << channelData.size() << " channel(s)");

    if (!mPeripheral || channelData.size() == 0) {
        FL_DBG("UART: No peripheral or channels to transmit");
        return false;
    }

    // UART is single-lane only - show() guarantees single channel per transmission
    if (channelData.size() != 1) {
        FL_WARN("UART: Expected exactly 1 channel, got " << channelData.size() << " (internal error)");
        return false;
    }

    const ChannelDataPtr& channel = channelData[0];
    if (!channel) {
        return false;
    }
    int pin = channel->getPin();
    const ChipsetTimingConfig& timing = channel->getTiming();
    size_t dataSize = channel->getSize();

    FL_DBG("UART: Channel pin=" << pin << ", dataSize=" << dataSize);

    if (dataSize == 0) {
        return false;
    }

    // Get or build the wave LUT for this timing FIRST — the selected
    // frame geometry (wave10 = 8 data bits @ 5 pulses/bit, wave8-frame
    // = 6 data bits @ 4 pulses/bit) determines both the baud rate and
    // the UART word length.
    const Wave10Lut& lut = getOrBuildLut(timing);
    if (lut.pulses_per_bit == 0) {
        FL_WARN("UART: timing not representable by any wave geometry");
        return false;
    }
    const u32 required_baud = lut.baudRate(timing);
    const u8 required_data_bits = lut.dataBits();

    // Initialize or reinitialize UART peripheral if needed
    if (!mInitialized || mCurrentBaudRate != required_baud ||
        mCurrentDataBits != required_data_bits) {
        if (mInitialized) {
            // Reinitialize with new baud rate / word length
            FL_DBG("UART: Reinitializing peripheral (baud change: " << mCurrentBaudRate << " -> " << required_baud << ")");
            mPeripheral->deinitialize();
            mInitialized = false;
        }

        FL_DBG("UART: Initializing peripheral with baud=" << required_baud << ", pin=" << pin);

        UartPeripheralConfig config(
            required_baud,      // mBaudRate (derived from timing + geometry)
            pin,                // mTxPin
            -1,                 // mRxPin (not used)
            4096,               // mTxBufferSize (4 KB for DMA)
            256,                // mRxBufferSize (minimum required by ESP-IDF)
            1,                  // mStopBits (N1)
            mUartNum,           // which UART block (1 or 2 — FastLED#3576 Phase 2)
            required_data_bits  // mDataBits (8 = wave10, 6 = wave8-frame)
        );

        if (!mPeripheral->initialize(config)) {
            FL_WARN("UART: Peripheral initialization failed");
            return false;
        }

        FL_DBG("UART: Peripheral initialized successfully");
        mInitialized = true;
        mCurrentBaudRate = required_baud;
        mCurrentDataBits = required_data_bits;
    }

    // Prepare scratch buffer (copy LED RGB data)
    if (!prepareScratchBuffer(channelData, dataSize)) {
        return false;
    }

    // Encode LED data to UART bytes using wave10 encoding
    size_t required_encoded_size = calculateUartBufferSize(dataSize);
    mEncodedBuffer.resize(required_encoded_size);
    if (mEncodedBuffer.size() != required_encoded_size) {
        FL_WARN("UART: Failed to allocate encoded buffer (" << required_encoded_size << " bytes)");
        return false;
    }

    size_t encoded_bytes = encodeLedsToUart(
        mScratchBuffer.data(),
        dataSize,
        mEncodedBuffer.data(),
        mEncodedBuffer.size(),
        lut);

    FL_DBG("UART: Encoded " << encoded_bytes << " bytes from " << dataSize << " LED bytes");

    if (encoded_bytes == 0) {
        FL_WARN("UART: Encoding failed (required=" << required_encoded_size << " bytes)");
        return false;
    }

    // Submit encoded data to UART peripheral
    FL_DBG("UART: Writing " << encoded_bytes << " bytes to peripheral");
    if (!mPeripheral->writeBytes(mEncodedBuffer.data(), encoded_bytes)) {
        FL_WARN("UART: Write failed (size=" << encoded_bytes << " bytes)");
        return false;
    }

    FL_DBG("UART: Write successful, transmission started (non-blocking DMA)");
    return true;
}

bool ChannelEngineUART::prepareScratchBuffer(
    fl::span<const ChannelDataPtr> channelData,
    size_t maxChannelSize) FL_NO_EXCEPT {

    if (channelData.empty() || !channelData[0] || maxChannelSize == 0) {
        return false;
    }

    mScratchBuffer.resize(maxChannelSize);
    if (mScratchBuffer.size() != maxChannelSize) {
        FL_WARN("UART: Failed to allocate scratch buffer (" << maxChannelSize << " bytes)");
        return false;
    }

    const auto& srcData = channelData[0]->getData();
    if (srcData.size() < maxChannelSize) {
        FL_WARN("UART: Channel data shorter than expected (" << srcData.size() << " < " << maxChannelSize << ")");
        return false;
    }
    fl::memcpy(mScratchBuffer.data(), srcData.data(), maxChannelSize);
    return true;
}

//=============================================================================
// Factory Function
//=============================================================================

fl::shared_ptr<IChannelDriver> createUartEngine(int uart_num,
                                                int tx_pin,
                                                u32 baud_rate) FL_NO_EXCEPT {
    (void)uart_num;
    (void)tx_pin;
    (void)baud_rate;
    return nullptr;
}

} // namespace fl
