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
#include "platforms/esp/32/drivers/parlio/parlio_split_plan.h"
#include "platforms/esp/is_esp.h"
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

namespace fl {

namespace {

constexpr size_t kUnlimitedBuffer =
    FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES / detail::ParlioRingBuffer3::RING_BUFFER_COUNT;

// An ESP32-P4 has the memory for the ring, and splitting is untested there.
#ifdef FL_IS_ESP_32P4
constexpr bool kSplitGroups = false;
#else
constexpr bool kSplitGroups = true;
#endif

/// The line is LOW between two pieces of a frame: 43 us at most in 3,100 frames
/// on an ESP32-C6 with Wi-Fi traffic (#5803), plus a margin. A chip that resets
/// sooner gets its frame in one transfer or not at all (#5860). A reset time of
/// 0 is unknown, not short.
constexpr u32 kMinResetForPiecesUs = 60;

constexpr const char* kNotSent = "PARLIO: some strips could not be sent";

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

ChannelDriverPARLIOImpl::ChannelDriverPARLIOImpl() FL_NO_EXCEPT
    : mDriver(detail::ParlioEngine::getInstance()),
      mInitialized(false),
      mCurrentGroupIndex(0),
      mGroupError(nullptr),
      mFrameSplit(false),
      mMissingBufferBytes(0),
      mBufferLimit(kUnlimitedBuffer),
      mBufferLimitKey(0),
      mReversedPinOrder(false) {}

ChannelDriverPARLIOImpl::~ChannelDriverPARLIOImpl() {
    // Wait for any active transmissions to complete
    // Must check for READY (not just !BUSY) since poll() can return DRAINING
    DriverState state = poll();
    detail::IParlioPeripheral* peripheral = mDriver.peripheral(); // null after a failed set-up
    const u32 start = peripheral ? peripheral->millis() : 0;
    while (peripheral && state.state != DriverState::READY && state.state != DriverState::ERROR) {
        if (peripheral->millis() - start >= 2000) {
            FL_ERROR("PARLIO: Destructor timeout waiting for READY");
            break;
        }
        peripheral->delayMicroseconds(100);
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

        mFrameSplit = false;
        if (mBufferLimit != kUnlimitedBuffer && stripSetKey() != mBufferLimitKey) {
            mBufferLimit = kUnlimitedBuffer; // other strips: try the memory again
        }
        splitGroups(0);
        if (!startNextGroup()) {
            releaseTransmittingChannels(); // poll() reports a failed group
        }
    }
}

bool ChannelDriverPARLIOImpl::startNextGroup() FL_NO_EXCEPT {
    while (mCurrentGroupIndex < mChipsetGroups.size()) {
        const auto& channels = mChipsetGroups[mCurrentGroupIndex].mChannels;
        if (beginTransmission(channels)) {
            ++mCurrentGroupIndex;
            return true;
        }
        if (mMissingBufferBytes != 0) {
            // Plan again with a smaller buffer. This ends: a strip that no
            // longer fits on its own may be sent in pieces. The size was
            // rounded up to 64 bytes.
            mBufferLimit = mMissingBufferBytes - 64;
            mBufferLimitKey = stripSetKey();
            splitGroups(mCurrentGroupIndex);
            continue;
        }
        ++mCurrentGroupIndex;
        // Strips without LEDs have nothing to send; that is not a failure.
        for (const auto& channel : channels) {
            if (channel->getSize() > 0) {
                if (!mGroupError) {
                    mGroupError = kNotSent;
                }
                break;
            }
        }
    }
    return false;
}

u32 ChannelDriverPARLIOImpl::stripSetKey() const FL_NO_EXCEPT {
    u32 key = 2166136261u; // FNV-1a over 32-bit words
    auto add = [&key](u32 value) FL_NO_EXCEPT { key = (key ^ value) * 16777619u; };
    for (const auto& channel : mTransmittingChannels) {
        const ChipsetTimingConfig& timing = channel->getTiming();
        add(static_cast<u32>(channel->getPin()));
        add(static_cast<u32>(channel->getSize()));
        add(timing.total_period_ns());
        add(timing.reset_us);
    }
    return key;
}

void ChannelDriverPARLIOImpl::splitGroups(size_t firstGroup) FL_NO_EXCEPT {
    if (!kSplitGroups) {
        return;
    }
    size_t largest_buffer = 0;
    for (size_t g = firstGroup; g < mChipsetGroups.size(); ++g) {
        const fl::vector<ChannelDataPtr>& channels = mChipsetGroups[g].mChannels;
        const size_t count = channels.size();
        if (count == 0 || count > detail::kParlioMaxLanes) {
            continue; // beginTransmission() rejects these
        }
        ChipsetTimingConfig timing = mChipsetGroups[g].mTiming;
        size_t order[detail::kParlioMaxLanes]; // strips by length, then pin order
        size_t lane_bytes[detail::kParlioMaxLanes];
        for (size_t i = 0; i < count; ++i) {
            timing.allow_wave3 = timing.allow_wave3 && channels[i]->getTiming().allow_wave3;
            const size_t bytes = channels[i]->getSize();
            size_t at = i;
            for (; at > 0 && lane_bytes[at - 1] > bytes; --at) {
                lane_bytes[at] = lane_bytes[at - 1];
                order[at] = order[at - 1];
            }
            lane_bytes[at] = bytes;
            order[at] = i;
        }
        // Switching groups rebuilds the TX unit, about 1 ms, and each group
        // ends with its own reset time.
        const u32 byte_ns = 8 * timing.total_period_ns();
        const size_t overhead = byte_ns ? (1000 + timing.reset_us) * 1000 / byte_ns + 1 : 1;
        const detail::ParlioSplitPlan plan = detail::planParlioSplit(
            fl::span<const size_t>(lane_bytes, count), detail::ParlioEngine::calculatorFor(1, timing),
            timing.reset_us, mBufferLimit, overhead);
        largest_buffer = fl::max(largest_buffer, plan.bufferBytes);
        if (plan.groups < 2) {
            continue;
        }

        mFrameSplit = true;
        const size_t longest = lane_bytes[count - 1];
        const size_t tenths = longest ? (plan.laneBytes * 10 + longest / 2) / longest : 10;
        FL_WARN_ONCE("PARLIO: " << count << " strips do not fit one DMA buffer; sent in " << plan.groups << " groups one after another, the frame takes about " << tenths / 10 << "." << tenths % 10 << "x as long");

        fl::vector<ChipsetGroup> groups;
        groups.reserve(mChipsetGroups.size() + plan.groups - 1);
        for (size_t i = 0; i < g; ++i) {
            groups.push_back(fl::move(mChipsetGroups[i]));
        }
        size_t begin = 0;
        for (size_t part = 0; part < plan.groups; ++part) {
            // Keep the pin order of the full group.
            u32 members = 0;
            for (size_t i = begin; i < plan.ends[part]; ++i) {
                members |= 1u << order[i];
            }
            begin = plan.ends[part];
            ChipsetGroup group{mChipsetGroups[g].mTiming, {}};
            for (size_t i = 0; i < count; ++i) {
                if (members & (1u << i)) {
                    group.mChannels.push_back(channels[i]);
                }
            }
            groups.push_back(fl::move(group));
        }
        for (size_t i = g + 1; i < mChipsetGroups.size(); ++i) {
            groups.push_back(fl::move(mChipsetGroups[i]));
        }
        mChipsetGroups = fl::move(groups);
        g += plan.groups - 1;
    }
    // Groups that follow each other in every frame share one buffer.
    mDriver.setBufferReserve(mFrameSplit ? largest_buffer : 0);
}

IChannelDriver::DriverState ChannelDriverPARLIOImpl::finishFrame() FL_NO_EXCEPT {
    releaseTransmittingChannels();
    if (!mGroupError) {
        return DriverState::READY;
    }
    // Report it once: callers poll until READY.
    const char* error = mGroupError;
    mGroupError = nullptr;
    return DriverState(DriverState::ERROR, error);
}

IChannelDriver::DriverState ChannelDriverPARLIOImpl::poll() FL_NO_EXCEPT {
    // If not initialized, we're ready (no hardware to poll)
    if (!mInitialized) {
        return finishFrame();
    }

    // Poll HAL state
    detail::ParlioEngineState halState = mDriver.poll();

    switch (halState) {
        case detail::ParlioEngineState::READY:
            // Current group completed - check if more groups need transmission
            if (startNextGroup()) {
                return DriverState::DRAINING;
            }
            // All groups completed - clear in-use flags and state
            return finishFrame();

        case detail::ParlioEngineState::DRAINING:
            // Current group still transmitting - return DRAINING
            return DriverState::DRAINING;

        case detail::ParlioEngineState::BUSY:
            return DriverState::BUSY;

        case detail::ParlioEngineState::ERROR:
            // Clear in-use flags on error
            mGroupError = kNotSent;
            return finishFrame();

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

    mMissingBufferBytes = 0;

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

    // Each timing group is a separate bus transfer, so size the bus for this
    // group, not for the whole frame (#5769).
    const size_t data_width = selectDataWidth(channel_count);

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
    for (size_t i = channel_count; i < data_width; i++) {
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

    // Initialize HAL if needed
    const size_t sizedLaneBytes = detail::parlioSizedLaneBytes(maxChannelSize);
    // Only a strip too long for one transfer may go out in pieces.
    const size_t buffer_bytes =
        detail::ParlioEngine::calculatorFor(data_width, timing).dmaBufferSize(sizedLaneBytes, timing.reset_us);
    const bool one_transfer = buffer_bytes <= detail::ParlioBufferCalculator::kMaxTransferBytes &&
                              buffer_bytes + detail::ParlioBufferCalculator::kRingSafetyMargin <= mBufferLimit;
    const bool resets_in_pause = timing.reset_us != 0 && timing.reset_us < kMinResetForPiecesUs;
    if (resets_in_pause && (!one_transfer || sizedLaneBytes < maxChannelSize)) {
        mBufferLimit = kUnlimitedBuffer; // try the memory again with the next frame
        mGroupError = "PARLIO: a strip is not sent: it needs more than one transfer, and its chip resets in the pause between two";
        FL_WARN_ONCE("PARLIO: the strip on pin " << pins[0] << " is not shown. It has " << maxChannelSize
                     << " bytes and needs one DMA block of " << buffer_bytes << ". In pieces it would reset: its chip does so after "
                     << timing.reset_us << " us. Fix: free memory, use shorter strips, or fl::Bus::RMT.");
        return false;
    }
    const bool allow_pieces = !resets_in_pause && (!kSplitGroups || !one_transfer);
    if (!mDriver.initializeForLaneBytes(data_width, pins, timing, sizedLaneBytes, allow_pieces)) {
        mMissingBufferBytes = mDriver.missingBufferBytes();
        if (mMissingBufferBytes != 0) {
            return false; // startNextGroup() tries smaller groups
        }
        FL_WARN("PARLIO: HAL initialization failed (data_width=" << data_width << ", channels=" << channel_count << ", bytes per lane=" << sizedLaneBytes << "). Try reducing FL_ESP_PARLIO_MAX_LEDS_PER_CHANNEL or FASTLED_PARLIO_MAX_RING_BUFFER_TOTAL_BYTES");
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
    : mPhase(TransmitPhase::IDLE),
      mFrameError(nullptr),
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
        mFrameError = "PARLIO: too many clockless strips";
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

IChannelDriver::DriverState ChannelDriverPARLIO::finishFrame() FL_NO_EXCEPT {
    const char* error = mFrameError;
    mFrameError = nullptr; // report it once: callers poll until READY
    releaseAllChannels();
    return error ? DriverState(DriverState::ERROR, error) : DriverState(DriverState::READY);
}

IChannelDriver::DriverState ChannelDriverPARLIO::poll() FL_NO_EXCEPT {
    switch (mPhase) {
        case TransmitPhase::IDLE:
            return mFrameError ? finishFrame() : DriverState(DriverState::READY);

        case TransmitPhase::CLOCKLESS: {
            if (!mClocklessDriver) {
                releaseAllChannels();
                return DriverState::ERROR;
            }
            DriverState state = mClocklessDriver->poll();
            if (state == DriverState::ERROR) {
                mFrameError = state.error;
            }
            // SPI strips do not depend on the clockless ones, so send them
            // even when a clockless strip failed.
            if (state == DriverState::READY || state == DriverState::ERROR) {
                // Clockless done - transition to SPI if pending
                if (!mPendingSpi.empty()) {
                    if (beginSpiTransmission()) {
                        mPhase = TransmitPhase::SPI;
                        return DriverState::DRAINING;
                    }
                    mFrameError = "PARLIO: SPI strips could not be sent";
                    return finishFrame();
                }
                // All done
                return finishFrame();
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
                return finishFrame();
            }

            if (halState == detail::ParlioEngineState::DRAINING) {
                return DriverState::DRAINING;
            }
            if (halState == detail::ParlioEngineState::BUSY) {
                return DriverState::BUSY;
            }

            // Error
            mFrameError = "PARLIO: SPI transmission failed";
            return finishFrame();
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

    // The driver picks the bus width for each timing group it sends.
    if (!mClocklessDriver) {
        mClocklessDriver = fl::make_unique<ChannelDriverPARLIOImpl>();
        mClocklessDriver->setPollNeededCallback(mPollNeededCallback);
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

namespace {
/// True for chips known to wait as long as the clock rests (APA102 protocol).
/// WS2801 and WS2803 latch after 500 us, in mid-frame. Others count as such.
bool waitsForClock(SpiChipset chipset) FL_NO_EXCEPT {
    switch (chipset) {
    case SpiChipset::APA102:
    case SpiChipset::APA102HD:
    case SpiChipset::DOTSTAR:
    case SpiChipset::DOTSTARHD:
    case SpiChipset::HD107:
    case SpiChipset::HD107HD:
    case SpiChipset::SK9822:
    case SpiChipset::SK9822HD:
        return true;
    default:
        return false;
    }
}
} // anonymous namespace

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
    if (!driver.initializeSpi(pins, spiConfig->timing.clock_hz, dataSize,
                              waitsForClock(spiConfig->timing.chipset))) {
        FL_WARN("PARLIO_SPI: HAL initialization failed");
        mFrameError = "PARLIO: SPI strips could not be sent";
        return false;
    }
    mSpiInitialized = true;

    // Prepare scratch buffer (single lane - raw SPI bytes)
    mSpiScratchBuffer.resize(dataSize);
    if (mSpiScratchBuffer.size() != dataSize) {
        FL_WARN("PARLIO_SPI: Failed to allocate scratch buffer (" << dataSize << " bytes)");
        mFrameError = "PARLIO: SPI strips could not be sent";
        return false;
    }
    fl::memcpy(mSpiScratchBuffer.data(), encodedData.data(), dataSize);

    // Transmit (single lane, laneStride = dataSize)
    if (!driver.beginTransmission(mSpiScratchBuffer.data(), dataSize, 1, dataSize)) {
        FL_WARN("PARLIO_SPI: Transmission failed");
        mFrameError = "PARLIO: SPI transmission failed";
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
